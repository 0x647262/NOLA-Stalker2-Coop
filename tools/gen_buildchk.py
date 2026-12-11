import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

from pe_util import Pe, default_exe_path, tokens_match

ROOT = os.path.dirname(HERE)
EXE_DEFAULT = default_exe_path()
MANIFEST = os.path.join(ROOT, "data", "hooks.tsv")
SRC = os.path.join(ROOT, "src")
OUT_TSV = os.path.join(ROOT, "data", "buildchk.tsv")
OUT_INC = os.path.join(ROOT, "src", "s2x_buildchk_tab.inc")
SELF_INC = "s2x_buildchk_tab.inc"
WIN = 32
MIN_FIXED = 8
MIN_RVA = 0x100000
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
CONTEXTS = [
    ("plus", re.compile(r"[\w\)\]]\s*\+\s*$")),
    ("call", re.compile(r"\b(eq|eq_seh|fn<\w+>)\(\s*$")),
    ("const", re.compile(r"\bk\w+\s*=\s*$")),
    ("hook", re.compile(r"\bHook\s+g_\w+\{\"[^\"]*\",\s*$")),
    ("aob", re.compile(r"[0-9A-Fa-f?]{2}\",\s*$")),
]
LIT = re.compile(r"\b0x([0-9a-fA-F]+)\b")


def read_manifest(path):
    meta = {}
    rows = []
    with open(path, encoding="utf-8", newline="") as f:
        lines = f.read().split("\n")
    for ln, line in enumerate(lines, 1):
        line = line.rstrip("\r")
        if not line:
            continue
        if line.startswith("#"):
            parts = line[1:].split("\t")
            if parts[0] == "exe":
                for kv in parts[1:]:
                    if "=" in kv:
                        k, v = kv.split("=", 1)
                        meta[k] = v
            continue
        cols = line.split("\t")
        if cols[0] == "name":
            continue
        cols += [""] * (len(MAN_COLS) - len(cols))
        r = dict(zip(MAN_COLS, cols, strict=False))
        r["line"] = ln
        rows.append(r)
    return meta, rows


def scan_literals(src_dir):
    out = []
    for fn in sorted(os.listdir(src_dir)):
        if not fn.endswith((".cpp", ".h", ".inc")) or fn == SELF_INC:
            continue
        with open(os.path.join(src_dir, fn), encoding="utf-8", errors="replace") as f:
            text = f.read()
        for m in LIT.finditer(text):
            v = int(m.group(1), 16)
            if v < MIN_RVA:
                continue
            before = text[max(0, m.start() - 160) : m.start()]
            ctx = next((n for n, rx in CONTEXTS if rx.search(before)), None)
            ln = text.count("\n", 0, m.start()) + 1
            ls = text.rfind("\n", 0, m.start()) + 1
            le = text.find("\n", m.end())
            line = text[ls:] if le < 0 else text[ls:le]
            out.append(
                {
                    "rva": v,
                    "file": fn,
                    "line": ln,
                    "ctx": ctx,
                    "text": line.strip()[:120],
                }
            )
    return out


def pat_text(tokens):
    return " ".join(tokens)


