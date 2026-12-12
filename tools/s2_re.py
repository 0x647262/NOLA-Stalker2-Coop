#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5.0"]
# ///
"""Static reverse-engineering helpers for Stalker2-Win64-Shipping.exe.

Every subcommand is read-only. Run it as ``uv run tools/s2_re.py <cmd> ...`` so the
PEP 723 environment installs capstone. The pure-PE subcommands (``pdata``,
``strings``, ``qwords``, ``aob``, ``rtti``, ``export-names``, ``index-decomp``,
``export-symbols``) also run under ``python -I`` with the standard library alone
because capstone is imported lazily inside ``_capstone()``.

Addresses accept RVAs (``0x389e3b8``) or VAs (``0x14389e3b8``): anything at or
above the image base is converted. Ghidra 12.2 + JDK 25 stay the tool for native
pseudocode (``DecompDump.java``) and UE SDK struct propagation (``ApplySdk.java``).
``writes`` scans disp8 and disp32 store sites in parallel without Ghidra.
"""

from __future__ import annotations

import argparse
import bisect
import hashlib
import os
import re
import shutil
import struct
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import contextlib

import pe_util

ROOT = os.path.dirname(HERE)
DEFAULT_HOOKS = os.path.join(ROOT, "data", "hooks.tsv")
DEFAULT_BUILDCHK = os.path.join(ROOT, "data", "buildchk.tsv")
MAN_COLS = [
    "name",
    "kind",
    "rva",
    "at",
    "aob",
    "pro",
    "via",
    "val",
    "fn",
    "use",
    "build",
    "feature",
]
BC_COLS = ["name", "rva", "at", "src", "pattern"]
NAMES_COLS = ["rva", "kind", "name", "source"]
FUNC_KINDS = ("call", "detour", "func", "impl", "exec", "vf", "thunk")
FUN_RE = re.compile(r"\bFUN_(1[0-9a-fA-F]{8})\b")


def parse_hex(text):
    text = str(text).strip()
    if text[:2].lower() == "0x":
        text = text[2:]
    return int(text, 16)


def norm_rva(pe, value):
    """Return an RVA: a VA at or above the image base is rebased."""
    return value - pe.image_base if value >= pe.image_base else value


def load_exe(path):
    with open(path, "rb") as f:
        data = f.read()
    try:
        pe = pe_util.Pe(data)
    except ValueError as exc:
        sys.exit(f"error: {path}: {exc}")
    return data, pe


def read_table(path, cols):
    rows = []
    try:
        with open(path, encoding="utf-8", newline="") as f:
            lines = f.read().split("\n")
    except OSError as exc:
        sys.exit(f"error: {path}: {exc}")
    for line in lines:
        line = line.rstrip("\r")
        if not line or line.startswith("#"):
            continue
        cells = line.split("\t")
        if cells[0] == cols[0]:
            continue
        cells += [""] * (len(cols) - len(cells))
        rows.append(dict(zip(cols, cells, strict=False)))
    return rows


def hook_symbols(path):
    """RVA -> hooks.tsv name for both the anchor (``at``) and function rows."""
    out = {}
    if not path or not os.path.isfile(path):
        return out
    for row in read_table(path, MAN_COLS):
        try:
            rva = int(row["rva"], 16)
        except ValueError:
            continue
        out.setdefault(rva, row["name"])
        if row["at"]:
            with contextlib.suppress(ValueError):
                out.setdefault(int(row["at"], 16), row["name"])
    return out


def section_view(pe, data, name):
    sec = pe.section_by_name(name)
    if sec is None:
        return None
    va, raw, rsize = sec[1], sec[3], sec[4]
    return va, data[raw : raw + rsize]


def text_view(pe, data):
    view = section_view(pe, data, ".text")
    if view is None:
        sys.exit("error: image has no .text section")
    return view


def _capstone():
    try:
        import capstone
    except ModuleNotFoundError:
        sys.exit(
            "error: this subcommand needs capstone; run `uv run tools/s2_re.py ...`"
        )
    return capstone


def _cs(detail=False):
    capstone = _capstone()
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = detail
    md.skipdata = True
    return md


def _signed32(value):
    return value - 0x100000000 if value >= 0x80000000 else value


def _signed64(value):
    return value - 0x10000000000000000 if value >= 0x8000000000000000 else value


def longest_fixed(tokens):
    """Return ``(start, length)`` of the longest run of non-wildcard tokens."""
    best = (0, 0)
    cur_start, cur_len = 0, 0
    for i, tok in enumerate(tokens):
        if tok == "??":
            cur_len = 0
            continue
        if cur_len == 0:
            cur_start = i
        cur_len += 1
        if cur_len > best[1]:
            best = (cur_start, cur_len)
    return best


def find_matches(buf, base_rva, tokens, limit=0):
    """Return RVAs where ``tokens`` match; ``limit`` > 0 stops after that many."""
    n = len(tokens)
    if not n:
        return []
    start, length = longest_fixed(tokens)
    hits = []
    if length == 0:
        pattern = pe_util.compile_aob(" ".join(tokens))
        for m in pattern.finditer(buf):
            hits.append(base_rva + m.start())
            if limit and len(hits) >= limit:
                break
        return hits
    anchor = bytes(int(tok, 16) for tok in tokens[start : start + length])
    pos = buf.find(anchor)
    while pos >= 0:
        off = pos - start
        if (
            off >= 0
            and off + n <= len(buf)
            and pe_util.tokens_match(tokens, buf[off : off + n])
        ):
            hits.append(base_rva + off)
            if limit and len(hits) >= limit:
                break
        pos = buf.find(anchor, pos + 1)
    return hits


def _disp_field(ins, disp):
    """Offset of the 4-byte RIP displacement inside ``ins.bytes`` (or None)."""
    raw = ins.bytes
    for off in range(len(raw) - 4):
        if raw[off] & 0xC7 != 0x05:
            continue
        if struct.unpack_from("<i", raw, off + 1)[0] == disp:
            return off + 1
    return None


def _branch_width(ins):
    """Encoded width of a relative branch immediate, or 0 for absolute forms."""
    opcode = ins.bytes[0]
    if opcode == 0xEB or 0x70 <= opcode <= 0x7F:
        return 1
    if opcode in (0xE8, 0xE9):
        return 4
    if opcode == 0x0F:
        return 4
    return 0


def wildcard_tokens(pe, data, start, size):
    """File bytes of ``[start, start+size)`` with reloc/disp/branch bytes wildcarded."""
    code = pe.read(start, size)
    if not code:
        return []
    toks = [f"{b:02X}" for b in code]
    for k in pe.reloc_bytes(start, size):
        toks[k] = "??"
    capstone = _capstone()
    md = _cs(True)
    for ins in md.disasm(code, pe.image_base + start):
        if ins.id == 0:
            continue
        off = ins.address - pe.image_base - start
        if off < 0 or off >= len(toks):
            continue
        if ins.mnemonic == "call" or ins.mnemonic.startswith("j"):
            width = _branch_width(ins)
            for k in range(ins.size - width, ins.size):
                if width and 0 <= off + k < len(toks):
                    toks[off + k] = "??"
        for op in ins.operands:
            if op.type != capstone.x86.X86_OP_MEM:
                continue
            if op.mem.base != capstone.x86.X86_REG_RIP:
                continue
            field = _disp_field(ins, _signed32(op.mem.disp & 0xFFFFFFFF))
            if field is None:
                continue
            for k in range(field, field + 4):
                if 0 <= off + k < len(toks):
                    toks[off + k] = "??"
    return toks


