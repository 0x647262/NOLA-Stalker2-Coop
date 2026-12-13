"""Offline checks for ``tools/pe_util.py`` and the pure-PE helpers of ``tools/s2_re.py``.

Runs with the standard library only under ``python -I`` and never reads the retail
executable: the PE32+ fixture, the decompile dump and the names TSV are synthetic.
Only the store-scan check runs in-process: a stdlib x86-64 length decoder, no capstone needed.
"""

from __future__ import annotations

import argparse
import contextlib
import io
import os
import struct
import sys
import tempfile
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))

import gen_buildchk
import pe_util
import s2_re

fails = 0


def check(ok, what):
    global fails
    label = "PASS" if ok else "FAIL"
    print(f"{label} {what}")
    if not ok:
        fails += 1


def build_pe(image_base=0x140000000):
    """A two-section PE32+ image with .text bytes 0x00..0xff and three .pdata rows."""
    opt_size = 240
    pe_off = 0x40
    opt = pe_off + 24
    sec_off = opt + opt_size
    text_raw, text_rva, text_size = 0x200, 0x1000, 0x1000
    pdata_raw, pdata_rva, pdata_size = 0x1200, 0x2000, 0x1000
    entries = (
        (0x1000, 0x1050, 0x3000),
        (0x1050, 0x1100, 0x3010),
        (0x1200, 0x1300, 0x3020),
    )
    dir_size = 12 * len(entries)
    data = bytearray(pdata_raw + pdata_size)
    data[0:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, pe_off)
    data[pe_off : pe_off + 4] = b"PE\0\0"
    struct.pack_into(
        "<HHIIIHH", data, pe_off + 4, 0x8664, 2, 0x5F000000, 0, 0, opt_size, 0x22
    )
    struct.pack_into("<H", data, opt, 0x20B)
    struct.pack_into("<Q", data, opt + 24, image_base)
    struct.pack_into("<I", data, opt + 56, 0x4000)
    struct.pack_into("<I", data, opt + 108, 16)
    struct.pack_into("<II", data, opt + 112 + 3 * 8, pdata_rva, dir_size)
    sections = (
        (b".text\0\0\0", text_size, text_rva, text_size, text_raw, 0x60000020),
        (b".pdata\0\0", pdata_size, pdata_rva, pdata_size, pdata_raw, 0x40000040),
    )
    for i, (name, vsize, va, rsize, raw, chars) in enumerate(sections):
        off = sec_off + 40 * i
        data[off : off + 8] = name
        struct.pack_into("<IIII", data, off + 8, vsize, va, rsize, raw)
        struct.pack_into("<I", data, off + 36, chars)
    data[text_raw : text_raw + text_size] = bytes(range(256)) * 16
    for i, (begin, end, unwind) in enumerate(entries):
        struct.pack_into("<III", data, pdata_raw + 12 * i, begin, end, unwind)
    return bytes(data)


