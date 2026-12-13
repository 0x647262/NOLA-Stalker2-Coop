import argparse
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

from pe_util import Pe, default_exe_path, tokens_match
from s2_re import find_matches

ROOT = os.path.dirname(HERE)
EXE_DEFAULT = default_exe_path()
MANIFEST = os.path.join(ROOT, "data", "hooks.tsv")
SRC = os.path.join(ROOT, "src")
OUT_TSV = os.path.join(ROOT, "data", "buildchk.tsv")
OUT_INC = os.path.join(ROOT, "src", "s2x_buildchk_tab.inc")
SELF_INC = "s2x_buildchk_tab.inc"
WIN = 32
MIN_FIXED = 8
# First RVA a source literal can name (the first section starts at 0x1000).
MIN_RVA = 0x1000
# Below this, a source literal is only an address when it is a function start or a leaf
# function outside .pdata; small numbers inside a .pdata function body are struct offsets.
LOW_RVA = 0x100000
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
# Contexts that name an RVA outright. Below LOW_RVA only these count: an eq()/fn<>() call,
# a Hook initializer, `exe() + 0x...` style module-base sums, or a k...Rva/k...Fn constant.
LOW_CONTEXTS = [
    ("call", re.compile(r"\b(eq|eq_seh|fn<\w+>)\(\s*$")),
    ("hook", re.compile(r"\bHook\s+g_\w+\{\"[^\"]*\",\s*$")),
    ("base", re.compile(r"(?:\bexe\(\)|\bbase|\bb|\bg_\w*[Bb]ase)\s*\+\s*$")),
    ("rva", re.compile(r"\bk\w*(?:Rva|Fn)\w*\s*=\s*$")),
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
            low_ok = any(rx.search(before) for _n, rx in LOW_CONTEXTS)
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
                    "low_ok": low_ok,
                    "text": line.strip()[:120],
                }
            )
    return out


def pat_text(tokens):
    return " ".join(tokens)


def via_target(pe, at, via):
    """Resolve a hooks.tsv ``via`` cell (``rip:off:len``, ``d32:off``, ``d8:off``)."""
    try:
        kind, rest = via.split(":", 1)
        if kind == "rip":
            off, ln = (int(x, 16) for x in rest.split(":", 1))
            buf = pe.read(at + off, 4)
            return None if buf is None else at + ln + struct.unpack("<i", buf)[0]
        if kind in ("d32", "d8"):
            n = 4 if kind == "d32" else 1
            buf = pe.read(at + int(rest, 16), n)
            if buf is None:
                return None
            return struct.unpack("<i" if n == 4 else "<b", buf)[0]
    except (ValueError, struct.error):
        return None
    return None


def row_target(r, rva):
    """The address or offset a manifest row's ``via`` must resolve to, or None."""
    if r["kind"] == "read":
        return rva
    if r["kind"] == "offset" and r["val"]:
        return int(r["val"], 0)
    return None


def anchor_hits(pe, data, at, toks, cache):
    """RVAs where ``toks`` match inside the section holding ``at`` (at most two)."""
    sec = pe.section(at)
    if sec is None:
        return []
    if sec[0] not in cache:
        cache[sec[0]] = data[sec[3] : sec[3] + sec[4]]
    return find_matches(cache[sec[0]], sec[1], toks, limit=2)


def generate(exe_data, manifest_path=MANIFEST, src_dir=SRC, build=None, verify=True):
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
    via_ok = 0
    views = {}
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
        if verify:
            hits = anchor_hits(pe, exe_data, at, toks, views)
            if len(hits) != 1:
                errors.append(
                    "manifest row {}: aob at {:x} matches {} times in its section, want exactly 1".format(
                        r["name"], at, "more than 1" if len(hits) > 1 else 0
                    )
                )
                continue
        want = row_target(r, rva)
        if r["kind"] in ("read", "offset") and not r["via"]:
            errors.append(
                "manifest row {}: kind {} needs a via".format(r["name"], r["kind"])
            )
            continue
        if r["kind"] == "offset" and want is None:
            errors.append("manifest row {}: kind offset needs a val".format(r["name"]))
            continue
        if r["via"]:
            got = via_target(pe, at, r["via"])
            if got is None:
                errors.append(
                    "manifest row {}: via {} resolves to nothing".format(
                        r["name"], r["via"]
                    )
                )
                continue
            if want is not None and got != want:
                errors.append(
                    "manifest row {}: via {} resolves to {:x} but the row says {:x}".format(
                        r["name"], r["via"], got, want
                    )
                )
                continue
            via_ok += 1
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
        low_reject = rva < LOW_RVA and not L["low_ok"]
        if rva in seen:
            continue
        # Only an address-context reject depends on this literal's own spelling; it
        # must not hide a later literal of the same RVA that does name an address.
        if not low_reject:
            seen[rva] = where
        if any(a <= rva < b for a, b in spans):
            skipped.append((rva, where, "covered by the hook manifest", L["text"]))
            continue
        if any(a <= rva < b for a, b in src_spans):
            skipped.append((rva, where, "inside an earlier source row", L["text"]))
            continue
        if low_reject:
            skipped.append(
                (
                    rva,
                    where,
                    "below 0x100000 and not an exe-relative address context",
                    L["text"],
                )
            )
            continue
        if rva < LOW_RVA:
            fb = pe.func_bounds(rva)
            if fb is not None and fb[0] != rva:
                skipped.append(
                    (
                        rva,
                        where,
                        f"inside the function at {fb[0]:x}, not a function start",
                        L["text"],
                    )
                )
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
        "via_ok": via_ok,
        "extra": extra_n,
        "skipped": skipped,
        "reloc_wild": reloc_wild,
        "ts": ts,
        "ver": ver,
        "textvs": tvs,
        "build": build,
        "rows": rows,
    }


def verified_text(g):
    return (
        f"buildchk verify: {g['manifest']} manifest anchors match the exe exactly once; "
        f"{g['via_ok']} read/offset rows resolve through their via to the recorded target"
    )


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
        print(verified_text(g))
        print("buildchk --check: generated table and include are current")
        return
    with open(a.out_tsv, "w", encoding="utf-8", newline="\n") as f:
        f.write(g["tsv"])
    with open(a.out_inc, "w", encoding="ascii", newline="\n") as f:
        f.write(g["inc"])
    if not a.quiet:
        for rva, where, why, text in g["skipped"]:
            print(f"skip 0x{rva:x} {where}: {why} | {text}")
    print(verified_text(g))
    print(
        f"buildchk table: exe ts={g['ts']:08x} .text={g['textvs']:x} "
        f"ver={g['ver']} build={g['build']}; {g['manifest']} manifest rows, "
        f"{g['extra']} source rows, {len(g['skipped'])} literals skipped, "
        f"{g['reloc_wild']} reloc bytes wildcarded in manifest patterns"
    )


if __name__ == "__main__":
    main()
