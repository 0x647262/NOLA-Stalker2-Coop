"""s2u_lootsp.tsv generator: static loot spawn points that roll per peer, nothing else."""

import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
GEN = REPO / "tools" / "gen_lootsp.py"
DATA = REPO / "data" / "s2u_lootsp.tsv"


def sid(n):
    return f"{n:032X}"


def row(
    n, stype, level="WorldMap_WP", ons="true", extra="", pos=(1000.04, 2000.06, 30.0)
):
    return (
        f"{sid(n)} : struct.begin\n"
        f"   SID = {sid(n)}\n"
        f"   SpawnOnStart = {ons}\n"
        f"   PositionX = {pos[0]}\n"
        f"   PositionY = {pos[1]}\n"
        f"   PositionZ = {pos[2]}\n"
        f"   LevelName = {level}\n"
        f"   SpawnType = ESpawnType::{stype}\n"
        f"{extra}"
        "struct.end\n"
    )


def gens(*names):
    out = "   ItemGeneratorSettings : struct.begin\n"
    for i, rank in enumerate(names):
        out += (
            f"      [{i}] : struct.begin\n"
            "         PlayerRank = ERank::Newbie\n"
            "         ItemGenerators : struct.begin\n"
            "            [0] : struct.begin\n"
            f"               PrototypeSID = {rank}\n"
            "            struct.end\n"
            "         struct.end\n"
            "      struct.end\n"
        )
    return out + "   struct.end\n"


CFG = "".join(
    [
        row(1, "PackOfItems", extra="   PackOfItemsPrototypeSID = AmmoSP\n"),
        # the same group in a test map, one that never spawns on start, and one without a group
        row(
            2,
            "PackOfItems",
            level="LD_testGD",
            extra="   PackOfItemsPrototypeSID = Medkits\n",
        ),
        row(
            3,
            "PackOfItems",
            ons="false",
            extra="   PackOfItemsPrototypeSID = Medkits\n",
        ),
        row(4, "PackOfItems"),
        row(
            5,
            "DestructibleObject",
            extra=gens("DestructibleStash_Med", "DestructibleStash_Med_Master"),
        ),
        row(6, "DestructibleObject", extra="   ItemGeneratorSettings =\n"),
        row(
            7,
            "DestructibleObject",
            extra="   StashPrototypeSID = QuestStash\n   ItemGeneratorSettings =\n",
        ),
        row(
            8,
            "DestructibleObject",
            extra="   StashPrototypeSID = Empty\n   ItemGeneratorSettings =\n",
        ),
        row(
            9,
            "DestructibleObject",
            extra="   DisableLoot = true\n" + gens("DestructibleStash_Med"),
        ),
        # other spawn types never roll loot per peer
        row(10, "Item", extra="   ItemSID = Medkit\n"),
        row(11, "ItemContainer", extra=gens("StashGen")),
        # a repeated SID (a later override, as DLC game data does) replaces the earlier row
        row(
            1,
            "PackOfItems",
            pos=(5.0, 6.0, 7.0),
            extra="   PackOfItemsPrototypeSID = Other\n",
        ),
    ]
)


def partial(n, body):
    return f"{sid(n)} : struct.begin\n{body}struct.end\n"


def nested(*lines):
    return (
        "   Meta : struct.begin\n"
        + "".join(f"      {x}\n" for x in lines)
        + "   struct.end\n"
    )


# base game data for the merge cases; DLC blocks below patch some of them
BASE = "".join(
    [
        row(20, "PackOfItems", extra="   PackOfItemsPrototypeSID = Keep\n"),
        row(21, "PackOfItems", extra="   PackOfItemsPrototypeSID = Gone\n"),
        row(22, "DestructibleObject", extra=gens("GenBase")),
        row(
            23,
            "PackOfItems",
            level="LD_testGD",
            extra="   PackOfItemsPrototypeSID = Moved\n",
        ),
        row(
            24,
            "PackOfItems",
            ons="false",
            extra="   PackOfItemsPrototypeSID = Woken\n",
        ),
        row(25, "DestructibleObject", extra=gens("GenOld")),
        row(26, "PackOfItems", extra="   PackOfItemsPrototypeSID = Stay\n"),
        # a value nested in a sub-struct must not stand in for the block's own field
        row(
            27,
            "PackOfItems",
            ons="false",
            extra="   PackOfItemsPrototypeSID = Nested\n"
            + nested("SpawnOnStart = true", "PositionX = 1.0"),
        ),
        row(
            28,
            "DestructibleObject",
            extra=nested("PrototypeSID = NotAGenerator")
            + "   ItemGeneratorSettings =\n",
        ),
    ]
)
DLC = "".join(
    [
        # a partial block that only switches the spawn off removes the whole row
        partial(20, "   SpawnOnStart = false\n"),
        partial(21, "   DisableLoot = true\n"),
        # a partial block that moves a point keeps the generators it does not mention
        partial(22, "   PositionX = 11.0\n"),
        # a partial block can also make a row valid
        partial(23, "   LevelName = WorldMap_WP\n"),
        partial(24, "   SpawnOnStart = true\n"),
        # a block that lists item generators replaces the earlier list
        partial(25, gens("GenNew")),
        # an unrelated field leaves the row alone
        partial(26, "   SomethingElse = 1\n"),
    ]
)
fails = []