def test_pe_util():
    data = build_pe()
    pe = pe_util.Pe(data)
    check(pe.image_base == 0x140000000, "Pe.image_base reads the PE32+ optional header")
    check(pe.text_vsize() == 0x1000, "Pe.text_vsize returns the .text virtual size")
    check(pe.section_by_name(".pdata") is not None, "Pe.section_by_name finds .pdata")
    check(
        pe.section_by_name(".rsrc") is None, "Pe.section_by_name misses absent sections"
    )
    check(pe.rva_to_off(0x1000) == 0x200, "Pe.rva_to_off maps .text start")
    check(pe.rva_to_off(0x1010) == 0x210, "Pe.rva_to_off maps inside .text")
    check(pe.rva_to_off(0x3000) is None, "Pe.rva_to_off rejects unmapped RVAs")
    check(pe.off_to_rva(0x210) == 0x1010, "Pe.off_to_rva maps inside .text")
    check(pe.off_to_rva(0x1200) == 0x2000, "Pe.off_to_rva maps .pdata start")
    check(pe.off_to_rva(0x10) is None, "Pe.off_to_rva rejects header offsets")
    check(pe.read(0x1000, 4) == b"\x00\x01\x02\x03", "Pe.read returns .text bytes")
    check(len(pe.pdata()) == 3, "Pe.pdata parses every RUNTIME_FUNCTION")
    check(pe.func_bounds(0x1000) == (0x1000, 0x1050), "func_bounds at a function start")
    check(pe.func_bounds(0x104F) == (0x1000, 0x1050), "func_bounds inside a function")
    check(pe.func_bounds(0x1050) == (0x1050, 0x1100), "func_bounds at the next start")
    check(pe.func_bounds(0x12FF) == (0x1200, 0x1300), "func_bounds at the last byte")
    check(pe.func_bounds(0x1300) is None, "func_bounds rejects past the last end")
    check(pe.func_bounds(0x500) is None, "func_bounds rejects RVAs before .pdata")
    check(
        pe.va(0x1000) == 0x140001000 and pe.rva_from_va(0x140001000) == 0x1000,
        "Pe.va / Pe.rva_from_va round-trip",
    )

    aob = pe_util.compile_aob("00 01 ?? 03")
    check(
        [m.start() for m in aob.finditer(b"\x00\x01\xff\x03")] == [0],
        "compile_aob wildcard",
    )
    check(
        pe_util.tokens_match(["00", "01", "??", "03"], b"\x00\x01\xff\x03"),
        "tokens_match hit",
    )
    check(
        not pe_util.tokens_match(["00", "02"], b"\x00\x01"),
        "tokens_match rejects a byte",
    )
    check(
        not pe_util.tokens_match(["00", "01"], b"\x00"),
        "tokens_match rejects short buffers",
    )


def test_norm_rva():
    pe = pe_util.Pe(build_pe())
    check(s2_re.norm_rva(pe, 0x14389E3B8) == 0x389E3B8, "norm_rva rebases a VA")
    check(s2_re.norm_rva(pe, 0x389E3B8) == 0x389E3B8, "norm_rva keeps an RVA")


def test_export_names():
    lines = [
        "#exe\tbuild=26123434",
        "name\tkind\trva\tat\taob\tpro\tvia\tval\tfn\tuse\tbuild\tfeature",
        "lshold.gate\tdetour\t389e3b8\t\t56 48\t\t\t\tFUN_14389e3b8\tx\t26123434\tlshold",
        (
            "ls.vf154\tdetour\t3679f5c\t\t56\t\t\t\tLoadingScreenWidget::vf_154"
            "\tx\t26123434\tlsskip"
        ),
        "inv.off.comp\toffset\t6b07eff\t\t48 8B\t\td32:3\t0x650\tFUN_1\tx\t26123434\titems",
        "pcompass.fade0\tpatch\t24ab1da\t24ab1d7\tF9\t\t\t\tFUN_2\tx\t26123434\tpcompass",
        "sid.pool\tread\tb10f588\t\t48 8D\t\t\t\tFUN_3\tx\t26123434\titems",
    ]
    with tempfile.TemporaryDirectory() as td:
        path = os.path.join(td, "hooks.tsv")
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines) + "\n")
        rows, skipped = s2_re.export_names_rows(path)
    check(len(rows) == 3 and skipped == 2, "export-names keeps 3 rows and skips 2")
    check(
        rows[0x389E3B8] == ("func", "nola::lshold_gate", "hooks.tsv:lshold"),
        "export-names synthesizes nola::<name> for FUN_* rows",
    )
    check(
        rows[0x3679F5C][1] == "LoadingScreenWidget::vf_154",
        "export-names keeps a real function name",
    )
    check(
        rows[0xB10F588][:2] == ("data", "nola::sid_pool"),
        "export-names maps read rows to data labels",
    )


