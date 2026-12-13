import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
SRC = os.path.join(REPO, "src")
fails = 0


def check(ok, what):
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        fails += 1


r = subprocess.run(
    [sys.executable, "-I", os.path.join(REPO, "tools", "gen_texts.py"), "--check"],
    capture_output=True,
    text=True,
    check=False,
)
check(
    r.returncode == 0,
    (r.stdout + r.stderr).strip().splitlines()[-1]
    if (r.stdout + r.stderr).strip()
    else "gen_texts --check",
)

LIT = re.compile(r'"(?:[^"\\n]|\.)*"')
SINKS = [
    (
        re.compile(r"\bscreen\(\s*(?:[^,()]|\(\))+,\s*(?:\w+\()?\""),
        'screen(id, "literal")',
    ),
    (re.compile(r"\bscreen\([^;]*\?\s*\""), 'screen(id, cond ? "literal")'),
    (re.compile(r"\bui_msg\(\s*[^,()]+,\s*\""), 'ui_msg(id, "literal")'),
    (re.compile(r"\bui_msg\([^;]*\?\s*\""), 'ui_msg(id, cond ? "literal")'),
    (re.compile(r"\bui_top\(\s*[^,()]+,\s*\""), 'ui_top(id, "literal")'),
    (re.compile(r"\bui_top\([^;]*\?\s*\""), 'ui_top(id, cond ? "literal")'),
    (re.compile(r"\btext_set\(\s*[^,()]+,\s*\""), 'text_set(tb, "literal")'),
    (re.compile(r"\btext_set\([^;]*\?\s*\""), 'text_set(tb, cond ? "literal")'),
    (re.compile(r"\bpopup\(\s*\"|\bpopup\([^,()]+,\s*\""), 'popup("literal")'),
    (re.compile(r"\bpopup\([^;]*\?\s*\""), 'popup(cond ? "literal")'),
]
FILE_SINKS = {
    "s2m_menu.cpp": [
        (re.compile(r"\bsay\(\s*\""), 'say("literal")'),
        (re.compile(r"\bsay\([^;]*\?\s*\""), 'say(cond ? "literal")'),
    ],
    "s2m_loadscreen.cpp": [
        (re.compile(r"\bshow\(\s*\""), 'show("literal")'),
        (re.compile(r"\bshow\([^;]*\?\s*\""), 'show(cond ? "literal")'),
    ],
}
SKIP = {"s2m_text_tab.inc", "s2m_text.h", "s2m_text.cpp"}
sinkfiles = [
    "s2m_session.cpp",
    "s2m_save.cpp",
    "s2m_quest_host.cpp",
    "s2m_quest_client.cpp",
    "s2m_menu.cpp",
    "s2m_session_x0.cpp",
    "s2m_save_x0.cpp",
    "s2r_x0.cpp",
    "s2m_steam_logic.h",
    "s2m_menu_logic.h",
    "s2x_ui.cpp",
    "s2m_vault.cpp",
    "s2m_damage.cpp",
    "s2m_loadscreen.cpp",
    "s2m_qobj.cpp",
    "s2r_steam_x0.cpp",
    "s2r_eos_x0.cpp",
]
for fn in sinkfiles:
    p = os.path.join(SRC, fn)
    with open(p, encoding="utf-8", errors="replace") as f:
        txt = f.read()
    hits = []
    sinks = SINKS + FILE_SINKS.get(fn, [])
    for n, line in enumerate(txt.splitlines(), 1):
        for rx, name in sinks:
            if rx.search(line):
                hits.append(f"{fn}:{n} {name}")
    check(
        not hits,
        "no hard-coded player text in " + fn + (": " + ", ".join(hits) if hits else ""),
    )

legacy = []
for fn in os.listdir(SRC):
    if not fn.endswith((".cpp", ".h", ".inc")) or fn in SKIP:
        continue
    with open(os.path.join(SRC, fn), encoding="utf-8", errors="replace") as f:
        txt = f.read()
    for pat in (
        "nola::Texts",
        "nola::texts(",
        "nola_steam::Texts",
        "nola_steam::texts(",
        "lang_pt(",
        "virtual bool pt()",
    ):
        if pat in txt:
            legacy.append(fn + " " + pat)
check(
    not legacy,
    "no duplicate text table or language probe left"
    + (": " + ", ".join(legacy) if legacy else ""),
)

# Every row in the text table must be reachable from code as `T::<id>`; a row nothing reads is dead translation
# work (the eos_* rows sat unused behind Steam-worded toasts). KEPT_UNREFERENCED lists rows that are deliberately
# not read from src/; each entry must still exist and still be unreferenced, so the list cannot go stale.
KEPT_UNREFERENCED = {
    "menu_title",  # brand string; only tests/menu pins it
}


def unreferenced_ids(ids, sources):
    return [i for i in ids if not re.search(r"\bT::" + re.escape(i) + r"\b", sources)]


def table_ids(path):
    with open(path, encoding="utf-8") as f:
        return [ln.split("\t", 1)[0] for ln in f.read().splitlines()[1:] if ln.strip()]


fixture = unreferenced_ids(
    ["used_a", "orphan_b", "orphan_bb"], "x(nola_text::T::used_a); T::orphan_bb"
)
check(
    fixture == ["orphan_b"],
    "unreferenced-id scan flags an id nothing reads (and matches whole ids only)",
)

parts = []
for fn in sorted(os.listdir(SRC)):
    if fn.endswith((".cpp", ".h", ".inc")) and fn != "s2m_text_tab.inc":
        with open(os.path.join(SRC, fn), encoding="utf-8", errors="replace") as f:
            parts.append(f.read())
ids = table_ids(os.path.join(REPO, "data", "nola_texts.tsv"))
orphans = unreferenced_ids(ids, "\n".join(parts))
new_orphans = sorted(set(orphans) - KEPT_UNREFERENCED)
stale_kept = sorted(KEPT_UNREFERENCED - set(orphans))
check(
    not new_orphans and not stale_kept,
    "every text row is read from src/ as T::<id>"
    + (": unreferenced " + ", ".join(new_orphans) if new_orphans else "")
    + (": stale KEPT_UNREFERENCED " + ", ".join(stale_kept) if stale_kept else ""),
)

print(f"{fails} failed")
sys.exit(1 if fails else 0)
