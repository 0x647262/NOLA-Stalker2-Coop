"""Offline checks for ``tools/pe_util.py`` and the pure-PE helpers of ``tools/s2_re.py``.

Runs with the standard library only under ``python -I`` and never reads the retail
executable: the PE32+ fixture, the decompile dump and the names TSV are synthetic.
"""

from __future__ import annotations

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


def main():
    test_pe_util()
    test_norm_rva()
    test_export_names()
    test_index_decomp()
    test_export_symbols()
    print(f"test_pe_re: {fails} fail")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
