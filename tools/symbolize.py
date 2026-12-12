"""Offline NolaNative symbolizer: maps RVAs and seh.fault log addresses to PDB symbols.

Pure standard library, so it runs under ``python -I``. ``llvm-symbolizer`` (from $NOLA_LLVM, PATH
or a Visual Studio LLVM install) reads the PE image, so it needs NolaNative.dll whose RSDS record
matches the PDB (``--dll``, or ``<stem>.dll`` beside ``--pdb``). Without one, Windows
``dbghelp.dll`` loads the PDB directly. Addresses are image RVAs: ``NolaNative.dll+0x1a2b``,
``main.dll+0x1a2b`` or a hex value. Absolute addresses from logs are rebased with ``--base`` or
the ``seh.bases nola=`` line of the log.

Examples:
  python -I tools/symbolize.py --pdb dist/symbols/NolaNative-<GUID>-<age>.pdb 0x1a2b
  python -I tools/symbolize.py --symbols-dir dist/symbols --dll NolaNative.dll \
      --log nola.log
"""

import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
from typing import NoReturn

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

from stage_dist import pdb_info, pe_rsds_info

EXIT_USAGE = 2
EXIT_NO_BACKEND = 3
MAX_SYM_NAME = 2000

_MODULE_RVA_RE = re.compile(
    r"^(?:NolaNative|main)\.dll\+(?:0x)?([0-9a-fA-F]+)$", re.IGNORECASE
)
_HEX_RE = re.compile(r"^(?:0x)?([0-9a-fA-F]+)$", re.IGNORECASE)
_SEH_RE = re.compile(r"\bseh\.fault\s+(.*)$")
_BASES_RE = re.compile(r"\bseh\.bases\s+(.*)$")
_KV_RE = re.compile(r'(\w+)=("[^"]*"|\S+)')


def fail(msg, code=EXIT_USAGE) -> NoReturn:
    print("ERROR: " + msg, file=sys.stderr)
    sys.exit(code)


def to_rva(value, base=None):
    """Rebase an absolute address at or above ``base``; smaller values are already RVAs."""
    if base is not None and value >= base:
        return value - base
    return value


def parse_rva_token(tok, base=None):
    """Parse ``0x1a2b``, ``1a2b``, ``NolaNative.dll+0x1a2b`` or ``main.dll+0x1a2b`` to an RVA.

    Bare hex is always read as hexadecimal. Returns None for anything else.
    """
    tok = tok.strip()
    m = _MODULE_RVA_RE.match(tok)
    if m:
        return int(m.group(1), 16)
    m = _HEX_RE.match(tok)
    if m:
        return to_rva(int(m.group(1), 16), base)
    return None


def _int_or_none(text):
    if text is None:
        return None
    try:
        return int(text, 0)
    except ValueError:
        return None


def _kv(text):
    """``key=value`` pairs of one log line with quotes stripped."""
    return {k: v.strip('"') for k, v in _KV_RE.findall(text)}


def extract_seh_fault_addrs(log_text):
    """One dict per ``seh.fault`` line: seq, site, code, where, rip, caller, rip_rva, caller_rva, addr.

    Numeric fields are ints (None when absent). rip, caller and addr are absolute values as
    logged; rip_rva and caller_rva are image RVAs.
    """
    out = []
    for line in log_text.splitlines():
        m = _SEH_RE.search(line)
        if not m:
            continue
        kv = _kv(m.group(1))
        out.append(
            {
                "seq": _int_or_none(kv.get("seq")),
                "site": kv.get("site", ""),
                "code": _int_or_none(kv.get("code")),
                "where": kv.get("where", ""),
                "rip": _int_or_none(kv.get("rip")),
                "caller": _int_or_none(kv.get("caller")),
                "rip_rva": _int_or_none(kv.get("rip_rva")),
                "caller_rva": _int_or_none(kv.get("caller_rva")),
                "addr": _int_or_none(kv.get("addr")),
            }
        )
    return out


