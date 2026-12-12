import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
TSV = os.path.join(REPO, "data", "nola_texts.tsv")
OUT = os.path.join(REPO, "src", "s2m_text_tab.inc")
LANGS = [
    "en",
    "uk",
    "ar",
    "cs",
    "fr",
    "de",
    "it",
    "ja",
    "ko",
    "pl",
    "pt",
    "ru",
    "sr",
    "zh_Hans",
    "zh_Hant",
    "es",
    "tr",
]
PH = re.compile(r"\{[a-z]+\}")
BAD_PCT = re.compile(r"%[-+ #0]*\d*(?:\.\d+)?(?:ll|l|hh|h|z)?[a-zA-Z]")


def load():
    rows = []
    with open(TSV, encoding="utf-8", newline="") as f:
        data = f.read()
    if data.startswith("\ufeff") or "\r" in data:
        raise SystemExit("nola_texts.tsv: no BOM and LF line endings only")
    lines = data.split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    if lines[0].split("\t") != ["id"] + LANGS:
        raise SystemExit(
            "nola_texts.tsv: header must be id" + "".join("\t" + l for l in LANGS)
        )
    seen = set()
    for n, line in enumerate(lines[1:], 2):
        c = line.split("\t")
        if len(c) != 1 + len(LANGS):
            raise SystemExit(
                f"nola_texts.tsv:{n}: {len(c)} columns, need {1 + len(LANGS)}"
            )
        if not re.fullmatch(r"[a-z][a-z0-9_]*", c[0]):
            raise SystemExit(f"nola_texts.tsv:{n}: bad id {c[0]!r}")
        if c[0] in seen:
            raise SystemExit(f"nola_texts.tsv:{n}: duplicate id {c[0]}")
        seen.add(c[0])
        for l, t in zip(LANGS, c[1:], strict=False):
            if not t.strip():
                raise SystemExit(f"nola_texts.tsv:{n}: empty {l} text for {c[0]}")
            m = BAD_PCT.search(t)
            if m:
                raise SystemExit(
                    f"nola_texts.tsv:{n}: printf specifier {m.group(0)!r} banned in {l} for {c[0]}"
                )
        base = sorted(PH.findall(c[1]))
        for l, t in zip(LANGS[1:], c[2:], strict=False):
            if sorted(PH.findall(t)) != base:
                raise SystemExit(
                    f"nola_texts.tsv:{n}: {l} placeholders differ from en for {c[0]}: {sorted(PH.findall(t))} vs {base}"
                )
        rows.append(c)
    return rows


def lit(s):
    # Non-ASCII bytes become three-digit octal escapes. A digit right after one is escaped as well: MSVC warns
    # (C4125) on a digit ending an octal escape, and splitting the literal instead reads as a missing comma.
    o = ['"']
    prev_oct = False
    for b in s.encode("utf-8"):
        if b == 0x22:
            o.append('\\"')
            prev_oct = False
        elif b == 0x5C:
            o.append("\\\\")
            prev_oct = False
        elif 0x20 <= b < 0x7F and not (prev_oct and 0x30 <= b <= 0x39):
            o.append(chr(b))
            prev_oct = False
        else:
            o.append(f"\\{b:03o}")
            prev_oct = True
    o.append('"')
    return "".join(o)


def render(rows):
    return "".join(
        "X({}, {})\n".format(c[0], ", ".join(lit(t) for t in c[1:])) for c in rows
    )


def main():
    text = render(load())
    if "--check" in sys.argv:
        cur = ""
        if os.path.exists(OUT):
            with open(OUT, encoding="ascii", newline="") as f:
                cur = f.read()
        if cur != text:
            print(
                "FAIL s2m_text_tab.inc is not generated from nola_texts.tsv: run tools/gen_texts.py"
            )
            return 1
        print(
            "ok s2m_text_tab.inc matches nola_texts.tsv ({} ids, {} langs)".format(
                text.count("\n"), len(LANGS)
            )
        )
        return 0
    with open(OUT, "w", encoding="ascii", newline="") as f:
        f.write(text)
    print("wrote {} ({} ids, {} langs)".format(OUT, text.count("\n"), len(LANGS)))
    return 0


sys.exit(main())