def unique_window(pe, data, start, min_len=16, max_len=256):
    """Grow a wildcarded window at ``start`` until it matches .text exactly once."""
    va, buf = text_view(pe, data)
    size = max(8, min_len)
    while True:
        toks = wildcard_tokens(pe, data, start, size)
        hits = find_matches(buf, va, toks, limit=2)
        if len(hits) == 1 and hits[0] == start:
            return toks, hits
        if size >= max_len or start + size >= va + len(buf):
            return toks, hits
        size = min(max_len, size * 2)


def preview(pe, rva, n=48):
    buf = pe.read(rva, n)
    if not buf:
        return ""
    text = "".join(chr(c) if 32 <= c < 127 else "." for c in buf)
    wide = "".join(
        chr(buf[i])
        if i + 1 < len(buf) and buf[i + 1] == 0 and 32 <= buf[i] < 127
        else "."
        for i in range(0, len(buf) - 1, 2)
    )
    wide = wide.rstrip(".")
    return text if not wide.strip(".") else f"{text} | {wide}"


def _annotate(pe, syms, ins, capstone):
    if ins.id == 0:
        return ""
    parts = []
    for op in ins.operands:
        if op.type == capstone.x86.X86_OP_IMM and ins.mnemonic in ("call", "jmp"):
            target = norm_rva(pe, _signed64(op.imm))
            sec = pe.section(target)
            name = syms.get(target)
            parts.append(
                "-> 0x{:x} {}{}".format(
                    target, sec[0] if sec else "?", " " + name if name else ""
                )
            )
        elif op.type == capstone.x86.X86_OP_MEM:
            if op.mem.base != capstone.x86.X86_REG_RIP:
                continue
            target = norm_rva(
                pe, ins.address + ins.size + _signed32(op.mem.disp & 0xFFFFFFFF)
            )
            sec = pe.section(target)
            name = syms.get(target)
            extra = preview(pe, target)
            parts.append(
                "-> 0x{:x} {}{}{}".format(
                    target,
                    sec[0] if sec else "?",
                    " " + name if name else "",
                    f" '{extra}'" if extra else "",
                )
            )
    return (" ; ".join(parts)) if parts else ""


def cmd_pdata(a):
    _data, pe = load_exe(a.exe)
    rva = norm_rva(pe, parse_hex(a.rva))
    syms = hook_symbols(a.hooks)
    sec = pe.section(rva)
    print(f"rva       0x{rva:x}")
    print(f"va        0x{pe.va(rva):x}")
    if sec is not None:
        print(f"section   {sec[0]}+0x{rva - sec[1]:x}")
    bounds = pe.func_bounds(rva)
    if bounds is None:
        print("pdata     no enclosing RUNTIME_FUNCTION")
    else:
        begin, end = bounds
        pdata = pe.pdata()
        starts = [entry[0] for entry in pdata]
        i = bisect.bisect_left(starts, begin)
        unwind = pdata[i][2] if i < len(pdata) and pdata[i][0] == begin else 0
        print(
            f"pdata     0x{begin:x}..0x{end:x} "
            f"(size={end - begin}, unwind=0x{unwind:x})"
        )
        print("function  %s" % (syms.get(begin) or "-"))
    print("symbol    %s" % (syms.get(rva) or "-"))


def cmd_disasm(a):
    _data, pe = load_exe(a.exe)
    rva = norm_rva(pe, parse_hex(a.rva))
    syms = hook_symbols(a.hooks)
    if a.raw or a.length:
        start = rva
        size = a.length or 64
    else:
        bounds = pe.func_bounds(rva)
        if bounds is None:
            sys.exit(f"error: rva 0x{rva:x} is outside .pdata; pass --len or --raw")
        start, size = bounds[0], bounds[1] - bounds[0]
    code = pe.read(start, size)
    if not code:
        sys.exit(f"error: cannot read 0x{size:x} bytes at 0x{start:x}")
    capstone = _capstone()
    md = _cs(True)
    print(
        "; 0x{:x}..0x{:x}  {}".format(start, start + len(code), syms.get(start) or "")
    )
    for ins in md.disasm(code, pe.image_base + start):
        note = _annotate(pe, syms, ins, capstone)
        note_text = " ; " + note if note else ""
        print(f"0x{ins.address:x}  {ins.mnemonic:<8} {ins.op_str:<40}{note_text}")


def cmd_pro(a):
    data, pe = load_exe(a.exe)
    rva = norm_rva(pe, parse_hex(a.rva))
    syms = hook_symbols(a.hooks)
    min_len = parse_hex(a.min) if a.min else 16
    max_len = parse_hex(a.max) if a.max else 256
    toks, hits = unique_window(pe, data, rva, min_len, max_len)
    bounds = pe.func_bounds(rva)
    print("rva  0x{:x}  {}".format(rva, syms.get(rva) or "-"))
    if bounds is not None:
        print("func 0x{:x}..0x{:x}".format(*bounds))
    print("aob  {}".format(" ".join(toks)))
    print("pro  {}".format(" ".join(toks[:16])))
    if len(hits) == 1:
        print(f"match 1 at 0x{hits[0]:x} (unique in .text)")
    else:
        joined = " ".join(f"0x{h:x}" for h in hits[:8])
        print(f"match {len(hits)}: {joined}")


def _callees(pe, rva, capstone):
    code = pe.read(rva, 128) or b""
    md = _cs(True)
    out = []
    tail = None
    for ins in md.disasm(code, pe.image_base + rva):
        if ins.id == 0:
            continue
        if ins.mnemonic == "ret":
            break
        if ins.mnemonic in ("call", "jmp"):
            for op in ins.operands:
                if op.type == capstone.x86.X86_OP_IMM:
                    target = norm_rva(pe, _signed64(op.imm))
                    if ins.mnemonic == "jmp":
                        tail = target
                    else:
                        out.append(target)
    return out, tail


def cmd_ufunc(a):
    data, pe = load_exe(a.exe)
    name = a.name.strip()
    syms = hook_symbols(a.hooks)
    capstone = _capstone()
    needle = b"\0" + name.encode("ascii", "replace") + b"\0"
    pairs = []
    for secname in (".rdata", ".data", "_RDATA"):
        view = section_view(pe, data, secname)
        if view is None:
            continue
        va, buf = view
        pos = buf.find(needle)
        while pos >= 0:
            # the pointer may target the NUL or the first character
            for str_rva in (va + pos + 1, va + pos):
                needle_va = struct.pack("<Q", pe.va(str_rva))
                at = buf.find(needle_va)
                while at >= 0:
                    if at + 16 <= len(buf):
                        fn_va = struct.unpack_from("<Q", buf, at + 8)[0]
                        fn_rva = norm_rva(pe, fn_va)
                        if pe.section(fn_rva) is not None:
                            pairs.append((va + at, fn_rva))
                    at = buf.find(needle_va, at + 1)
            pos = buf.find(needle, pos + 1)
    if not pairs:
        print(
            f"ufunc {name}: no {{const char*, function}} pair found; the function is not a "
            "FUNC_Native thunk (delegate handlers and script-only functions have no "
            "FNameNativePtrPair)"
        )
        return
    seen = set()
    for pair_rva, fn_rva in pairs:
        if fn_rva in seen:
            continue
        seen.add(fn_rva)
        calls, tail = _callees(pe, fn_rva, capstone)
        code = pe.read(fn_rva, 32) or b""
        md = _cs(False)
        text = [
            f"{i.mnemonic} {i.op_str}"
            for i in list(md.disasm(code, pe.image_base + fn_rva))[:5]
        ]
        joined = "; ".join(text)
        if (
            text[:1]
            and text[0].startswith("sub rsp")
            and "mov rax" in joined
            and "test rax" in joined
            and "jne" in joined
        ):
            kind = "Z_Construct_UFunction"
        elif tail is not None or "jmp" in joined:
            kind = "exec"
        else:
            kind = "function"
        print(
            "pair 0x{:x} -> fn 0x{:x} [{}] {} {}".format(
                pair_rva,
                fn_rva,
                kind,
                syms.get(fn_rva) or "",
                joined,
            )
        )
        for target in calls:
            print(
                "  call 0x{:x} {} {}".format(
                    target, syms.get(target) or "", preview(pe, target, 24)
                )
            )
        if tail is not None:
            print("  tail 0x{:x} {}".format(tail, syms.get(tail) or ""))