def extract_seh_bases(log_text):
    """Image bases from ``seh.bases exe=0x.. nola=0x..`` lines; later lines win, absent keys omitted."""
    bases = {}
    for line in log_text.splitlines():
        m = _BASES_RE.search(line)
        if m:
            kv = _kv(m.group(1))
            for key in ("exe", "nola"):
                value = _int_or_none(kv.get(key))
                if value is not None:
                    bases[key] = value
    return bases


def find_llvm_symbolizer():
    """llvm-symbolizer from $NOLA_LLVM, PATH or a Visual Studio LLVM install; None if absent."""
    env = os.environ.get("NOLA_LLVM", "")
    if env:
        if os.path.isfile(env):
            return env
        for d in (env, os.path.join(env, "bin")):
            for name in ("llvm-symbolizer.exe", "llvm-symbolizer"):
                p = os.path.join(d, name)
                if os.path.isfile(p):
                    return p
    found = shutil.which("llvm-symbolizer")
    if found:
        return found
    roots = {os.environ.get(k, "") for k in ("ProgramFiles", "ProgramFiles(x86)")}
    for root in sorted(r for r in roots if r):
        pat = os.path.join(
            root,
            "Microsoft Visual Studio",
            "*",
            "*",
            "VC",
            "Tools",
            "Llvm",
            "x64",
            "bin",
            "llvm-symbolizer.exe",
        )
        hits = sorted(glob.glob(pat))
        if hits:
            return hits[-1]
    return None


def resolve_llvm(exe, dll, rvas):
    """Resolve RVAs with llvm-symbolizer against the PE image ``dll``; one (function, file:line) pair per RVA."""
    query = "".join(f"0x{r:x}\n" for r in rvas)
    proc = subprocess.run(
        [
            exe,
            f"--obj={dll}",
            "--relative-address",
            "--output-style=LLVM",
            "--demangle",
        ],
        input=query,
        capture_output=True,
        text=True,
        timeout=300,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"llvm-symbolizer exited {proc.returncode}: {proc.stderr.strip()}"
        )
    # LLVM style: per address, one or more (function, file:line:col) line pairs, then a blank line.
    groups = [[]]
    for line in proc.stdout.splitlines():
        if line.strip():
            groups[-1].append(line)
        elif groups[-1]:
            groups.append([])
    results = []
    for i in range(len(rvas)):
        g = groups[i] if i < len(groups) else []
        func = g[0] if g else "??"
        loc = g[1] if len(g) > 1 else "??:0"
        results.append((func, loc))
    return results


def _module_span(rvas):
    """DllSize for SymLoadModuleExW: past the highest RVA, held to the 32-bit DWORD the API takes."""
    return min(max(rvas) + 0x1000, 0x7FFFFFFF)


