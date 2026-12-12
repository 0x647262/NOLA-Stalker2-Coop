import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
DATA_QMUTE = REPO / "data" / "qmute_client.txt"
TOOLS_ALLOW = REPO / "tools" / "qmute_allow.txt"
GEN_QMUTE = REPO / "tools" / "gen_qmute.py"

BRAVO_SID = "E05_MQ01_SetDialog_E05_MQ01_Dialog_BravoCommander"
CONTROL_SID = "E05_MQ01_SetDialog_E05_MQ01_Dialog_ControlForced"
HEAL_SID = "E05_MQ01_SetDialog_Camp_medic_0_Heal"
TRADE_SID = "E05_MQ01_SetDialog_Camp_trader_0_Trade"
GIVER_SID = "E05_MQ01_SetDialog_Camp_Dialog_QuestGiver"
KOLDUN_SID = "E07_SQ01_SetDialog_Zalesie_Hub_koldun_0_Trade"

SYNTH_CFG = f"""\
root_to_e05 : struct.begin
   SID = root_to_e05
   QuestSID = rootgraph
   NodeType = EQuestNodeType::Container
   ContaineredQuestPrototypeSID = E05_MQ01
struct.end
{BRAVO_SID} : struct.begin
   SID = {BRAVO_SID}
   QuestSID = E05_MQ01
   NodeType = EQuestNodeType::SetDialog
   StartForcedDialog = true
   IsComment = false
   DialogChainPrototypeSID = E05_MQ01_Dialog_BravoCommander
   DialogMembers : struct.begin
      [0] = BravoCommander_NPC
   struct.end
struct.end
{CONTROL_SID} : struct.begin
   SID = {CONTROL_SID}
   QuestSID = E05_MQ01
   NodeType = EQuestNodeType::SetDialog
   StartForcedDialog = true
   IsComment = false
   DialogChainPrototypeSID = E05_MQ01_Dialog_ControlForced
   DialogMembers : struct.begin
      [0] = Control_NPC
   struct.end
struct.end
{HEAL_SID} : struct.begin
   SID = {HEAL_SID}
   QuestSID = E05_MQ01
   NodeType = EQuestNodeType::SetDialog
   StartForcedDialog = false
   IsComment = false
   DialogChainPrototypeSID = Camp_medic_0_HealTopic
struct.end
{TRADE_SID} : struct.begin
   SID = {TRADE_SID}
   QuestSID = E05_MQ01
   NodeType = EQuestNodeType::SetDialog
   StartForcedDialog = false
   IsComment = false
   DialogChainPrototypeSID = Camp_trader_0_TradeTopic
struct.end
{GIVER_SID} : struct.begin
   SID = {GIVER_SID}
   QuestSID = E05_MQ01
   NodeType = EQuestNodeType::SetDialog
   StartForcedDialog = false
   IsComment = false
   DialogChainPrototypeSID = Camp_Dialog_QuestGiver
struct.end
"""

fails = []


def check(ok: bool, what: str) -> None:
    print(("PASS " if ok else "FAIL ") + what)
    if not ok:
        fails.append(what)


def parse_rows(path: Path) -> list[tuple[str, str]]:
    out = []
    for ln in path.read_text(encoding="utf-8").splitlines():
        if not ln.strip():
            continue
        parts = ln.split("\t")
        if len(parts) >= 2:
            out.append((parts[0], parts[1]))
    return out


def parse_allow(path: Path) -> list[str]:
    out = []
    for ln in path.read_text(encoding="utf-8").splitlines():
        s = ln.split("#", 1)[0].strip()
        if s:
            out.append(s)
    return out


def run_gen(
    gd_dir: Path, out_path: Path, allow_path: Path | None
) -> subprocess.CompletedProcess:
    cmd = [
        sys.executable,
        "-I",
        str(GEN_QMUTE),
        "--gamedata",
        str(gd_dir),
        "--paksrc",
        "",
        "--seed",
        "",
        "--out",
        str(out_path),
    ]
    if allow_path is not None:
        cmd.extend(["--allow", str(allow_path)])
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


def main() -> int:
    check(DATA_QMUTE.is_file(), "data/qmute_client.txt exists")
    check(TOOLS_ALLOW.is_file(), "tools/qmute_allow.txt exists")
    if DATA_QMUTE.is_file():
        real_rows = set(parse_rows(DATA_QMUTE))
        check(
            ("D", BRAVO_SID) not in real_rows,
            "data/qmute_client.txt omits D row for BravoCommander",
        )
        check(
            ("T", BRAVO_SID) in real_rows,
            "data/qmute_client.txt keeps T row for BravoCommander",
        )
        check(
            ("D", KOLDUN_SID) not in real_rows,
            "data/qmute_client.txt keeps the hub trade topic of a muted quest unmuted",
        )
        if TOOLS_ALLOW.is_file():
            allow_sids = parse_allow(TOOLS_ALLOW)
            check(
                BRAVO_SID in allow_sids,
                "tools/qmute_allow.txt lists BravoCommander",
            )
            check(
                all(("D", sid) not in real_rows for sid in allow_sids),
                "every allowlisted SID has no D row in data/qmute_client.txt",
            )

    with tempfile.TemporaryDirectory(prefix="s2qmute_") as td:
        root = Path(td)
        qdir = root / "QuestNodePrototypes"
        qdir.mkdir(parents=True)
        (qdir / "E05_MQ01_P.cfg").write_text(SYNTH_CFG, encoding="utf-8")

        out_default = root / "qmute_default.txt"
        r1 = run_gen(root, out_default, None)
        check(
            r1.returncode == 0,
            f"gen_qmute.py succeeds with default allowlist (rc={r1.returncode})",
        )
        if r1.returncode == 0 and out_default.is_file():
            rows1 = set(parse_rows(out_default))
            check(
                ("D", BRAVO_SID) not in rows1,
                "gen_qmute.py default allowlist omits BravoCommander D row",
            )
            check(
                ("T", BRAVO_SID) in rows1,
                "gen_qmute.py default allowlist keeps BravoCommander T row",
            )
            check(
                ("D", CONTROL_SID) in rows1 and ("T", CONTROL_SID) in rows1,
                "gen_qmute.py still emits D and T rows for non-allowlisted forced dialogs",
            )

        if r1.returncode == 0 and out_default.is_file():
            check(
                ("D", HEAL_SID) not in rows1 and ("D", TRADE_SID) not in rows1,
                "gen_qmute.py leaves heal and trade service topics unmuted",
            )
            check(
                ("D", GIVER_SID) in rows1,
                "gen_qmute.py still mutes an ordinary quest dialog next to the service topics",
            )

        empty_allow = root / "empty_allow.txt"
        empty_allow.write_text("# empty allowlist\n", encoding="utf-8")
        out_empty = root / "qmute_empty.txt"
        r2 = run_gen(root, out_empty, empty_allow)
        check(
            r2.returncode == 0,
            f"gen_qmute.py succeeds with --allow empty file (rc={r2.returncode})",
        )
        if r2.returncode == 0 and out_empty.is_file():
            rows2 = set(parse_rows(out_empty))
            check(
                ("D", BRAVO_SID) in rows2 and ("T", BRAVO_SID) in rows2,
                "gen_qmute.py emits both D and T when allowlist is empty",
            )

    print(f"qmute checks: {len(fails)} failures")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