def cmd_rtti(a):
    data, pe = load_exe(a.exe)
    pattern = re.compile(a.regex.encode("ascii", "replace"))
    syms = hook_symbols(a.hooks)
    hits = []
    for secname in (".rdata", ".data", "_RDATA"):
        view = section_view(pe, data, secname)
        if view is None:
            continue
        va, buf = view
        for prefix in (b".?AV", b".?AU"):
            pos = buf.find(prefix)
            while pos >= 0:
                end = buf.find(b"\0", pos)
                if end < 0:
                    break
                if pattern.search(buf[pos + 4 : end]):
                    td_rva = va + pos - 16
                    hits.append(
                        (
                            va + pos,
                            td_rva,
                            buf[pos + 4 : end].decode("ascii", "replace"),
                        )
                    )
                pos = buf.find(prefix, pos + 1)
    print(
        f"rtti: {len(hits)} TypeDescriptor(s); UE5 builds UObject/AActor with "
        "/GR-, so only GSC managers and non-UObject C++ classes carry RTTI"
    )
    seen = set()
    for name_rva, td_rva, name in sorted(hits, key=lambda h: h[2]):
        if name in seen:
            continue
        seen.add(name)
        print(f"{name}  td=0x{td_rva:x} name=0x{name_rva:x}")
        cols = _find_col(pe, data, td_rva)
        if not cols:
            print("  no CompleteObjectLocator holds this TypeDescriptor (typeid-only)")
            continue
        for col_rva, vb_off, p_self in cols:
            note = f" vb_off=0x{vb_off:x}" if vb_off else ""
            if p_self != col_rva:
                note += f" pself=0x{p_self:x}"
            print(f"  col 0x{col_rva:x}{note}")
            vtable = _find_vtable(pe, data, col_rva)
            if vtable is not None:
                _dump_vtable(pe, syms, vtable)


def _find_col(pe, data, td_rva):
    """CompleteObjectLocator records whose pTypeDescriptor is ``td_rva``."""
    needle = struct.pack("<I", td_rva)
    cols = []
    for secname in (".rdata", ".data", "_RDATA"):
        view = section_view(pe, data, secname)
        if view is None:
            continue
        va, buf = view
        pos = buf.find(needle)
        while pos >= 0:
            col_rva = va + pos - 12
            raw = pe.read(col_rva, 24)
            if raw is not None:
                sig, off, _cd, p_td, _p_cd, p_self = struct.unpack("<IIIIII", raw)
                if sig == 1 and p_td == td_rva:
                    cols.append((col_rva, off, p_self))
            pos = buf.find(needle, pos + 1)
    return cols


def _find_vtable(pe, data, col_rva):
    needle = struct.pack("<Q", pe.va(col_rva))
    for secname in (".rdata", ".data", "_RDATA"):
        view = section_view(pe, data, secname)
        if view is None:
            continue
        va, buf = view
        pos = buf.find(needle)
        if pos >= 0:
            return va + pos + 8
    return None