def test_index_decomp():
    with tempfile.TemporaryDirectory() as td:
        addr = os.path.join(td, "addr")
        os.makedirs(addr)
        body = (
            "// ==== 4b6ee0 FUN_1404b6ee0 size=9 callers=1\n"
            "void f() {\n"
            "  g(); // FUN_140001000\n"
            "}\n"
        )
        with open(
            os.path.join(addr, "b_004b.c"), "w", encoding="utf-8", newline="\n"
        ) as f:
            f.write(body)
        idx = "4b6ee0\tFUN_1404b6ee0\taddr/b_004b.c\t1\t9\t1\n"
        with open(
            os.path.join(addr, "b_004b.idx"), "w", encoding="utf-8", newline="\n"
        ) as f:
            f.write(idx)
        with open(
            os.path.join(addr, "b_004b.fail"), "w", encoding="utf-8", newline="\n"
        ) as f:
            f.write("5000\tFUN_140005000\ttimed out\n")
        names = os.path.join(td, "names.tsv")
        with open(names, "w", encoding="utf-8", newline="\n") as f:
            f.write("rva\tkind\tname\tsource\n")
            f.write("4b6ee0\tfunc\tFoo::bar\tx\n")
            f.write("1000\tfunc\tBaz::qux\tx\n")
        s2_re.main(["index-decomp", "--root", td, "--names", names])
        with open(os.path.join(td, "index.tsv"), encoding="utf-8") as f:
            index = f.read()
        with open(os.path.join(td, "failures.tsv"), encoding="utf-8") as f:
            failures = f.read()
        ns_path = os.path.join(td, "ns", "Foo.c")
        with open(ns_path, encoding="utf-8") as f:
            ns_body = f.read()
    check(
        "4b6ee0\tFoo::bar\tns/Foo.c\t1\t9\t1" in index,
        "index-decomp rewrites the index row",
    )
    check("timed out" in failures, "index-decomp copies .fail rows into failures.tsv")
    check(
        "// ==== 4b6ee0 Foo::bar" in ns_body,
        "index-decomp rewrites the function header",
    )
    check(
        "Baz::qux" in ns_body and "FUN_140001000" not in ns_body,
        "index-decomp renames FUN_ tokens",
    )


def test_export_symbols():
    data = build_pe()
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "fixture.exe")
        with open(exe, "wb") as f:
            f.write(data)
        names = os.path.join(td, "names.tsv")
        with open(names, "w", encoding="utf-8", newline="\n") as f:
            f.write("rva\tkind\tname\tsource\n")
            f.write("1000\tfunc\tA::f\tx\n")
            f.write("1050\tfunc\tA::f\tx\n")
        out = os.path.join(td, "out")
        s2_re.main(["export-symbols", "--names", names, "--exe", exe, "--out-dir", out])
        with open(os.path.join(out, "s2dev.x64dbg.txt"), encoding="utf-8") as f:
            labels = f.read()
        with open(os.path.join(out, "s2dev.map"), encoding="utf-8") as f:
            mapping = f.read()
    check(
        'lbl mod.main()+1000, "A::f"' in labels, "export-symbols emits an x64dbg label"
    )
    check(
        'lbl mod.main()+1050, "A::f_1"' in labels,
        "export-symbols suffixes duplicate labels",
    )
    check(
        "Preferred load address is 0000000140000000" in mapping,
        "export-symbols MAP header",
    )
    check("0001:00000000" in mapping and "A::f" in mapping, "export-symbols MAP public")


def patched_pe(patches):
    """``build_pe()`` with each ``rva: bytes`` patch written into .text."""
    data = bytearray(build_pe())
    for rva, blob in patches.items():
        off = 0x200 + rva - 0x1000
        data[off : off + len(blob)] = blob
    return pe_util.Pe(bytes(data))


def test_via_target():
    pos = patched_pe({0x1003: struct.pack("<i", 0x48)})
    check(s2_re._via_target(pos, 0x1000, "d8:3") == 0x48, "via d8:3 reads disp8")
    check(s2_re._via_target(pos, 0x1000, "d32:3") == 0x48, "via d32:3 beside d8:3")
    check(
        s2_re._via_target(pos, 0x1000, "rip:3:7") == 0x1000 + 7 + 0x48,
        "via rip:3:7 beside d8:3",
    )
    neg = patched_pe({0x1003: struct.pack("<i", -8)})
    check(s2_re._via_target(neg, 0x1000, "d8:3") == -8, "via d8:3 sign-extends")
    check(s2_re._via_target(neg, 0x1000, "d32:3") == -8, "via d32:3 reads -8")
    check(s2_re._via_target(neg, 0x1000, "x9:3") is None, "via rejects unknown class")