def resolve_dbghelp(pdb, rvas):
    """Resolve RVAs through dbghelp.dll by loading the PDB as a virtual module (Windows only)."""
    if os.name != "nt":
        raise RuntimeError("the dbghelp backend requires Windows")
    import ctypes
    from ctypes import wintypes

    class SymbolInfoW(ctypes.Structure):
        _fields_ = [
            ("SizeOfStruct", ctypes.c_ulong),
            ("TypeIndex", ctypes.c_ulong),
            ("Reserved", ctypes.c_uint64 * 2),
            ("Index", ctypes.c_ulong),
            ("Size", ctypes.c_ulong),
            ("ModBase", ctypes.c_uint64),
            ("Flags", ctypes.c_ulong),
            ("Value", ctypes.c_uint64),
            ("Address", ctypes.c_uint64),
            ("Register", ctypes.c_ulong),
            ("Scope", ctypes.c_ulong),
            ("Tag", ctypes.c_ulong),
            ("NameLen", ctypes.c_ulong),
            ("MaxNameLen", ctypes.c_ulong),
            ("Name", ctypes.c_wchar * 1),
        ]

    class LineW64(ctypes.Structure):
        _fields_ = [
            ("SizeOfStruct", ctypes.c_ulong),
            ("Key", ctypes.c_void_p),
            ("LineNumber", ctypes.c_ulong),
            ("FileName", ctypes.c_wchar_p),
            ("Address", ctypes.c_uint64),
        ]

    dbg = ctypes.WinDLL("dbghelp")
    k32 = ctypes.WinDLL("kernel32")
    k32.GetCurrentProcess.restype = wintypes.HANDLE
    dbg.SymInitializeW.argtypes = [wintypes.HANDLE, wintypes.LPCWSTR, wintypes.BOOL]
    dbg.SymInitializeW.restype = wintypes.BOOL
    dbg.SymLoadModuleExW.argtypes = [
        wintypes.HANDLE,
        wintypes.HANDLE,
        wintypes.LPCWSTR,
        wintypes.LPCWSTR,
        ctypes.c_uint64,
        ctypes.c_ulong,
        ctypes.c_void_p,
        ctypes.c_ulong,
    ]
    dbg.SymLoadModuleExW.restype = ctypes.c_uint64
    dbg.SymFromAddrW.argtypes = [
        wintypes.HANDLE,
        ctypes.c_uint64,
        ctypes.POINTER(ctypes.c_uint64),
        ctypes.POINTER(SymbolInfoW),
    ]
    dbg.SymFromAddrW.restype = wintypes.BOOL
    dbg.SymGetLineFromAddrW64.argtypes = [
        wintypes.HANDLE,
        ctypes.c_uint64,
        ctypes.POINTER(ctypes.c_ulong),
        ctypes.POINTER(LineW64),
    ]
    dbg.SymGetLineFromAddrW64.restype = wintypes.BOOL
    dbg.SymUnloadModule64.argtypes = [wintypes.HANDLE, ctypes.c_uint64]
    dbg.SymUnloadModule64.restype = wintypes.BOOL
    dbg.SymCleanup.argtypes = [wintypes.HANDLE]
    dbg.SymCleanup.restype = wintypes.BOOL

    proc = k32.GetCurrentProcess()
    base = 0x10000000
    size = _module_span(rvas)
    if not dbg.SymInitializeW(proc, None, False):
        raise ctypes.WinError()
    try:
        mod = dbg.SymLoadModuleExW(proc, None, pdb, None, base, size, None, 0)
        if not mod:
            raise ctypes.WinError()
        try:
            buf = ctypes.create_string_buffer(
                ctypes.sizeof(SymbolInfoW) + 2 * MAX_SYM_NAME
            )
            sym = SymbolInfoW.from_buffer(buf)
            out = []
            for rva in rvas:
                addr = base + rva
                sym.SizeOfStruct = ctypes.sizeof(SymbolInfoW)
                sym.MaxNameLen = MAX_SYM_NAME
                func = "??"
                disp = ctypes.c_uint64()
                if dbg.SymFromAddrW(
                    proc, addr, ctypes.byref(disp), ctypes.pointer(sym)
                ):
                    func = ctypes.wstring_at(
                        ctypes.addressof(sym) + SymbolInfoW.Name.offset, sym.NameLen
                    )
                line = LineW64()
                line.SizeOfStruct = ctypes.sizeof(LineW64)
                ldisp = ctypes.c_ulong()
                loc = "??:0"
                if dbg.SymGetLineFromAddrW64(
                    proc, addr, ctypes.byref(ldisp), ctypes.byref(line)
                ):
                    loc = f"{line.FileName}:{line.LineNumber}"
                out.append((func, loc))
            return out
        finally:
            dbg.SymUnloadModule64(proc, mod)
    finally:
        dbg.SymCleanup(proc)


def _on_windows():
    return os.name == "nt"


NO_DLL_HINT = "llvm-symbolizer reads the PE image: pass --dll NolaNative.dll whose RSDS matches the PDB"


def pick_backend(choice, dll):
    """Return ``("llvm", exe)`` or ``("dbghelp", None)``; exits when the request has no usable backend.

    llvm-symbolizer needs ``dll``: it cannot read a bare PDB. So ``auto`` goes straight to dbghelp
    on Windows when no matching DLL exists.
    """
    if choice == "dbghelp":
        if not _on_windows():
            fail("the dbghelp backend requires Windows", EXIT_NO_BACKEND)
        return "dbghelp", None
    exe = find_llvm_symbolizer()
    if choice == "llvm":
        if exe is None:
            fail(
                "llvm-symbolizer not found (set NOLA_LLVM or add it to PATH)",
                EXIT_NO_BACKEND,
            )
        if dll is None:
            fail(NO_DLL_HINT, EXIT_NO_BACKEND)
        return "llvm", exe
    if exe is not None and dll is not None:
        return "llvm", exe
    if _on_windows():
        return "dbghelp", None
    fail(
        "no symbol backend: install llvm-symbolizer (NOLA_LLVM, PATH or VS LLVM) and pass --dll, or run on Windows",
        EXIT_NO_BACKEND,
    )


