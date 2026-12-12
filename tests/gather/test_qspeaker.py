"""s2u_qspeaker.tsv generator: mission speakers appear with their quest, vendors are flagged as traders."""

import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
GEN = REPO / "tools" / "gen_qspeaker.py"
DATA = REPO / "data" / "s2u_qspeaker.tsv"

GIVER = "0A0A0A0A0A0A0A0A0A0A0A0A0A0A0A01"
VARIANT = "0E0E0E0E0E0E0E0E0E0E0E0E0E0E0E05"
TRADER = "0B0B0B0B0B0B0B0B0B0B0B0B0B0B0B02"
UNPLACED = "0C0C0C0C0C0C0C0C0C0C0C0C0C0C0C03"
HUBONLY = "0D0D0D0D0D0D0D0D0D0D0D0D0D0D0D04"
FOREIGN = "0F0F0F0F0F0F0F0F0F0F0F0F0F0F0F06"
MIXED = "10101010101010101010101010101007"
SIBLING = "11111111111111111111111111111108"


def node(sid, quest, members, forced="false", comment="false"):
    body = "".join(f"      [{i}] = {g}\n" for i, g in enumerate(members))
    return (
        f"{sid} : struct.begin\n"
        f"   SID = {sid}\n"
        f"   QuestSID = {quest}\n"
        "   NodeType = EQuestNodeType::SetDialog\n"
        f"   StartForcedDialog = {forced}\n"
        f"   IsComment = {comment}\n"
        f"   DialogChainPrototypeSID = {sid}_Chain\n"
        "   DialogMembers : struct.begin\n"
        f"{body}"
        "   struct.end\n"
        "struct.end\n"
    )


def journal(sid, quest, journal_quest):
    return (
        f"{sid} : struct.begin\n"
        f"   SID = {sid}\n"
        f"   QuestSID = {quest}\n"
        "   NodeType = EQuestNodeType::SetJournal\n"
        f"   JournalQuestSID = {journal_quest}\n"
        "   JournalAction = EJournalAction::Add\n"
        "struct.end\n"
    )


QUESTS = "".join(
    [
        node("E05_MQ01_SetDialog_Giver", "E05_MQ01", [GIVER]),
        node("E05_MQ01_SetDialog_Giver2", "E05_MQ01_P", [GIVER]),
        node("E05_SQ03_SetDialog_Trader", "E05_SQ03", [TRADER]),
        node("E05_MQ01_SetDialog_Unplaced", "E05_MQ01", [UNPLACED]),
        node("E05_MQ01_SetDialog_Forced", "E05_MQ01", [HUBONLY], forced="true"),
        node("E05_MQ01_SetDialog_Bark", "E05_MQ01", [HUBONLY], comment="true"),
        node("E05_MQ01_SetDialog_Camp_0_HelloTopic", "E05_MQ01", [HUBONLY]),
        node("Zalesie_Hub_SetDialog_Plain", "Zalesie_Hub", [HUBONLY]),
        node("AI2QuestBP_SetDialog_Test", "AI2QuestBP", [HUBONLY]),
        node("E05_MQ01_SetDialog_Player", "E05_MQ01", ["A" * 32]),
        # a variant prototype journals under its base quest, and also touches a bigger quest
        journal("E05_MQ01_P_SetJournal_A", "E05_MQ01_P", "E05_MQ01"),
        journal("E05_MQ01_P_SetJournal_B", "E05_MQ01_P", "E05_MQ09"),
        journal("E05_MQ01_SetJournal", "E05_MQ01", "E05_MQ01"),
        # a quest whose prototype writes only other journals, but whose base quest has a journal elsewhere
        node("E06_MQ02_P_SetDialog", "E06_MQ02_P", [VARIANT]),
        journal("E06_MQ02_P_SetJournal", "E06_MQ02_P", "E06_MQ05"),
        journal("E06_MQ02_SetJournal", "E06_MQ02", "E06_MQ02"),
        # no journal anywhere: the base quest SID with the suffix stripped
        node("E07_SQ04_C03_SetDialog", "E07_SQ04_C03", [VARIANT]),
        # nothing own, nothing for the base: whatever the prototype journals
        node("E08_SQ05_SetDialog", "E08_SQ05", [VARIANT]),
        journal("E08_SQ05_SetJournal", "E08_SQ05", "E08_SQ06"),
        # a side quest whose prototype only writes a main quest's journal must not hold its speaker for that main quest
        node("E09_SQ07_SetDialog", "E09_SQ07", [FOREIGN]),
        journal("E09_SQ07_SetJournal", "E09_SQ07", "E09_MQ03"),
        # ...but a journal of its own that it also writes still counts
        node("E10_SQ01_OWL_SetDialog", "E10_SQ01_OWL", [MIXED]),
        journal("E10_SQ01_OWL_SetJournal_A", "E10_SQ01_OWL", "E10_MQ01"),
        journal("E10_SQ01_OWL_SetJournal_B", "E10_SQ01_OWL", "E10_SQ01_mat"),
        # a main quest prototype may take another main quest journal
        node("E11_MQ04_Q_SetDialog", "E11_MQ04_Q", [SIBLING]),
        journal("E11_MQ04_Q_SetJournal", "E11_MQ04_Q", "E11_MQ05"),
    ]
)