MAN_HEAD = "name\tkind\trva\tat\taob\tpro\tvia\tval\tfn\tuse\tbuild\tfeature\n"


def gen_image(patches):
    """Raw bytes of ``build_pe()`` with each ``rva: bytes`` patch written into .text."""
    data = bytearray(build_pe())
    for rva, blob in patches.items():
        off = 0x200 + rva - 0x1000
        data[off : off + len(blob)] = blob
    return bytes(data)


def gen_run(data, manifest_rows, sources):
    """``gen_buildchk.generate`` on a synthetic image, manifest and source tree."""
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "src")
        os.mkdir(src)
        for name, text in sources.items():
            with open(os.path.join(src, name), "w", encoding="utf-8") as f:
                f.write(text)
        man = os.path.join(td, "hooks.tsv")
        with open(man, "w", encoding="utf-8", newline="") as f:
            f.write(MAN_HEAD + "".join("\t".join(r) + "\n" for r in manifest_rows))
        with mock.patch.object(pe_util.Pe, "version", return_value="1.0.0.0"):
            return gen_buildchk.generate(data, man, src, build="1")


def gen_fails(data, manifest_rows):
    try:
        gen_run(data, manifest_rows, {})
    except SystemExit as exc:
        return str(exc)
    return None


def test_buildchk_generate():
    glob = 0x2500
    code = (
        b"\x48\x8b\x05"
        + struct.pack("<i", glob - (0x1120 + 7))
        + b"\xde\xad\xc0\xde\x0f\x0b"
    )
    data = gen_image({0x1120: code})
    aob = "48 8B 05 ?? ?? ?? ?? DE AD C0 DE"
    row = [
        "lowglob",
        "read",
        f"{glob:x}",
        "1120",
        aob,
        "",
        "rip:3:7",
        "",
        "",
        "",
        "1",
        "t",
    ]
    src = {
        "s2m_low.cpp": (
            f"constexpr uintptr_t kGlob = 0x{glob:x};\n"
            "const uint32_t kLeafRva = 0x1200;\n"
            "auto *q = exe() + 0x1010;\n"
        ),
        "s2m_base.cpp": "auto *p = exe() + 0x1400;\nauto *v = cmc + 0x1500;\nconst uint32_t kLeaf = 0x1600;\n",
    }
    g = gen_run(data, [row], src)
    by_rva = {r["rva"]: r for r in g["rows"]}
    check(
        sorted(by_rva) == [0x1200, 0x1400, glob]
        and by_rva[0x1200]["name"] == "s2m_low"
        and by_rva[0x1400]["name"] == "s2m_base"
        and g["manifest"] == 1
        and g["extra"] == 2
        and g["via_ok"] == 1,
        "generate: a read row and exe-relative literals below 0x100000 are covered",
    )
    why = {rva: w for rva, _where, w, _text in g["skipped"]}
    check(
        "covered by the hook manifest" in why.get(glob, "")
        and "not a function start" in why.get(0x1010, ""),
        "generate: a manifest global is covered, a struct offset inside a function is skipped",
    )
    check(
        "not an exe-relative" in why.get(0x1500, "")
        and "not an exe-relative" in why.get(0x1600, ""),
        "generate: a low literal that is not an exe-relative sum or Rva constant is skipped",
    )
    bad = list(row)
    bad[2] = f"{glob + 4:x}"
    err = gen_fails(data, [bad])
    check(
        err is not None and "via rip:3:7 resolves to 2500 but the row says 2504" in err,
        "generate: a read row whose via resolves elsewhere is rejected",
    )
    nov = list(row)
    nov[6] = ""
    err = gen_fails(data, [nov])
    check(
        err is not None and "needs a via" in err,
        "generate: a read row without a via is rejected",
    )
    dup = ["dup", "call", "1000", "", "00 01 02 03", "", "", "", "", "", "1", "t"]
    err = gen_fails(data, [dup])
    check(
        err is not None and "matches more than 1 times" in err,
        "generate: an anchor that matches twice is rejected",
    )
    unres = list(row)
    unres[1] = "call"
    unres[2] = "1120"
    unres[6] = "x9:3"
    err = gen_fails(data, [unres])
    check(
        err is not None and "via x9:3 resolves to nothing" in err,
        "generate: a via that does not resolve is rejected even without an expected target",
    )
    noval = list(row)
    noval[1] = "offset"
    err = gen_fails(data, [noval])
    check(
        err is not None and "offset needs a val" in err,
        "generate: an offset row without a val is rejected",
    )
    srcs = {
        "a_low.cpp": "const uint32_t kLeaf = 0x1400;\n",
        "b_base.cpp": "auto *p = exe() + 0x1400;\n",
    }
    g = gen_run(data, [row], srcs)
    check(
        {r["rva"]: r["name"] for r in g["rows"]}.get(0x1400) == "b_base",
        "generate: a rejected low literal does not hide a later exe-relative one at the same rva",
    )