def resolve_pdb(args):
    """The PDB to use: --pdb, or the NolaNative-<GUID>-<age>.pdb matching --dll or --guid."""
    if args.pdb:
        if not os.path.isfile(args.pdb):
            fail(f"PDB not found: {args.pdb}")
        return args.pdb
    if not args.symbols_dir:
        fail("pass --pdb or --symbols-dir")
    if args.guid:
        m = re.fullmatch(r"([0-9A-Fa-f]{32})-(\d+)", args.guid)
        if not m:
            fail("--guid must look like <32 hex digits>-<age>")
        key = (m.group(1).upper(), int(m.group(2)))
    elif args.dll:
        if not os.path.isfile(args.dll):
            fail(f"DLL not found: {args.dll}")
        with open(args.dll, "rb") as f:
            info = pe_rsds_info(f.read())
        if info is None:
            fail(f"{args.dll} has no CodeView RSDS record")
        key = (info[0], info[1])
    else:
        fail("--symbols-dir needs --dll or --guid")
    name = f"NolaNative-{key[0]}-{key[1]}.pdb"
    path = os.path.join(args.symbols_dir, name)
    if not os.path.isfile(path):
        fail(f"no {name} in {args.symbols_dir}")
    if pdb_info(path) != key:
        fail(f"{path} does not carry GUID/age {key[0]}-{key[1]}")
    return path


def resolve_dll(args, pdb):
    """NolaNative.dll whose RSDS record names ``pdb``: --dll, else a sibling ``<stem>.dll``.

    None when no matching DLL exists. An explicit --dll that does not match is an error; a
    sibling that does not match is ignored.
    """
    cand = args.dll or os.path.splitext(pdb)[0] + ".dll"
    if not os.path.isfile(cand):
        if args.dll:
            fail(f"DLL not found: {args.dll}")
        return None
    with open(cand, "rb") as f:
        info = pe_rsds_info(f.read())
    key = pdb_info(pdb)
    if info is None or key is None or (info[0], info[1]) != key:
        if args.dll:
            fail(f"{cand} does not match {pdb} (GUID/age)")
        return None
    return cand


def _dbghelp_or_fail(pdb, rvas):
    try:
        return resolve_dbghelp(pdb, rvas)
    except (RuntimeError, OSError) as e:
        fail(f"dbghelp backend failed: {e}", 1)


def resolve_rvas(choice, pdb, dll, rvas):
    """``(backend, [(function, file:line)])``. Under ``auto`` on Windows, an llvm run that fails or
    resolves nothing (the DLL's RSDS path not readable) falls back to dbghelp."""
    kind, exe = pick_backend(choice, dll)
    if kind == "dbghelp":
        return kind, _dbghelp_or_fail(pdb, rvas)
    try:
        results = resolve_llvm(exe, dll, rvas)
    except (RuntimeError, OSError, subprocess.SubprocessError) as e:
        if choice != "auto" or not _on_windows():
            fail(f"llvm backend failed: {e}", 1)
        print(f"symbolize: llvm backend failed ({e}); using dbghelp", file=sys.stderr)
        return "dbghelp", _dbghelp_or_fail(pdb, rvas)
    if (
        choice == "auto"
        and _on_windows()
        and all(func.startswith("??") for func, _ in results)
    ):
        print("symbolize: llvm resolved no symbols; using dbghelp", file=sys.stderr)
        return "dbghelp", _dbghelp_or_fail(pdb, rvas)
    return kind, results