def _dump_vtable(pe, syms, vtable_rva):
    raw = pe.read(vtable_rva, 8 * 160)
    if raw is None:
        return
    for i in range(len(raw) // 8):
        addr = struct.unpack_from("<Q", raw, i * 8)[0]
        rva = norm_rva(pe, addr)
        sec = pe.section(rva)
        if sec is None:
            break
        print(f"    [{i:3d}] 0x{rva:x} {sec[0]} {syms.get(rva) or ''}")


def _scan_direct(buf, base_rva, target):
    hits = []
    for opcode, delta in ((0xE8, 5), (0xE9, 5)):
        needle = bytes([opcode])
        pos = buf.find(needle)
        while pos >= 0:
            if pos + 5 <= len(buf):
                rel = struct.unpack_from("<i", buf, pos + 1)[0]
                if base_rva + pos + delta + rel == target:
                    hits.append(base_rva + pos)
            pos = buf.find(needle, pos + 1)
    needle = b"\x0f"
    pos = buf.find(needle)
    while pos >= 0:
        if pos + 6 <= len(buf) and 0x80 <= buf[pos + 1] <= 0x8F:
            rel = struct.unpack_from("<i", buf, pos + 2)[0]
            if base_rva + pos + 6 + rel == target:
                hits.append(base_rva + pos)
        pos = buf.find(needle, pos + 1)
    return hits


def _scan_rip(pe, buf, base_rva, target):
    """Scan for `[rip+disp32]` refs, tolerating trailing imm8/imm16/imm32 bytes."""
    modrm = sorted({0x05 + 8 * k for k in range(32)})
    cls = b"[" + b"".join(re.escape(bytes([b])) for b in modrm) + b"]"
    n = len(buf)
    deltas = (0, 1, 2, 4)
    hi_sets = {}
    alts = []
    for delta in deltas:
        first = (target - base_rva - 4 - delta) >> 24
        last = (target - (base_rva + n - 1) - 4 - delta) >> 24
        values = []
        value = last
        while True:
            values.append(value & 0xFF)
            if value >= first or len(values) > 16:
                break
            value += 1
        hi_sets[delta] = set(values)
        alts.append(b"|".join(cls + b".{3}" + re.escape(bytes([hi])) for hi in values))
    rx = re.compile(b"(?=(?:" + b"|".join(alts) + b"))", re.DOTALL)
    capstone = _capstone()
    md = _cs(True)
    found = []
    rejected = 0
    for m in rx.finditer(buf):
        p = m.start()
        if p + 5 > n:
            continue
        hi = buf[p + 4]
        disp = struct.unpack_from("<i", buf, p + 1)[0]
        for delta in deltas:
            if hi not in hi_sets[delta]:
                continue
            if base_rva + p + 5 + delta + disp != target:
                continue
            end = p + 5 + delta
            for start in range(max(0, p - 15), p + 1):
                ins = next(
                    md.disasm(
                        buf[start : start + 15], pe.image_base + base_rva + start
                    ),
                    None,
                )
                if ins is None or ins.id == 0 or start + ins.size != end:
                    continue
                if any(
                    op.type == capstone.x86.X86_OP_MEM
                    and op.mem.base == capstone.x86.X86_REG_RIP
                    and norm_rva(
                        pe,
                        ins.address + ins.size + _signed32(op.mem.disp & 0xFFFFFFFF),
                    )
                    == target
                    for op in ins.operands
                ):
                    found.append(base_rva + start)
                    break
            else:
                rejected += 1
    return found, rejected


def cmd_xref(a):
    data, pe = load_exe(a.exe)
    target = norm_rva(pe, parse_hex(a.rva))
    syms = hook_symbols(a.hooks)
    va, buf = text_view(pe, data)
    hits = _scan_direct(buf, va, target)
    rip_hits, rejected = _scan_rip(pe, buf, va, target)
    hits.extend(rip_hits)
    ptrs = []
    needle = struct.pack("<Q", pe.va(target))
    for secname in (".rdata", ".data", "_RDATA", ".text", ".tls"):
        view = section_view(pe, data, secname)
        if view is None:
            continue
        sec_va, sec_buf = view
        pos = sec_buf.find(needle)
        while pos >= 0:
            ptrs.append(sec_va + pos)
            pos = sec_buf.find(needle, pos + 8)
    code_hits = sorted(set(hits))
    groups = {}
    for hit in code_hits:
        bounds = pe.func_bounds(hit)
        key = bounds[0] if bounds else 0
        groups.setdefault(key, []).append(hit)
    print(f"xref 0x{target:x}: {len(code_hits)} code ref(s), {len(ptrs)} pointer(s)")
    shown = 0
    for begin in sorted(groups):
        if shown >= a.limit:
            break
        label = syms.get(begin) or ("" if begin else "outside .pdata")
        print(f"  0x{begin:x} {label}")
        for hit in groups[begin]:
            if shown >= a.limit:
                break
            print(f"    0x{hit:x} {syms.get(hit) or ''}")
            shown += 1
    if len(code_hits) > shown:
        print(f"  ... {len(code_hits) - shown} more code ref(s)")
    if rejected:
        print(f"  ({rejected} arithmetic candidate(s) rejected by capstone)")
    for ptr in ptrs[: a.limit]:
        sec = pe.section(ptr)
        print(f"  ptr 0x{ptr:x} {sec[0] if sec else '?'}")
    if len(ptrs) > a.limit:
        print(f"  ... {len(ptrs) - a.limit} more pointer(s)")


WRITE_NON_STORE = frozenset(("cmp", "test", "lea", "push", "bt", "call", "jmp", "nop"))


def _is_store(ins, disp, capstone):
    """True when ``ins`` takes ``[reg+disp]`` as its destination; ``disp`` is 32-bit."""
    if ins.id == 0 or not ins.operands:
        return False
    op = ins.operands[0]
    if op.type != capstone.x86.X86_OP_MEM or (op.mem.disp & 0xFFFFFFFF) != disp:
        return False
    mnemonic = ins.mnemonic
    return mnemonic not in WRITE_NON_STORE and not mnemonic.startswith("prefetch")


def _disp8_prefilter(buf, pos):
    """Necessary test for a disp8 byte at ``pos``: a mod=01 ModRM, or a SIB after one.

    Padding (0x00, 0x90, 0xCC) and immediates fail this without a decode.
    """
    if pos >= 1 and (buf[pos - 1] >> 6) == 1:
        return True
    return pos >= 2 and (buf[pos - 2] >> 6) == 1 and (buf[pos - 2] & 7) == 4


def _disp8_positions(buf, lo, hi, disp):
    """Offsets in ``[lo, hi)`` holding ``disp`` that pass the ModRM prefilter."""
    needle = bytes((disp,))
    pos = buf.find(needle, lo, hi)
    while pos >= 0:
        if _disp8_prefilter(buf, pos):
            yield pos
        pos = buf.find(needle, pos + 1, hi)


def _disp32_positions(buf, lo, hi, disp):
    """Offsets in ``[lo, hi)`` where the little-endian disp32 field starts."""
    needle = struct.pack("<i", _signed32(disp))
    pos = buf.find(needle, lo, hi + 3)
    while 0 <= pos < hi:
        yield pos
        pos = buf.find(needle, pos + 1, hi + 3)


def _disp8_write_at(ins, start, pos, disp, capstone):
    """True when ``ins`` stores through the 1-byte displacement at ``pos``."""
    rel = pos - start
    if rel < 1 or rel + 1 > ins.size or not _is_store(ins, disp, capstone):
        return False
    if (ins.bytes[rel - 1] >> 6) == 1:
        return True
    # SIB form: ModRM (mod=01, rm=100) at rel-2, SIB at rel-1
    modrm = ins.bytes[rel - 2] if rel >= 2 else 0
    return (modrm >> 6) == 1 and (modrm & 7) == 4


def _disp32_write_at(ins, start, pos, disp, capstone):
    """True when ``ins`` stores through the 4-byte displacement at ``pos``."""
    rel = pos - start
    if rel < 1 or rel + 4 > ins.size or not _is_store(ins, disp, capstone):
        return False
    prev = ins.bytes[rel - 1]
    prev2 = ins.bytes[rel - 2] if rel >= 2 else 0
    # ModRM with mod=10 or RIP-relative directly before, or a SIB after a mod=10 ModRM
    return (prev & 0xC7) == 0x05 or (prev >> 6) == 2 or (prev2 >> 6) == 2


def _write_site(md, buf, va, image_base, pos, disp, check, capstone):
    """``(rva, mnemonic, op_str)`` of the store whose displacement field is at ``pos``."""
    for start in range(max(0, pos - 14), pos):
        ins = next(md.disasm(buf[start : start + 15], image_base + va + start), None)
        if ins is not None and check(ins, start, pos, disp, capstone):
            return va + start, ins.mnemonic, ins.op_str
    return None


def _scan_piece(job):
    """Store sites for each displacement whose field starts in ``[lo, hi)``."""
    buf, va, image_base, lo, hi, disps = job
    capstone = _capstone()
    md = _cs(True)
    found = []
    for disp in disps:
        if disp < 0x80:
            positions, check = _disp8_positions(buf, lo, hi, disp), _disp8_write_at
        else:
            positions, check = _disp32_positions(buf, lo, hi, disp), _disp32_write_at
        for pos in positions:
            site = _write_site(md, buf, va, image_base, pos, disp, check, capstone)
            if site is not None:
                found.append((*site, disp))
    return found


def _scan_writes(buf, va, image_base, disps, spans, jobs):
    """Store sites for ``disps`` whose displacement field lies in ``spans``.

    ``spans`` are half-open ``(lo, hi)`` offsets into ``buf``. Each job owns the fields
    that start in its slice but decodes from the shared buffer, so an instruction that
    begins before its slice is still found; results are deduplicated by RVA.
    """
    total = sum(hi - lo for lo, hi in spans)
    step = max(1 << 16, -(-total // (jobs * 4)))
    work = [
        (buf, va, image_base, off, min(hi, off + step), disps)
        for lo, hi in spans
        for off in range(lo, hi, step)
    ]
    found = {}
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for part in pool.map(_scan_piece, work):
            for rva, mnemonic, ops, disp in part:
                found.setdefault(rva, (mnemonic, ops, disp))
    return sorted((rva, *rest) for rva, rest in found.items())


def _caller_spans(pe, buf, va, callee, capstone):
    """Half-open buf-offset spans of the .pdata functions that call ``callee``."""
    spans = []
    seen = set()
    for site in _scan_direct(buf, va, callee):
        bounds = pe.func_bounds(site)
        if bounds is None or bounds[0] in seen:
            continue
        seen.add(bounds[0])
        calls, _tail = _callees(pe, bounds[0], capstone)
        if callee in calls:
            spans.append((max(0, bounds[0] - va), min(len(buf), bounds[1] - va)))
    return sorted(spans)


def _parse_disp(text):
    try:
        value = parse_hex(text)
    except ValueError:
        sys.exit(f"error: bad displacement {text!r}")
    if not 0 <= value <= 0xFFFFFFFF:
        sys.exit(f"error: displacement {text} does not fit in 32 bits")
    return value


def cmd_writes(a):
    data, pe = load_exe(a.exe)
    disps = tuple(sorted({_parse_disp(x) for x in a.disp.split(",") if x.strip()}))
    if not disps:
        sys.exit("error: no displacement given")
    capstone = _capstone()
    va, buf = text_view(pe, data)
    if a.callee:
        callee = norm_rva(pe, parse_hex(a.callee))
        spans = _caller_spans(pe, buf, va, callee, capstone)
    else:
        spans = [(0, len(buf))]
    found = _scan_writes(buf, va, pe.image_base, disps, spans, max(1, a.jobs))
    shown = ",".join(f"0x{d:x}" for d in disps)
    print(f"writes disp={shown}: {len(found)} instruction(s)")
    syms = hook_symbols(a.hooks)
    for rva, mnemonic, ops, disp in found:
        bounds = pe.func_bounds(rva)
        where = f"in 0x{bounds[0]:x} {syms.get(bounds[0], '')}" if bounds else ""
        print(f"  0x{rva:x}  {mnemonic} {ops}  [disp 0x{disp:x}]  {where}".rstrip())


def cmd_strings(a):
    data, pe = load_exe(a.exe)
    pattern = re.compile(a.regex)
    wanted = (".rdata", "_RDATA", ".data")
    total = 0
    found = []
    for secname in wanted:
        view = section_view(pe, data, secname)
        if view is None:
            continue
        va, buf = view
        text = buf.decode("latin-1")
        for m in pattern.finditer(text):
            found.append((va + m.start(), secname, m.group(0)))
        if a.utf16:
            for shift in (0, 1):
                part = buf[shift:]
                if len(part) % 2:
                    part = part[:-1]
                wide = part.decode("utf-16-le", "replace")
                for m in pattern.finditer(wide):
                    found.append(
                        (va + shift + 2 * m.start(), secname + ":utf16", m.group(0))
                    )
    total = len(found)
    print(f"strings {a.regex!r}: {total} match(es)")
    for rva, secname, text in sorted(found)[: a.limit]:
        clean = text[:120].replace("\n", " ")
        print(f"  0x{rva:x} {secname:<12} {clean}")
    if a.xrefs:
        va, buf = text_view(pe, data)
        for rva, _secname, _text in sorted(found)[:8]:
            hits, _rejected = _scan_rip(pe, buf, va, rva)
            print(f"  xrefs 0x{rva:x}: {len(hits)} rip ref(s)")


def cmd_qwords(a):
    _data, pe = load_exe(a.exe)
    count = int(a.count)
    rva = norm_rva(pe, parse_hex(a.rva))
    syms = hook_symbols(a.hooks)
    raw = pe.read(rva, 8 * count)
    if raw is None:
        sys.exit(f"error: cannot read {count} qwords at 0x{rva:x}")
    for i in range(count):
        value = struct.unpack_from("<Q", raw, i * 8)[0]
        here = rva + i * 8
        sec = pe.section(here)
        target = norm_rva(pe, value)
        tsec = pe.section(target)
        bounds = pe.func_bounds(target)
        print(
            "0x{:x}  {:016x}  {}+0x{:x}{}{}".format(
                here,
                value,
                sec[0] if sec else "?",
                here - sec[1] if sec else 0,
                f"  -> 0x{target:x} {tsec[0]}" if tsec else "",
                "  fn 0x{:x} {}".format(bounds[0], syms.get(bounds[0]) or "")
                if bounds
                else "",
            )
        )
        text = preview(pe, target, 24)
        if text:
            print(f"    '{text}'")


def cmd_aob(a):
    data, pe = load_exe(a.exe)
    tokens = a.pattern.split()
    if len(tokens) < 2:
        sys.exit("error: pattern needs at least two bytes")
    for tok in tokens:
        if tok != "??" and not re.fullmatch(r"[0-9A-Fa-f]{2}", tok):
            sys.exit(f"error: bad pattern byte {tok!r}")
    tokens = [tok.upper() for tok in tokens]
    syms = hook_symbols(a.hooks)
    names = [s[0] for s in pe.sections] if a.all_sections else [".text"]
    total = 0
    for secname in names:
        view = section_view(pe, data, secname)
        if view is None:
            continue
        va, buf = view
        hits = find_matches(buf, va, tokens)
        total += len(hits)
        for hit in hits[: a.limit]:
            bounds = pe.func_bounds(hit)
            print(
                "  0x{:x} {}{}".format(
                    hit,
                    syms.get(hit) or "",
                    f"  fn 0x{bounds[0]:x}" if bounds else "",
                )
            )
    print(f"aob: {total} match(es)")


def _sanitize(name):
    ident = re.sub(r"[^0-9A-Za-z_]", "_", name).strip("_")
    return ident or "hook"


def export_names_rows(hooks_path):
    """hooks.tsv -> (rva, kind, name, source) rows for ApplyNames.java."""
    out = {}
    skipped = 0
    for row in read_table(hooks_path, MAN_COLS):
        kind = row["kind"].strip().lower()
        if kind in ("offset", "patch") or not row["rva"]:
            skipped += 1
            continue
        try:
            rva = int(row["rva"], 16)
        except ValueError:
            skipped += 1
            continue
        fn = row["fn"].strip()
        if fn and not fn.upper().startswith("FUN_"):
            name = fn
        else:
            name = "nola::" + _sanitize(row["name"])
        out_kind = "data" if kind in ("read", "global", "data") else "func"
        out[rva] = (out_kind, name, "hooks.tsv:" + (row["feature"] or "-"))
    return out, skipped


def cmd_export_names(a):
    rows, skipped = export_names_rows(a.hooks)
    lines = ["rva\tkind\tname\tsource"]
    for rva in sorted(rows):
        kind, name, source = rows[rva]
        lines.append(f"{rva:x}\t{kind}\t{name}\t{source}")
    text = "\n".join(lines) + "\n"
    if a.out:
        with open(a.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        print(f"export-names: {len(rows)} row(s), {skipped} skipped -> {a.out}")
    else:
        sys.stdout.write(text)
        print(
            f"export-names: {len(rows)} row(s), {skipped} skipped",
            file=sys.stderr,
        )


def _via_target(pe, at, via):
    """Resolve a hooks.tsv ``via`` (``rip:off:len``, ``d32:off``, ``d8:off``) to a target."""
    if not via:
        return None
    try:
        class_name, rest = via.split(":", 1)
        if class_name == "rip":
            off_s, len_s = rest.split(":", 1)
            off, insn = int(off_s, 16), int(len_s, 16)
            buf = pe.read(at + off, 4)
            if buf is None:
                return None
            return at + insn + struct.unpack("<i", buf)[0]
        if class_name == "d32":
            buf = pe.read(at + int(rest, 16), 4)
            return struct.unpack("<i", buf)[0] if buf else None
        if class_name == "d8":
            buf = pe.read(at + int(rest, 16), 1)
            return struct.unpack("<b", buf)[0] if buf else None
    except (ValueError, struct.error):
        return None
    return None


def _hex_or_none(text):
    try:
        return int(text, 16)
    except ValueError:
        return None


def _port_items(a):
    items = []
    for row_no, row in enumerate(read_table(a.hooks, MAN_COLS)):
        at = row["at"] or row["rva"]
        tokens = row["aob"].split()
        if not at or not tokens:
            continue
        items.append(
            {
                "name": row["name"],
                "at": int(at, 16),
                "tokens": [t.upper() for t in tokens],
                "via": row["via"],
                "origin": "hooks",
                "row": row_no,
                "at_col": bool(row["at"]),
            }
        )
    if a.buildchk and os.path.isfile(a.buildchk):
        for row_no, row in enumerate(read_table(a.buildchk, BC_COLS)):
            if row["src"].startswith("manifest:"):
                continue
            tokens = row["pattern"].split()
            if not row["at"] or not tokens:
                continue
            at = int(row["at"], 16)
            items.append(
                {
                    "name": row["name"],
                    "at": at,
                    "tokens": [t.upper() for t in tokens],
                    "via": "",
                    "origin": "buildchk",
                    "row": row_no,
                    "rva_is_at": _hex_or_none(row["rva"]) == at,
                }
            )
    return items


def _off_text(value):
    """Signed offset in hooks.tsv style: ``0x650``, or ``-0x8`` for negatives."""
    return f"0x{value:x}" if value >= 0 else f"-0x{-value:x}"


def _exe_meta(data, pe, build):
    """``#exe`` header fields of a PE image; ``build`` is included only when given."""
    meta = {
        "ts": f"{pe.timestamp:08x}",
        "sizeofimage": f"{pe.size_of_image:x}",
        "filesize": str(len(data)),
        "md5": hashlib.md5(data).hexdigest(),
        "textvs": f"{pe.text_vsize():x}",
    }
    ver = pe.version()
    if ver:
        meta["ver"] = ver
    if build:
        meta["build"] = build
    return meta


def _tsv_data_rows(lines, cols):
    """Indexes of the data rows in ``lines``, by the same rules as ``read_table``."""
    rows = []
    for i, line in enumerate(lines):
        body = line.rstrip("\r")
        if not body or body.startswith("#") or body.split("\t", 1)[0] == cols[0]:
            continue
        rows.append(i)
    return rows


def _set_cells(lines, index, cols, updates):
    """Rewrite the named cells of one row in place; other cells keep their text."""
    raw = lines[index]
    body = raw.rstrip("\r")
    cells = body.split("\t")
    for col, value in updates.items():
        pos = cols.index(col)
        if len(cells) <= pos:
            cells += [""] * (pos + 1 - len(cells))
        cells[pos] = value
    lines[index] = "\t".join(cells) + raw[len(body) :]


def _set_exe_header(lines, meta):
    """Refresh the ``key=value`` fields of the ``#exe`` line that ``meta`` supplies."""
    if not lines or not lines[0].startswith("#exe"):
        return
    raw = lines[0]
    body = raw.rstrip("\r")
    cells = body.split("\t")
    for i in range(1, len(cells)):
        key, sep, _old = cells[i].partition("=")
        if sep and key in meta:
            cells[i] = f"{key}={meta[key]}"
    lines[0] = "\t".join(cells) + raw[len(body) :]


def _hooks_updates(r, meta):
    kind = r["via"].split(":", 1)[0]
    target = r["new_target"]
    updates = {}
    if r["at_col"]:
        updates["at"] = f"{r['new_at']:x}"
        if kind == "rip" and target is not None:
            updates["rva"] = f"{target:x}"
    else:
        updates["rva"] = f"{r['new_at']:x}"
    if kind in ("d32", "d8") and target is not None:
        updates["val"] = _off_text(target)
    if r["grew"]:
        updates["aob"] = " ".join(r["tokens"])
    if "build" in meta:
        updates["build"] = meta["build"]
    return updates


def _buildchk_updates(r):
    updates = {"at": f"{r['new_at']:x}"}
    if r["rva_is_at"]:
        updates["rva"] = f"{r['new_at']:x}"
    if r["grew"]:
        updates["pattern"] = " ".join(r["tokens"])
    return updates


def apply_port_updates(hooks_text, buildchk_text, results, new_exe_meta):
    """Return ``(hooks_text, buildchk_text)`` with the matched ``results`` applied.

    Pure: no file access. Each result names its table row by data-row ordinal, as
    ``_port_items`` records it. ``buildchk_text`` None means there is no buildchk table.
    """
    new_exe_meta = new_exe_meta or {}
    hooks_lines = hooks_text.split("\n")
    hook_rows = _tsv_data_rows(hooks_lines, MAN_COLS)
    bc_lines = None if buildchk_text is None else buildchk_text.split("\n")
    bc_rows = [] if bc_lines is None else _tsv_data_rows(bc_lines, BC_COLS)
    for r in results:
        if r["origin"] == "hooks":
            row = hook_rows[r["row"]]
            _set_cells(hooks_lines, row, MAN_COLS, _hooks_updates(r, new_exe_meta))
        else:
            row = bc_rows[r["row"]]
            _set_cells(bc_lines, row, BC_COLS, _buildchk_updates(r))
    _set_exe_header(hooks_lines, new_exe_meta)
    if bc_lines is not None:
        _set_exe_header(bc_lines, new_exe_meta)
    new_bc = None if bc_lines is None else "\n".join(bc_lines)
    return "\n".join(hooks_lines), new_bc


def _read_text(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read()


def _write_text(path, text):
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def _write_port_tables(a, new_data, new_pe, results):
    bc_path = a.buildchk if a.buildchk and os.path.isfile(a.buildchk) else None
    hooks_text = _read_text(a.hooks)
    bc_text = _read_text(bc_path) if bc_path else None
    meta = _exe_meta(new_data, new_pe, a.build)
    new_hooks, new_bc = apply_port_updates(hooks_text, bc_text, results, meta)
    _write_text(a.hooks, new_hooks)
    if bc_path and new_bc is not None:
        _write_text(bc_path, new_bc)
    print(f"port-hooks: wrote {a.hooks}" + (f" and {bc_path}" if bc_path else ""))


def cmd_port_hooks(a):
    old_data, old_pe = load_exe(a.old_exe)
    new_data, new_pe = load_exe(a.new_exe)
    old_va, old_buf = text_view(old_pe, old_data)
    new_va, new_buf = text_view(new_pe, new_data)
    items = _port_items(a)
    results = []
    fails = []
    for item in items:
        at = item["at"]
        tokens = item["tokens"]
        hits = find_matches(old_buf, old_va, tokens, limit=2)
        grew = False
        if len(hits) != 1 or hits[0] != at:
            tokens, hits = unique_window(
                old_pe, old_data, at, max(16, len(tokens)), max(1024, 2 * len(tokens))
            )
            if len(hits) != 1 or hits[0] != at:
                fails.append((item, f"old exe: {len(hits)} match(es)"))
                continue
            grew = True
        new_hits = find_matches(new_buf, new_va, tokens, limit=2)
        if len(new_hits) != 1:
            fails.append((item, f"new exe: {len(new_hits)} match(es)"))
            continue
        new_at = new_hits[0]
        old_target = _via_target(old_pe, at, item["via"])
        new_target = _via_target(new_pe, new_at, item["via"])
        if item["via"] and (old_target is None or new_target is None):
            fails.append((item, "via target unreadable"))
            continue
        results.append(
            {
                **item,
                "tokens": tokens,
                "grew": grew,
                "new_at": new_at,
                "new_target": new_target,
            }
        )
        via_note = (
            f" via {_off_text(old_target)}->{_off_text(new_target)}"
            if item["via"]
            else ""
        )
        widened_note = " widened" if grew else ""
        print(
            f"ok   {item['name']:<24} {item['origin']:<9} at=0x{at:x} "
            f"new=0x{new_at:x} delta={new_at - at:+d}{widened_note}{via_note}"
        )
    for item, why in fails:
        print(f"FAIL {item['name']:<24} {item['origin']:<9} at=0x{item['at']:x} {why}")
    widened = sum(1 for r in results if r["grew"])
    print(
        f"port-hooks: {len(results)}/{len(items)} matched ({widened} widened) from "
        "hooks.tsv and buildchk.tsv"
    )
    if a.write:
        if fails and not a.force_write:
            print("port-hooks: not writing; fix the FAIL rows or pass --force-write")
            sys.exit(1)
        if fails:
            print("port-hooks: --force-write leaves FAIL rows on the old build")
        if results:
            _write_port_tables(a, new_data, new_pe, results)
    else:
        print(f"port-hooks: dry run; pass --write to update {a.hooks}")
    if fails:
        sys.exit(1)


def _read_names(paths):
    names = {}
    for path in paths:
        if not path or not os.path.isfile(path):
            continue
        for row in read_table(path, NAMES_COLS):
            if not row["name"].strip():
                continue
            try:
                names[int(row["rva"], 16)] = row["name"].strip()
            except ValueError:
                continue
    return names


def _fix_body(text, names, base):
    def repl(m):
        rva = int(m.group(1), 16) - base
        return names.get(rva, m.group(0))

    return FUN_RE.sub(repl, text)


def _namespace(name, limit=120):
    head = name[: name.rfind("::")]
    return re.sub(r"[^0-9A-Za-z_]", "_", head.replace("::", "__"))[:limit]


def cmd_index_decomp(a):
    root = a.root
    addr = os.path.join(root, "addr")
    if not os.path.isdir(addr):
        sys.exit(f"error: {root} has no addr/ subdirectory")
    paths = list(a.names) if a.names else [os.path.join(root, "static_names.tsv")]
    names = _read_names(paths)
    base = parse_hex(a.base)
    tmp = os.path.join(root, "_build")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(os.path.join(tmp, "ns"), exist_ok=True)
    os.makedirs(os.path.join(tmp, "bucket"), exist_ok=True)
    ns_buf = {}
    ns_lines = {}
    buffered = 0

    def flush():
        nonlocal buffered
        for ns_name, chunks in ns_buf.items():
            with open(
                os.path.join(tmp, "ns", ns_name + ".c"),
                "a",
                encoding="utf-8",
                newline="\n",
            ) as f:
                f.write("".join(chunks))
        ns_buf.clear()
        buffered = 0

    def count_lines(text):
        return text.count("\n")

    index = ["rva\tname\tfile\tline\tsize\tcallers"]
    fails = ["rva\tname\treason"]
    tags = sorted(f[:-4] for f in os.listdir(addr) if f.endswith(".idx"))
    for tag in tags:
        with open(os.path.join(addr, tag + ".idx"), encoding="utf-8") as f:
            rows = [line.split("\t") for line in f.read().split("\n") if line]
        with open(
            os.path.join(addr, tag + ".c"), encoding="utf-8", errors="replace"
        ) as f:
            src = f.read().split("\n")
        fail_path = os.path.join(addr, tag + ".fail")
        if os.path.isfile(fail_path):
            with open(fail_path, encoding="utf-8", errors="replace") as f:
                fails.extend(line for line in f.read().split("\n") if line)
        bucket = []
        bucket_line = 1
        for i, row in enumerate(rows):
            cells = row + [""] * (6 - len(row))
            rva_hex, ghidra_name, _file, line_s, size, callers = cells[:6]
            start = int(line_s) - 1
            end = int(rows[i + 1][3]) - 1 if i + 1 < len(rows) else len(src)
            rva = int(rva_hex, 16)
            name = names.get(rva, ghidra_name)
            chunk = "\n".join(src[start:end]) + "\n"
            chunk = re.sub(
                r"^// ==== \S+ \S+", f"// ==== {rva_hex} {name}", chunk, count=1
            )
            chunk = _fix_body(chunk, names, base)
            if "::" in name:
                ns_name = _namespace(name)
                line = ns_lines.get(ns_name, 1)
                index.append(
                    f"{rva_hex}\t{name}\tns/{ns_name}.c\t{line}\t{size}\t{callers}"
                )
                ns_lines[ns_name] = line + count_lines(chunk)
                ns_buf.setdefault(ns_name, []).append(chunk)
                buffered += len(chunk)
            else:
                index.append(
                    f"{rva_hex}\t{name}\tbucket/{tag}.c\t{bucket_line}\t{size}\t{callers}"
                )
                bucket.append(chunk)
                bucket_line += count_lines(chunk)
        if bucket:
            with open(
                os.path.join(tmp, "bucket", tag + ".c"),
                "w",
                encoding="utf-8",
                newline="\n",
            ) as f:
                f.write("".join(bucket))
        if buffered > 200_000_000:
            flush()
    flush()
    for name, body in (
        ("index.tsv", index),
        ("failures.tsv", fails),
    ):
        with open(os.path.join(tmp, name), "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(body) + "\n")
    for sub in ("ns", "bucket"):
        target = os.path.join(root, sub)
        shutil.rmtree(target, ignore_errors=True)
        os.replace(os.path.join(tmp, sub), target)
    for name in ("index.tsv", "failures.tsv"):
        os.replace(os.path.join(tmp, name), os.path.join(root, name))
    shutil.rmtree(tmp, ignore_errors=True)
    print(
        f"index-decomp: buckets={len(tags)} functions={len(index) - 1} "
        f"namespaces={len(ns_lines)} failures={len(fails) - 1} names={len(names)}"
    )


MAP_FUNC_KINDS = {
    "ufunc_exec",
    "ufunc_impl",
    "vfunc",
    "native_exec",
    "native_impl",
    "ue_core",
    "remap",
    "export",
}


def cmd_export_symbols(a):
    _data, pe = load_exe(a.exe)
    if not os.path.isfile(a.names):
        sys.exit(f"error: names TSV not found: {a.names}")
    names = _read_names([a.names])
    rows = []
    for rva in sorted(names):
        rows.append((rva, "func" if rva else "data", names[rva]))
    os.makedirs(a.out_dir, exist_ok=True)
    seen = {}
    lines = [
        (
            f"// S2 names for x64dbg ({len(rows)} labels). Script tab -> Load -> "
            "this file -> Run; the main module must be the game exe."
        )
    ]
    for rva, _kind, name in rows:
        label = name.replace('"', "'")
        dup = seen.get(label, 0)
        seen[label] = dup + 1
        if dup:
            label = f"{label}_{dup}"
        lines.append(f'lbl mod.main()+{rva:x}, "{label}"')
    lines.append("ret")
    x64dbg = os.path.join(a.out_dir, "s2dev.x64dbg.txt")
    with open(x64dbg, "w", encoding="utf-8", newline="") as f:
        f.write("\r\n".join(lines) + "\r\n")

    def h8(value):
        return f"{value:08X}"

    secs = [s for s in pe.sections]
    out = [
        " Stalker2-Win64-Shipping",
        "",
        f" Timestamp is {pe.timestamp:x}",
        "",
        f" Preferred load address is {pe.image_base:016X}",
        "",
        " Start         Length     Name                   Class",
    ]
    for i, (name, _va, vsize, _raw, _rsize) in enumerate(secs):
        chars = pe.section_chars.get(name, 0)
        idx = f"{i + 1:04X}"
        chars_label = "CODE" if chars & 0x20 else "DATA"
        out.append(f" {idx}:00000000 {h8(vsize)}H {name:<23} {chars_label}")
    out.extend(
        [
            "",
            (
                "  Address         Publics by Value              Rva+Base               "
                "Lib:Object"
            ),
            "",
        ]
    )
    count = 0
    for rva, kind, name in rows:
        sec_i, sec = _section_index(pe, rva)
        if sec is None:
            continue
        va = f"{pe.image_base + rva:016X}"
        flag = "f  " if kind == "func" or kind in MAP_FUNC_KINDS else "   "
        out.append(
            f" {sec_i + 1:04X}:{h8(rva - sec[1])}       {name:<30} {va} {flag} {kind}"
        )
        count += 1
    out.extend(["", " entry point at        0001:00000000", ""])
    map_path = os.path.join(a.out_dir, "s2dev.map")
    with open(map_path, "w", encoding="utf-8", newline="") as f:
        f.write("\r\n".join(out) + "\r\n")
    print(f"export-symbols: {len(rows)} label(s), {count} map public(s) -> {a.out_dir}")


def _section_index(pe, rva):
    for i, sec in enumerate(pe.sections):
        if sec[1] <= rva < sec[1] + max(sec[2], sec[4]):
            return i, sec
    return -1, None


def add_common(parser):
    parser.add_argument(
        "--exe",
        default=pe_util.default_exe_path(),
        help="Stalker2-Win64-Shipping.exe (default: $S2_EXE or the Steam install)",
    )
    parser.add_argument(
        "--hooks",
        default=DEFAULT_HOOKS,
        help="hook manifest used for symbol annotations (default: data/hooks.tsv)",
    )


def build_parser():
    ap = argparse.ArgumentParser(
        prog="s2_re.py",
        description="Read-only static introspection of Stalker2-Win64-Shipping.exe.",
        epilog=(
            "Ghidra 12.2 + JDK 25 remain the tool for native C pseudocode "
            "(DecompDump.java) and UE SDK structs (ApplySdk.java). "
            "writes scans disp8 and disp32 store sites in parallel without Ghidra."
        ),
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("pdata", help="resolve the .pdata RUNTIME_FUNCTION at an RVA")
    p.add_argument("rva")
    add_common(p)
    p.set_defaults(func=cmd_pdata)

    p = sub.add_parser("disasm", help="disassemble a function or byte range")
    p.add_argument("rva")
    p.add_argument("--len", dest="length", default=None, help="byte count")
    p.add_argument("--raw", action="store_true", help="start at rva, ignore .pdata")
    add_common(p)
    p.set_defaults(func=cmd_disasm)

    p = sub.add_parser("pro", help="unique prologue AOB for hooks.tsv")
    p.add_argument("rva")
    p.add_argument("--min", default=None, help="initial window bytes (default 16)")
    p.add_argument("--max", default=None, help="maximum window bytes (default 256)")
    add_common(p)
    p.set_defaults(func=cmd_pro)

    p = sub.add_parser(
        "ufunc", help="locate FNameNativePtrPair entries for a UFunction"
    )
    p.add_argument("name")
    add_common(p)
    p.set_defaults(func=cmd_ufunc)

    p = sub.add_parser(
        "rtti", help="resolve MSVC RTTI, CompleteObjectLocator and vtable"
    )
    p.add_argument("regex")
    add_common(p)
    p.set_defaults(func=cmd_rtti)

    p = sub.add_parser("xref", help="find code and pointer references to an RVA")
    p.add_argument("rva")
    p.add_argument("--limit", type=int, default=60)
    add_common(p)
    p.set_defaults(func=cmd_xref)

    p = sub.add_parser(
        "writes", help="instructions storing to [reg+disp] (disp8 and disp32)"
    )
    p.add_argument("disp", help="hex displacement, or comma-separated list")
    p.add_argument("--callee", default=None, help="only functions calling this RVA")
    p.add_argument(
        "--jobs",
        type=int,
        default=min(8, os.cpu_count() or 4),
        help="scan threads (default: min(8, cpu count))",
    )
    add_common(p)
    p.set_defaults(func=cmd_writes)

    p = sub.add_parser("strings", help="search .rdata/.data strings")
    p.add_argument("regex")
    p.add_argument("--utf16", action="store_true")
    p.add_argument("--xrefs", action="store_true")
    p.add_argument("--limit", type=int, default=40)
    add_common(p)
    p.set_defaults(func=cmd_strings)

    p = sub.add_parser("qwords", help="dump qwords with section/function context")
    p.add_argument("rva")
    p.add_argument("count")
    add_common(p)
    p.set_defaults(func=cmd_qwords)

    p = sub.add_parser("aob", help="scan for an AOB pattern")
    p.add_argument("pattern")
    p.add_argument("--all-sections", action="store_true")
    p.add_argument("--limit", type=int, default=20)
    add_common(p)
    p.set_defaults(func=cmd_aob)

    p = sub.add_parser("export-names", help="hooks.tsv -> ApplyNames.java TSV")
    p.add_argument("--out", default=None)
    add_common(p)
    p.set_defaults(func=cmd_export_names)

    p = sub.add_parser(
        "port-hooks",
        help="migrate hook patterns to another build (dry run unless --write)",
    )
    p.add_argument("--old-exe", required=True)
    p.add_argument("--new-exe", required=True)
    p.add_argument("--buildchk", default=DEFAULT_BUILDCHK)
    p.add_argument("--build", default="", help="build id for the #exe headers")
    p.add_argument("--write", action="store_true", help="update hooks/buildchk tables")
    p.add_argument(
        "--force-write", action="store_true", help="--write even when rows failed"
    )
    add_common(p)
    p.set_defaults(func=cmd_port_hooks)

    p = sub.add_parser("index-decomp", help="index a DecompDump.java output tree")
    p.add_argument("--root", required=True)
    p.add_argument("--names", action="append", default=None)
    p.add_argument("--base", default="0x140000000")
    p.set_defaults(func=cmd_index_decomp)

    p = sub.add_parser("export-symbols", help="names TSV -> x64dbg labels + MAP")
    p.add_argument("--names", required=True)
    p.add_argument("--exe", default=pe_util.default_exe_path())
    p.add_argument("--out-dir", required=True)
    p.set_defaults(func=cmd_export_symbols)
    return ap


def main(argv=None):
    ap = build_parser()
    a = ap.parse_args(argv)
    a.func(a)


if __name__ == "__main__":
    main()