def check(ok, what):
    print(("PASS " if ok else "FAIL ") + what)
    if not ok:
        fails.append(what)


def run(gd, out, *extra):
    return subprocess.run(
        [
            sys.executable,
            "-I",
            str(GEN),
            "--gamedata",
            str(gd),
            "--out",
            str(out),
            *extra,
        ],
        capture_output=True,
        text=True,
        check=False,
    )


def main():
    with tempfile.TemporaryDirectory(prefix="s2lootsp_") as td:
        gd = Path(td) / "GameData"
        gd.mkdir()
        out = Path(td) / "out"
        out.mkdir()
        (gd / "SpawnActorPrototypes.cfg").write_text(CFG + BASE, encoding="utf-8")
        dlc = Path(td) / "DLCGameData" / "dlc1"
        dlc.mkdir(parents=True)
        (dlc / "SpawnActorPrototypes.cfg").write_text(DLC, encoding="utf-8")
        r = run(gd, out)
        check(
            r.returncode == 0,
            f"gen_lootsp.py succeeds (rc={r.returncode}) {r.stderr[-200:]}",
        )
        path = out / "s2u_lootsp.tsv"
        text = path.read_bytes().decode("utf-8") if path.is_file() else ""
        rows = [ln.split("\t") for ln in text.split("\n") if ln]
        by = {r_[0]: r_ for r_ in rows}
        check("\r" not in text and text.endswith("\n"), "output is LF text")
        check(rows == sorted(rows), "rows are sorted by SID")
        check(
            sid(1) in by and by[sid(1)][1:] == ["P", "5.0", "6.0", "7.0", "Other"],
            "a world pack of items is a P row with its group and position; a later override wins",
        )
        check(sid(2) not in by, "a pack in a test map is skipped")
        check(sid(3) not in by, "a pack that does not spawn on start is skipped")
        check(sid(4) not in by, "a pack without a group is skipped")
        check(
            sid(5) in by
            and by[sid(5)][1] == "D"
            and by[sid(5)][5] == "DestructibleStash_Med,DestructibleStash_Med_Master",
            "a destructible with item generators is a D row listing them",
        )
        check(sid(6) not in by, "a destructible that drops nothing is skipped")
        check(
            sid(7) in by and by[sid(7)][5] == "QuestStash",
            "a destructible with a stash is a D row",
        )
        check(sid(8) not in by, "an Empty stash is no drop")
        check(sid(9) not in by, "DisableLoot spawn points are skipped")
        check(
            sid(10) not in by and sid(11) not in by,
            "static items and containers are skipped",
        )
        check(sid(20) not in by, "a later SpawnOnStart=false removes the row")
        check(sid(21) not in by, "a later DisableLoot=true removes the row")
        check(
            sid(22) in by
            and by[sid(22)][2] == "11.0"
            and by[sid(22)][3:] == ["2000.1", "30.0", "GenBase"],
            "a partial block moves a point and keeps its other fields",
        )
        check(
            sid(23) in by and by[sid(23)][5] == "Moved",
            "a partial block can move a pack into the world map",
        )
        check(
            sid(24) in by and by[sid(24)][5] == "Woken",
            "a later SpawnOnStart=true enables the row",
        )
        check(
            sid(25) in by and by[sid(25)][5] == "GenNew",
            "a block with item generators replaces the earlier list",
        )
        check(
            sid(26) in by and by[sid(26)][5] == "Stay",
            "an unrelated field leaves the row as it was",
        )
        check(sid(27) not in by, "a nested SpawnOnStart does not enable a row")
        check(sid(28) not in by, "a nested PrototypeSID is not an item generator")
        want = {1, 5, 7, 22, 23, 24, 25, 26}
        check(
            {int(r_[0], 16) for r_ in rows} == want,
            f"exactly the expected loot spawn points remain (got {len(rows)})",
        )
        c = run(gd, out, "--check")
        check(c.returncode == 0, "--check accepts the file it just wrote")
        path.write_text(text + "x\n", encoding="utf-8")
        check(run(gd, out, "--check").returncode != 0, "--check rejects a stale file")

    if DATA.is_file():
        lines = DATA.read_text(encoding="utf-8").splitlines()
        ok = bool(lines)
        for ln in lines:
            f = ln.split("\t")
            try:
                good = (
                    len(f) == 6
                    and len(f[0]) == 32
                    and f[1] in ("P", "D")
                    and all(float(v) == float(v) for v in f[2:5])
                    and f[5]
                )
            except ValueError:
                good = False
            ok = ok and good
        check(ok, f"data/s2u_lootsp.tsv is well formed ({len(lines)} rows)")
        sids = [ln.split("\t")[0] for ln in lines]
        check(
            sids == sorted(sids) and len(set(sids)) == len(sids),
            "data/s2u_lootsp.tsv has unique sorted SIDs",
        )

    print("lootsp: " + ("FAIL" if fails else "ok"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
