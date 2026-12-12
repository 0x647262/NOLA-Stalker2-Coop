"""Offline checks for ``tools/pe_util.py`` and the pure-PE helpers of ``tools/s2_re.py``.

Runs with the standard library only under ``python -I`` and never reads the retail
executable: the PE32+ fixture, the decompile dump and the names TSV are synthetic.
Only the store-scan check needs capstone; it is skipped without it.
"""

from __future__ import annotations

import importlib.util
import os
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))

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


def test_disp_prefilter():
    buf = bytes(
        [0x48, 0x89, 0x48, 0x28, 0xB8, 0x28, 0, 0, 0, 0x48, 0x89, 0x44, 0x24, 0x28]
        + [0xCC, 0x28]
    )
    check(s2_re._disp8_prefilter(buf, 3), "disp8 prefilter accepts a mod=01 ModRM")
    check(not s2_re._disp8_prefilter(buf, 5), "disp8 prefilter rejects an imm32 byte")
    check(s2_re._disp8_prefilter(buf, 13), "disp8 prefilter accepts a SIB disp8")
    check(not s2_re._disp8_prefilter(buf, 15), "disp8 prefilter rejects after padding")


def test_writes():
    if importlib.util.find_spec("capstone") is None:
        print("SKIP writes disassembly: capstone is not installed")
        return
    code = [
        b"\x48\x89\x48\x28",  # mov [rax+0x28], rcx: store
        b"\x48\x8b\x48\x28",  # mov rcx, [rax+0x28]: load
        b"\x48\x83\x78\x28\x00",  # cmp qword [rax+0x28], 0
        b"\x48\x89\x44\x24\x28",  # mov [rsp+0x28], rax: store through a SIB
        b"\x89\x88\x00\x01\x00\x00",  # mov [rax+0x100], ecx: store, disp32
        b"\x48\x8d\x88\x00\x01\x00\x00",  # lea rcx, [rax+0x100]
        b"\x0f\xb1\x48\x28",  # cmpxchg [rax+0x28], ecx: store
    ]
    stores = {0: 0x28, 3: 0x28, 4: 0x100, 6: 0x28}
    buf = bytearray()
    expect = {}
    for idx, blob in enumerate(code):
        if idx in stores:
            expect[0x1000 + len(buf)] = stores[idx]
        buf += blob + b"\xcc"
    text = bytes(buf)
    disps = (0x28, 0x100)
    got = s2_re._scan_writes(text, 0x1000, 0x140000000, disps, [(0, len(text))], 2)
    check(
        {rva: disp for rva, _m, _o, disp in got} == expect and len(got) == len(expect),
        "writes keeps stores and drops loads, cmp and lea",
    )
    split = s2_re._scan_writes(
        text, 0x1000, 0x140000000, disps, [(0, 8), (8, len(text))], 2
    )
    check(
        split == got, "writes finds the same sites when a slice starts mid-instruction"
    )


def main():
    test_pe_util()
    test_norm_rva()
    test_export_names()
    test_index_decomp()
    test_export_symbols()
    test_via_target()
    test_apply_port_updates()
    test_disp_prefilter()
    test_writes()
    print(f"test_pe_re: {fails} fail")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