def spawn(guid, proto, x, y, level="WorldMap_WP_Test"):
    return (
        f"{guid} : struct.begin\n"
        "   SpawnType = ESpawnType::Obj\n"
        f"   SpawnedPrototypeSID = {proto}\n"
        f"   LevelName = {level}\n"
        f"   PositionX = {x}\n"
        f"   PositionY = {y}\n"
        "   PositionZ = 0.0\n"
        "struct.end\n"
    )


SPAWNS = spawn(GIVER, "PlainStalker", 1000.4, 2000.6) + spawn(
    TRADER, "TraderStalker", 3000, 4000
)

OBJS = (
    "PlainStalker : struct.begin\n"
    "   SID = PlainStalker\n"
    "   AgentType = EAgentType::Human\n"
    "struct.end\n"
    "TraderStalker : struct.begin\n"
    "   SID = TraderStalker\n"
    "   AgentType = EAgentType::Human\n"
    "   NPCType = ENPCType::Trader\n"
    "struct.end\n"
)

fails = []


def check(ok, what):
    print(("PASS " if ok else "FAIL ") + what)
    if not ok:
        fails.append(what)


def run(gd, out, *extra):
    return subprocess.run(
        [sys.executable, "-I", str(GEN), "--gamedata", str(gd), "--out", str(out)]
        + list(extra),
        capture_output=True,
        text=True,
        check=False,
    )


def rows_of(path):
    lines = path.read_text(encoding="utf-8").splitlines()
    return [tuple(ln.split("\t")) for ln in lines[1:] if ln]