def tsv_text(rows):
    return "\n".join("\t".join(r) for r in rows) + "\n"


def test_apply_port_updates():
    hook_cols = s2_re.MAN_COLS
    hooks = tsv_text(
        [
            ["#exe", "build=26123434", "ts=2b1aeebf", "sizeofimage=b954000"]
            + ["filesize=174735920", "md5=3bce2bc3a558236d8928dc55ffc3517c"],
            hook_cols,
            [
                "lshold.gate",
                "detour",
                "389e3b8",
                "",
                "56 48",
                "",
                "",
                "",
                "FUN_1",
                "x",
                "26123434",
                "lshold",
            ],
            [
                "sid.pool",
                "read",
                "b10f588",
                "6b07f1a",
                "48 8D",
                "",
                "rip:3:7",
                "",
                "FUN_3",
                "x",
                "26123434",
                "items",
            ],
            [
                "inv.off.comp",
                "offset",
                "6b07eff",
                "",
                "48 8B",
                "",
                "d32:3",
                "0x650",
                "FUN_1",
                "x",
                "26123434",
                "items",
            ],
            [
                "menu.off8",
                "offset",
                "6b07f00",
                "",
                "48 8B",
                "",
                "d8:3",
                "0x8",
                "FUN_1",
                "x",
                "26123434",
                "items",
            ],
        ]
    )
    bc_cols = s2_re.BC_COLS
    buildchk = tsv_text(
        [
            ["#exe", "ts=2b1aeebf", "textvs=7cae8c8", "ver=5.5.4.0", "build=26123434"],
            bc_cols,
            ["lshold.gate", "389e3b8", "389e3b8", "manifest:lshold", "56 48"],
            ["lshold.guard", "389e3c0", "389e3c0", "lshold.cpp", "74 ?? 48 83"],
            ["ls.note", "3679f5c", "3679f70", "ls.cpp", "48 89"],
        ]
    )
    meta = {
        "ts": "2c000001",
        "sizeofimage": "b960000",
        "filesize": "174735921",
        "md5": "ab" * 16,
        "textvs": "7cae8c9",
        "ver": "5.5.4.0",
        "build": "26200001",
    }
    results = [
        {
            "origin": "hooks",
            "row": 0,
            "at_col": False,
            "via": "",
            "tokens": ["56", "48"],
            "grew": False,
            "new_at": 0x389E4B8,
            "new_target": None,
        },
        {
            "origin": "hooks",
            "row": 1,
            "at_col": True,
            "via": "rip:3:7",
            "tokens": ["48", "8D"],
            "grew": False,
            "new_at": 0x6B07FA2,
            "new_target": 0xB10F600,
        },
        {
            "origin": "hooks",
            "row": 2,
            "at_col": False,
            "via": "d32:3",
            "tokens": ["48", "8B", "??", "00"],
            "grew": True,
            "new_at": 0x6B08000,
            "new_target": 0x658,
        },
        {
            "origin": "hooks",
            "row": 3,
            "at_col": False,
            "via": "d8:3",
            "tokens": ["48", "8B"],
            "grew": False,
            "new_at": 0x6B09000,
            "new_target": -8,
        },
        {
            "origin": "buildchk",
            "row": 1,
            "rva_is_at": True,
            "via": "",
            "tokens": ["74", "??", "48", "89"],
            "grew": True,
            "new_at": 0x389E4C8,
            "new_target": None,
        },
        {
            "origin": "buildchk",
            "row": 2,
            "rva_is_at": False,
            "via": "",
            "tokens": ["48", "89"],
            "grew": False,
            "new_at": 0x3679F80,
            "new_target": None,
        },
    ]
    new_hooks, new_bc = s2_re.apply_port_updates(hooks, buildchk, results, meta)
    check(
        new_hooks.split("\n")[0]
        == "#exe\tbuild=26200001\tts=2c000001\tsizeofimage=b960000\tfilesize=174735921"
        "\tmd5=" + "ab" * 16,
        "port updates rewrite the hooks #exe header and keep unlisted keys",
    )
    cells = [line.split("\t") for line in new_hooks.split("\n")[2:] if line]
    check(all(len(c) == 12 for c in cells), "port updates keep 12 cells per hooks row")
    check(
        [c[8] for c in cells] == ["FUN_1", "FUN_3", "FUN_1", "FUN_1"]
        and [c[11] for c in cells] == ["lshold", "items", "items", "items"],
        "port updates leave fn and feature cells in place",
    )
    with tempfile.TemporaryDirectory() as td:
        hp = os.path.join(td, "hooks.tsv")
        bp = os.path.join(td, "buildchk.tsv")
        with open(hp, "w", encoding="utf-8", newline="") as f:
            f.write(new_hooks)
        with open(bp, "w", encoding="utf-8", newline="") as f:
            f.write(new_bc)
        h = {r["name"]: r for r in s2_re.read_table(hp, hook_cols)}
        b = {r["name"]: r for r in s2_re.read_table(bp, bc_cols)}
    check(
        h["lshold.gate"]["rva"] == "389e4b8"
        and h["lshold.gate"]["at"] == ""
        and h["lshold.gate"]["aob"] == "56 48"
        and h["lshold.gate"]["build"] == "26200001",
        "port updates move an anchorless hooks row and keep its pattern",
    )
    check(
        h["sid.pool"]["at"] == "6b07fa2"
        and h["sid.pool"]["rva"] == "b10f600"
        and h["sid.pool"]["via"] == "rip:3:7",
        "port updates move a rip row's anchor and target",
    )
    check(
        h["inv.off.comp"]["val"] == "0x658"
        and h["inv.off.comp"]["rva"] == "6b08000"
        and h["inv.off.comp"]["aob"] == "48 8B ?? 00",
        "port updates write a d32 offset and its widened pattern",
    )
    check(
        h["menu.off8"]["val"] == "-0x8" and h["menu.off8"]["rva"] == "6b09000",
        "port updates write a negative d8 offset",
    )
    check(
        b["lshold.guard"]["rva"] == "389e4c8"
        and b["lshold.guard"]["at"] == "389e4c8"
        and b["lshold.guard"]["pattern"] == "74 ?? 48 89",
        "port updates move a buildchk row whose rva is its anchor",
    )
    check(
        b["ls.note"]["rva"] == "3679f5c"
        and b["ls.note"]["at"] == "3679f80"
        and b["ls.note"]["pattern"] == "48 89",
        "port updates move only the anchor of an interior buildchk row",
    )
    check(b["lshold.gate"]["at"] == "389e3b8", "port updates leave manifest rows alone")
    check(
        new_bc.split("\n")[0]
        == "#exe\tts=2c000001\ttextvs=7cae8c9\tver=5.5.4.0\tbuild=26200001",
        "port updates rewrite the buildchk #exe header",
    )
    check(
        s2_re.apply_port_updates(hooks, None, results[:1], meta)[1] is None,
        "port updates without a buildchk table return None for it",
    )