def generate(exe_data, manifest_path=MANIFEST, src_dir=SRC, build=None):
    pe = Pe(exe_data)
    meta, mrows = read_manifest(manifest_path)
    build = build or meta.get("build", "")
    ts = pe.timestamp
    if meta.get("ts") and int(meta["ts"], 16) != ts:
        raise SystemExit("manifest ts={}, exe ts={:08x}".format(meta["ts"], ts))
    ver = pe.version()
    tvs = pe.text_vsize()
    if ver is None or tvs is None:
        raise SystemExit("exe has no version resource or no .text section")
    loader = pe.loader_written()
    rows = []
    errors = []
    reloc_wild = 0
    spans = []
    for r in mrows:
        rva = int(r["rva"], 16)
        at = int(r["at"], 16) if r["at"] else rva
        toks = r["aob"].split()
        buf = pe.read(at, len(toks))
        if not tokens_match(toks, buf):
            errors.append(
                "manifest row {}: aob does not match at {:x}".format(r["name"], at)
            )
            continue
        for k in pe.reloc_bytes(at, len(toks)):
            if toks[k] != "??":
                toks[k] = "??"
                reloc_wild += 1
        rows.append(
            {
                "name": r["name"],
                "rva": rva,
                "at": at,
                "src": "manifest:" + r["feature"],
                "pat": toks,
            }
        )
        spans.append((at, at + len(toks)))
        spans.append((rva, rva + 1))
    if errors:
        raise SystemExit("; ".join(errors))
    man_n = len(rows)
    lits = scan_literals(src_dir)
    skipped = []
    src_spans = []
    seen = {}
    for L in lits:
        where = f"{L['file']}:{L['line']}"
        rva = L["rva"]
        if L["ctx"] is None:
            skipped.append((rva, where, "no address context", L["text"]))
            continue
        if rva in seen:
            continue
        seen[rva] = where
        if any(a <= rva < b for a, b in spans):
            skipped.append((rva, where, "covered by the hook manifest", L["text"]))
            continue
        if any(a <= rva < b for a, b in src_spans):
            skipped.append((rva, where, "inside an earlier source row", L["text"]))
            continue
        s = pe.section(rva)
        if s is None or rva >= pe.size_of_image:
            skipped.append((rva, where, "outside the image", L["text"]))
            continue
        sname, va, vsize, _raw, rsize = s
        if sname not in (".text", ".rdata", "_RDATA"):
            reason = (
                f"in {sname} (mutable)"
                if sname in (".data", ".tls", ".msvcjmc")
                else f"in {sname} (not code or constant data)"
            )
            skipped.append((rva, where, reason, L["text"]))
            continue
        n = min(WIN, va + min(vsize, rsize) - rva)
        if n < MIN_FIXED:
            skipped.append((rva, where, f"too close to the end of {sname}", L["text"]))
            continue
        if any(a < rva + n and rva < b for a, b in loader):
            skipped.append(
                (
                    rva,
                    where,
                    "overlaps a loader-written table (imports, IAT, load config, TLS)",
                    L["text"],
                )
            )
            continue
        buf = pe.read(rva, n)
        toks = [f"{b:02X}" for b in buf]
        for k in pe.reloc_bytes(rva, n):
            toks[k] = "??"
        fixed = sum(1 for t in toks if t != "??")
        if fixed < MIN_FIXED:
            skipped.append(
                (
                    rva,
                    where,
                    f"fully relocated ({fixed} fixed bytes) in {sname}",
                    L["text"],
                )
            )
            continue
        stem = L["file"].rsplit(".", 1)[0]
        rows.append(
            {"name": stem, "rva": rva, "at": rva, "src": L["file"], "pat": toks}
        )
        src_spans.append((rva, rva + n))
    extra_n = len(rows) - man_n
    badnames = [r["name"] for r in rows if not re.fullmatch(r"[\w.\-]+", r["name"])]
    if badnames:
        raise SystemExit("row names must be [A-Za-z0-9_.-]: " + ", ".join(badnames))
    head = f"#exe\tts={ts:08x}\ttextvs={tvs:x}\tver={ver}\tbuild={build}"
    tsv = [head, "name\trva\tat\tsrc\tpattern"]
    for r in rows:
        tsv.append(
            "{}\t{:x}\t{:x}\t{}\t{}".format(
                r["name"], r["rva"], r["at"], r["src"], pat_text(r["pat"])
            )
        )
    tsv_text = "\n".join(tsv) + "\n"
    inc = [
        f"static const uint32_t kBcTs = 0x{ts:08x};",
        f"static const uint32_t kBcTextVs = 0x{tvs:x};",
        f'static const char kBcVer[] = "{ver}";',
        f'static const char kBcBuild[] = "{build}";',
        "static const bchk::Sig kBcSigs[] = {",
    ]
    for r in rows:
        inc.append(
            '    {{R"({})", 0x{:x}, "{}", {}}},'.format(
                r["name"],
                r["at"],
                pat_text(r["pat"]),
                "true" if r["src"].startswith("manifest:") else "false",
            )
        )
    inc.append("};")
    inc_text = "\n".join(inc) + "\n"
    return {
        "tsv": tsv_text,
        "inc": inc_text,
        "manifest": man_n,
        "extra": extra_n,
        "skipped": skipped,
        "reloc_wild": reloc_wild,
        "ts": ts,
        "ver": ver,
        "textvs": tvs,
        "build": build,
        "rows": rows,
    }


def main():
    ap = argparse.ArgumentParser(
        description="build the startup game-build check table (data/buildchk.tsv + src/s2x_buildchk_tab.inc)"
    )
    ap.add_argument("--exe", default=EXE_DEFAULT)
    ap.add_argument("--manifest", default=MANIFEST)
    ap.add_argument("--src", default=SRC)
    ap.add_argument("--build", default=None)
    ap.add_argument("--out-tsv", default=OUT_TSV)
    ap.add_argument("--out-inc", default=OUT_INC)
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument(
        "--check",
        action="store_true",
        help="verify the committed outputs instead of writing them",
    )
    a = ap.parse_args()
    with open(a.exe, "rb") as f:
        data = f.read()
    g = generate(data, a.manifest, a.src, a.build)
    if a.check:
        drift = []
        for path, want, enc in (
            (a.out_tsv, g["tsv"], "utf-8"),
            (a.out_inc, g["inc"], "ascii"),
        ):
            try:
                with open(path, encoding=enc, newline="") as f:
                    have = f.read()
            except OSError as exc:
                drift.append(f"{path}: {exc}")
                continue
            if have != want:
                drift.append(path + " is stale")
        if drift:
            raise SystemExit(
                "; ".join(drift) + " (regenerate with tools/gen_buildchk.py)"
            )
        print("buildchk --check: generated table and include are current")
        return
    with open(a.out_tsv, "w", encoding="utf-8", newline="\n") as f:
        f.write(g["tsv"])
    with open(a.out_inc, "w", encoding="ascii", newline="\n") as f:
        f.write(g["inc"])
    if not a.quiet:
        for rva, where, why, text in g["skipped"]:
            print(f"skip 0x{rva:x} {where}: {why} | {text}")
    print(
        f"buildchk table: exe ts={g['ts']:08x} .text={g['textvs']:x} "
        f"ver={g['ver']} build={g['build']}; {g['manifest']} manifest rows, "
        f"{g['extra']} source rows, {len(g['skipped'])} literals skipped, "
        f"{g['reloc_wild']} reloc bytes wildcarded in manifest patterns"
    )


if __name__ == "__main__":
    main()