def _rva_field(rec, field, base):
    """``(rva, description)`` of the rip or caller of one seh.fault record; None when not logged."""
    rva = rec[field + "_rva"]
    if rva is not None:
        return rva, f"{field}_rva=0x{rva:x}"
    value = rec[field]
    if value is not None:
        return to_rva(value, base), f"{field}=0x{value:x}"
    return None


def seh_targets(text, base):
    """``(targets, notes)`` for the seh.fault lines of a log; targets are ``(label, rva)`` to resolve.

    rip is an address in the module that ``where`` names, so only ``where=nola`` faults are
    NolaNative: the rip_rva of an exe or other fault is not a NolaNative RVA and goes to notes.
    caller comes from the NOLA filter's return address, which lies in NolaNative, so it is
    symbolized unless its RVA is 0 (no module matched).
    """
    targets = []
    notes = []
    for rec in extract_seh_fault_addrs(text):
        seq = rec["seq"]
        where = rec["where"]
        got = _rva_field(rec, "rip", base)
        if got is not None:
            rva, desc = got
            if where == "nola":
                targets.append((f"seq={seq} {desc} where={where}", rva))
            else:
                notes.append(
                    f"seq={seq} {desc} where={where} (skipped: outside NolaNative)"
                )
        got = _rva_field(rec, "caller", base)
        if got is not None:
            rva, desc = got
            if rva:
                targets.append((f"seq={seq} {desc} (caller)", rva))
            else:
                notes.append(f"seq={seq} {desc} (skipped: no NolaNative caller)")
    return targets, notes


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Symbolize NolaNative RVAs and seh.fault addresses."
    )
    src = ap.add_mutually_exclusive_group()
    src.add_argument("--pdb", help="NolaNative PDB to resolve against")
    src.add_argument(
        "--symbols-dir", help="Archive dir holding NolaNative-<GUID>-<age>.pdb"
    )
    ap.add_argument(
        "--dll",
        help="NolaNative.dll for llvm-symbolizer; its RSDS must match the PDB "
        "(default: <stem>.dll beside --pdb when it matches). With --symbols-dir it also picks the PDB",
    )
    ap.add_argument("--guid", help="<32 hex GUID>-<age> instead of --dll")
    ap.add_argument(
        "--log",
        help="nola.log; resolves each seh.fault caller and the rip of where=nola faults "
        "(rip_rva/caller_rva as given, else absolute values rebased by seh.bases nola= or --base)",
    )
    ap.add_argument(
        "--base",
        type=lambda s: int(s, 0),
        default=None,
        help="Image load address: absolute addresses at or above it are rebased to RVAs",
    )
    ap.add_argument(
        "--backend",
        choices=("auto", "llvm", "dbghelp"),
        default="auto",
        help="Resolution backend (default auto: llvm with a matching DLL, else dbghelp on Windows)",
    )
    ap.add_argument(
        "addrs",
        nargs="*",
        help="0x1a2b, 1a2b, NolaNative.dll+0x1a2b or main.dll+0x1a2b",
    )
    args = ap.parse_args(argv)

    targets = []
    for tok in args.addrs:
        rva = parse_rva_token(tok, args.base)
        if rva is None:
            fail(f"cannot parse address {tok!r}")
        targets.append((tok, rva))
    base = args.base
    notes = []
    if args.log:
        if not os.path.isfile(args.log):
            fail(f"log not found: {args.log}")
        with open(args.log, encoding="utf-8", errors="replace") as f:
            text = f.read()
        if base is None:
            base = extract_seh_bases(text).get("nola")
        found, notes = seh_targets(text, base)
        targets.extend(found)
    if not targets:
        if not notes:
            fail("no addresses: pass addresses or --log")
        for note in notes:
            print(note)
        return 0

    pdb = resolve_pdb(args)
    dll = resolve_dll(args, pdb)
    _, results = resolve_rvas(args.backend, pdb, dll, [rva for _, rva in targets])
    for (label, rva), (func, loc) in zip(targets, results, strict=True):
        print(f"{label}  rva=0x{rva:x}  {func}  {loc}")
    for note in notes:
        print(note)
    return 0


if __name__ == "__main__":
    sys.exit(main())