def _text_pe(text):
    """``build_pe()`` with ``text`` written at the start of .text; the rest keeps the fixture bytes."""
    data = bytearray(build_pe())
    data[0x200 : 0x200 + len(text)] = text
    return bytes(data)


def _sites(code, disps, jobs=1, spans=None):
    """``(sites, undecodable)`` of ``code`` loaded at RVA 0x1000, one function per span."""
    buf = bytes(code)
    return s2_re._scan_writes(buf, 0x1000, disps, spans or [(0, len(buf))], jobs)


def test_writes_decode():
    # 0x44 inside immediates and non-store operands must never be a store hit.
    false_pos = bytes.fromhex(
        "c7 43 20 44 44 44 44"  # mov dword [rbx+0x20], 0x44444444
        "83 c0 44"  # add eax, 0x44
        "48 8d 41 44"  # lea rax, [rcx+0x44]
        "b8 44 00 00 00"  # mov eax, 0x44
        "66 c7 40 10 44 00"  # mov word [rax+0x10], 0x44
        "c7 43 20 89 41 44 00"  # mov dword [rbx+0x20], imm32 embedding 89 41 44
    )
    sites, bad = _sites(false_pos, (0x44,))
    check(
        sites == [] and bad == 0, "writes: 0x44 in immediates or lea/add gives 0 hits"
    )
    sites, _ = _sites(false_pos, (0x20,))
    check(
        [s[0] for s in sites] == [0x1000, 0x1000 + 25],
        "writes: stores at disp 0x20 are found, the embedded 89 41 44 is not decoded",
    )

    stores = bytes.fromhex(
        "89 41 44"  # mov [rcx+0x44], eax: disp8
        "89 81 44 00 00 00"  # mov [rcx+0x00000044], eax: disp32 encoding
        "89 41 f0"  # mov [rcx-0x10], eax: negative disp8
        "89 04 25 44 00 00 00"  # mov [0x44], eax: SIB, disp32, no base
        "89 05 44 00 00 00"  # mov [rip+0x44], eax: RIP-relative, not a struct field
        "8b 41 44"  # mov eax, [rcx+0x44]: load
        "83 79 44 00"  # cmp dword [rcx+0x44], 0
        "89 81 f0 ff ff ff"  # mov [rcx-0x10], eax: disp32 encoding of -0x10
    )
    got = [s[0] for s in _sites(stores, (0x44,))[0]]
    check(
        got == [0x1000, 0x1003, 0x100C],
        "writes: disp8, disp32 and SIB disp32 stores hit; RIP, load and cmp do not",
    )
    got = [s[0] for s in _sites(stores, (0xFFFFFFF0,))[0]]
    check(
        got == [0x1009, 0x1020],
        "writes: negative disp8 and disp32 match the 32-bit displacement pattern",
    )

    forms = bytes.fromhex(
        "48 89 41 44"  # mov [rcx+0x44], rax
        "66 89 41 44"  # mov [rcx+0x44], ax
        "f0 0f b1 41 44"  # lock cmpxchg [rcx+0x44], eax
        "c5 f8 11 41 44"  # vmovups [rcx+0x44], xmm0 (VEX)
    )
    labels = [s[1] for s in _sites(forms, (0x44,))[0]]
    check(
        labels == ["89", "89", "0F B1", "v0F 11"],
        "writes: REX, operand-size, lock and VEX prefixes decode to their stores",
    )
    sites, bad = _sites(b"\x06", (0x44,))
    check(sites == [] and bad == 1, "writes: an invalid opcode is counted, not decoded")

    chunk = s2_re._CHUNK
    s2_re._CHUNK = 3
    try:
        pooled = _sites(
            stores, (0x44, 0xFFFFFFF0), jobs=2, spans=[(0, 3), (3, len(stores))]
        )
    finally:
        s2_re._CHUNK = chunk
    check(
        pooled == _sites(stores, (0x44, 0xFFFFFFF0)),
        "writes: a process-pool run over instruction-aligned spans matches the in-process scan",
    )