def main():
    with tempfile.TemporaryDirectory(prefix="s2qspeaker_") as td:
        gd = Path(td) / "GameData"
        (gd / "QuestNodePrototypes").mkdir(parents=True)
        (gd / "QuestNodePrototypes" / "q.cfg").write_text(QUESTS, encoding="utf-8")
        (gd / "SpawnActorPrototypes.cfg").write_text(SPAWNS, encoding="utf-8")
        (gd / "ObjPrototypes.cfg").write_text(OBJS, encoding="utf-8")
        out = Path(td) / "qspeaker.tsv"
        r = run(gd, out)
        check(r.returncode == 0, f"gen_qspeaker.py succeeds (rc={r.returncode})")
        if r.returncode != 0:
            print(r.stdout + r.stderr)
            return 1
        rows = rows_of(out)
        by = {(g, q): (t, x, y, o) for g, q, t, x, y, o, _j in rows}
        jr = {(g, q): j for g, q, _t, _x, _y, _o, j in rows}
        check(
            (GIVER, "E05_MQ01") in by and (GIVER, "E05_MQ01_P") in by,
            "a quest speaker appears once per quest that hosts a dialogue with it",
        )
        check(
            by.get((GIVER, "E05_MQ01")) == ("0", "1000", "2001", "PlainStalker"),
            "the speaker row carries a non-trader flag, spawn point and prototype",
        )
        check(
            jr.get((GIVER, "E05_MQ01")) == "E05_MQ01"
            and jr.get((GIVER, "E05_MQ01_P")) == "E05_MQ01",
            "a _P speaker maps to the journal quest its prototype writes, not to a bigger quest it also touches",
        )
        check(
            jr.get((VARIANT, "E06_MQ02_P")) == "E06_MQ02",
            "a variant that only journals other quests maps to its base quest when that has a journal",
        )
        check(
            jr.get((VARIANT, "E07_SQ04_C03")) == "E07_SQ04",
            "a quest with no journal node falls back to its base SID with the _Cn suffix stripped",
        )
        check(
            jr.get((VARIANT, "E08_SQ05")) == "E08_SQ06",
            "a quest with no own or base journal takes the journals its prototype writes",
        )
        check(
            jr.get((FOREIGN, "E09_SQ07")) == "E09_SQ07",
            "a side quest that only writes a main quest journal is not mapped to that journal",
        )
        check(
            jr.get((MIXED, "E10_SQ01_OWL")) == "E10_SQ01_mat",
            "a main quest journal is dropped from the fallback while the prototype's own journal stays",
        )
        check(
            jr.get((SIBLING, "E11_MQ04_Q")) == "E11_MQ05",
            "a main quest prototype may take another main quest journal",
        )
        check(
            by.get((TRADER, "E05_SQ03"), ("",))[0] == "1",
            "a vendor speaker is flagged as a trader",
        )
        check(
            by.get((UNPLACED, "E05_MQ01")) == ("0", "0", "0", ""),
            "a speaker that is not a placed NPC has no spawn point",
        )
        check(
            all(g != HUBONLY for g, _q in by),
            "forced dialogs, comments, hub topics, non-mission quests and test quests add no speaker",
        )
        check(
            all(g != "A" * 32 for g, _q in by),
            "the player is never a speaker",
        )
        check(
            rows == sorted(rows),
            "rows are sorted so the output is deterministic",
        )
        out2 = Path(td) / "qspeaker2.tsv"
        run(gd, out2)
        check(
            out.read_bytes() == out2.read_bytes(),
            "a second run produces byte-identical output",
        )
        c = run(gd, out, "--check")
        check(c.returncode == 0, "--check passes on fresh output")
        out.write_text(out.read_text(encoding="utf-8") + "x\n", encoding="utf-8")
        c = run(gd, out, "--check")
        check(c.returncode != 0, "--check fails when the table is stale")
        check(
            "journal fallback: 3 quests take other journals" in r.stdout
            and "other: E10_SQ01_OWL -> E10_SQ01_mat" in r.stdout
            and "open: E09_SQ07 (prototype writes E09_MQ03)" in r.stdout,
            "the generator lists the quests that rely on the fallback and those it left open",
        )

    check(DATA.is_file(), "data/s2u_qspeaker.tsv exists")
    if DATA.is_file():
        lines = DATA.read_text(encoding="utf-8").splitlines()
        check(
            lines[0] == "guid\tquest\ttrader\tx\ty\tobj\tjournal" and len(lines) > 100,
            "data/s2u_qspeaker.tsv has the expected header and rows",
        )
        real = [tuple(ln.split("\t")) for ln in lines[1:]]
        check(
            any(r[2] == "1" for r in real) and any(r[2] == "0" for r in real),
            "data/s2u_qspeaker.tsv holds both traders and plain speakers",
        )
        check(
            all(len(r) == 7 and len(r[0]) == 32 and r[6] for r in real),
            "every data row has 7 columns, a 32-hex guid and a journal quest",
        )
        known = {r[1]: r[6] for r in real}
        check(
            known.get("E05_SQ03_P") == "E05_SQ03"
            and known.get("E05_SQ03") == "E05_SQ03",
            "a real _P speaker quest maps to its journal quest",
        )
        check(
            sum(1 for r in real if r[1] != r[6]) > 100,
            "many speaker quests differ from the journal quest the host log names them by",
        )
        check(
            not [
                r
                for r in real
                if re.search(r"(^|_)MQ\d", r[6]) and not re.search(r"(^|_)MQ\d", r[1])
            ],
            "no side quest speaker is held for a main quest journal",
        )
        check(
            ("0027C2C14F2D5F7D31FF7F9AC15B82CA", "E05_SQ03", "1")
            in {(r[0], r[1], r[2]) for r in real},
            "a known mission vendor speaker is flagged as a trader",
        )

    print(f"qspeaker checks: {len(fails)} failures")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