def test_function_spans():
    pe = pe_util.Pe(build_pe())
    spans = s2_re._function_spans(pe, bytes(range(256)) * 16, 0x1000)
    check(
        spans
        == [(0, 0x50), (0x50, 0x100), (0x101, 0x200), (0x200, 0x300), (0x301, 0x1000)],
        "writes scans the .pdata functions and the leaf islands in the gaps between them",
    )


def test_writes_leaf_islands():
    # x64 leaves have no .pdata row: a leaf stored between two .pdata functions must be scanned.
    text = bytearray(b"\xcc" * 0x1000)
    text[0x000] = 0xC3  # ret: .pdata 0x1000-0x1050
    text[0x050] = 0xC3  # ret: .pdata 0x1050-0x1100
    text[0x110:0x114] = bytes.fromhex("89 48 44 c3")  # mov [rax+0x44], ecx; ret
    text[0x200] = 0xC3  # ret: .pdata 0x1200-0x1300
    buf = bytes(text)
    pe = pe_util.Pe(build_pe())
    spans = s2_re._function_spans(pe, buf, 0x1000)
    sites, bad = s2_re._scan_writes(buf, 0x1000, (0x44,), spans, 1)
    check(
        sites == [(0x1110, "89", 0x44)] and bad == 0,
        "writes finds a leaf store in the padding between .pdata functions",
    )


def test_port_hooks_write():
    marker = bytes.fromhex("deadbeef13370c0f")
    aob = " ".join(f"{b:02X}" for b in marker)
    texts = {
        "old": b"\x90" * 0x40 + marker + b"\x90" * 0x40,
        "new": b"\x90" * 0x80 + marker + b"\x90" * 0x40,
        "newer": b"\x90" * 0x100 + marker + b"\x90" * 0x40,
    }
    with tempfile.TemporaryDirectory() as tmp:
        exes = {}
        for name, text in texts.items():
            exes[name] = os.path.join(tmp, name + ".exe")
            with open(exes[name], "wb") as f:
                f.write(_text_pe(text))
        hooks = os.path.join(tmp, "hooks.tsv")
        with open(hooks, "w", encoding="utf-8", newline="") as f:
            f.write(
                "name\tkind\trva\tat\taob\tpro\tvia\tval\tfn\tuse\tbuild\tfeature\n"
            )
            f.write(f"probe\tfunc\t1040\t\t{aob}\t\t\t\t\t\t\t\n")
        missing = os.path.join(tmp, "no_buildchk.tsv")

        def args(new_exe):
            return argparse.Namespace(
                old_exe=None,
                new_exe=new_exe,
                hooks=hooks,
                buildchk=missing,
                build="",
                write=True,
                force_write=False,
            )

        with contextlib.redirect_stdout(io.StringIO()):
            s2_re.cmd_port_hooks(args(exes["new"]))
        with open(hooks, encoding="utf-8") as f:
            written = f.read()
        check(
            "\t1080\t" in written and "\t1040\t" not in written,
            "port-hooks --write without --old-exe updates the row to the new RVA",
        )
        failing = mock.patch.object(os, "replace", side_effect=OSError("disk full"))
        raised = False
        with failing, contextlib.redirect_stdout(io.StringIO()):
            try:
                s2_re.cmd_port_hooks(args(exes["newer"]))
            except OSError:
                raised = True
        with open(hooks, encoding="utf-8") as f:
            unchanged = f.read() == written
        leftovers = [n for n in os.listdir(tmp) if n.endswith(".tmp")]
        check(
            raised and unchanged and not leftovers,
            "port-hooks --write is atomic: a failed replace keeps the table and removes temp files",
        )


def main():
    test_pe_util()
    test_norm_rva()
    test_export_names()
    test_index_decomp()
    test_export_symbols()
    test_via_target()
    test_buildchk_generate()
    test_apply_port_updates()
    test_writes_decode()
    test_function_spans()
    test_writes_leaf_islands()
    test_port_hooks_write()
    print(f"test_pe_re: {fails} fail")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
