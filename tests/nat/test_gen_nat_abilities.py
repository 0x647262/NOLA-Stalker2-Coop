"""nat_abilities.tsv generator: montage -> ability rows and summon templates."""

import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(REPO / "tools"))
import gen_nat_classes as gnc

DATA = REPO / "data" / "nat_abilities.tsv"
MONT = "/Game/T/{0}.{0}"

ABILITIES = f"""BaseAbility : struct.begin
   SID = BaseAbility
   AbilityType = EAbility::Roar
   EffectsRadius = 2500.f
   Effects : struct.begin
      [0] : struct.begin
         EffectPrototypeSID = Fx1
      struct.end
   struct.end
struct.end
ChildRoar : struct.begin {{refurl=../AbilityPrototypes.cfg;refkey=[0]}}
   SID = ChildRoar
   Montages : struct.begin
      [0] = AnimMontage'{MONT.format("MG_Roar")}'
   struct.end
struct.end
PsyOne : struct.begin
   SID = PsyOne
   AbilityType = EAbility::PSYStrike
   CooldownTag = Tag.Psy
   TriggeredCooldowns : struct.begin
      [0] : struct.begin
         CooldownTag = Tag.Other
         Duration = 99
      struct.end
      [1] : struct.begin
         CooldownTag = Tag.Psy
         Duration = 18
      struct.end
   struct.end
   DistanceRange : struct.begin
      X = 100
      Y = 8000
   struct.end
   Effects : struct.begin
      [0] : struct.begin
         EffectPrototypeSID = FxA
      struct.end
      [1] : struct.begin
         EffectPrototypeSID = empty
      struct.end
      [2] : struct.begin
         EffectPrototypeSID = FxB
      struct.end
   struct.end
   Montages : struct.begin
      [0] = AnimMontage'{MONT.format("MG_Psy")}'
   struct.end
struct.end
PsyTwo : struct.begin {{refkey=PsyOne}}
   SID = PsyTwo
   Effects : struct.begin
      [0] : struct.begin
         EffectPrototypeSID = FxA
      struct.end
      [1] : struct.begin
         EffectPrototypeSID =
      struct.end
      [2] : struct.begin
         EffectPrototypeSID = FxA
      struct.end
   struct.end
struct.end
ChanceRoar : struct.begin
   SID = ChanceRoar
   AbilityType = EAbility::Roar
   EffectsRadius = 3000.f
   EnemyVisibilityParams : struct.begin
      DistanceRange : struct.begin
         X = 0
         Y = 1000
      struct.end
      CanSeeThroughOcluders = false
   struct.end
   Effects : struct.begin
      [0] : struct.begin
         EffectPrototypeSID = FxA
         Chance = 0.f
      struct.end
      [1] : struct.begin
         EffectPrototypeSID = FxB
         Chance = 0.5
      struct.end
      [2] : struct.begin
         EffectPrototypeSID = FxC
         Chance = 2
      struct.end
      [3] : struct.begin
         EffectPrototypeSID = FxD
      struct.end
   struct.end
   Montages : struct.begin
      [0] = AnimMontage'{MONT.format("MG_Chance")}'
   struct.end
struct.end
SummonTest : struct.begin
   SID = SummonTest
   AbilityType = EAbility::Summon
   SummonParams : struct.begin
      SummonObjects : struct.begin
         [0] : struct.begin
            PrototypeSID = CloneOnly
         struct.end
         [1] : struct.begin
            PrototypeSID = RealSpecies
         struct.end
         [2] : struct.begin
            PrototypeSID = Empty
         struct.end
      struct.end
   struct.end
   Montages : struct.begin
      [0] = AnimMontage'{MONT.format("MG_Summon")}'
   struct.end
struct.end
"""
EFFECTS = "".join(
    f"{k} : struct.begin\n   SID = {k}\n   Type = EEffectType::{t}\nstruct.end\n"
    for k, t in (
        ("Fx1", "Composite"),
        ("FxA", "Damage"),
        ("FxB", "Composite"),
        ("FxC", "Damage"),
        ("FxD", "Composite"),
    )
)
SPAWNS = "Spawn1 : struct.begin\n   PrototypeSID = RealSpecies\nstruct.end\n"

fails = 0


def check(ok, msg):
    global fails
    if not ok:
        fails += 1
        print("FAIL " + msg)


def make(td, abilities=ABILITIES, effects=EFFECTS):
    gd = Path(td) / "GameData"
    gd.mkdir()
    (gd / "AbilityPrototypes.cfg").write_text(abilities, encoding="utf-8")
    (gd / "EffectPrototypes.cfg").write_text(effects, encoding="utf-8")
    (gd / "SpawnActorPrototypes.cfg").write_text(SPAWNS, encoding="utf-8")
    return gd


def rows(path):
    out = {}
    for ln in Path(path).read_text(encoding="utf-8").splitlines()[1:]:
        k1, k2, k3, _t, v = ln.split("\t")
        out[(k1, k2, k3)] = v
    return out


def synthetic():
    with tempfile.TemporaryDirectory() as td:
        gd = make(td)
        out = Path(td) / "nat_classes.tsv"
        abil = Path(td) / "nat_abilities.tsv"
        rc = gnc.main(["--gamedata", str(gd), "--out", str(out), "--no-mont"])
        check(
            rc == 0 and abil.is_file(),
            "generator writes nat_abilities.tsv next to --out",
        )
        txt = abil.read_text(encoding="utf-8")
        r = rows(abil)
        check(
            txt.startswith("k1\tk2\tk3\tt\tv\n"),
            "header is k1 k2 k3 t v",
        )
        psy = "s" + MONT.format("MG_Psy")
        check(
            r.get((psy, "sPsyOne", "sfx")) == "FxA,FxB",
            f"empty is dropped from the effect list: {r.get((psy, 'sPsyOne', 'sfx'))!r}",
        )
        check(
            r.get((psy, "sPsyOne", "sdmax")) == "8000", "DistanceRange.Y is the range"
        )
        check(
            r.get((psy, "sPsyOne", "stype")) == "PSYStrike", "type without EAbility::"
        )
        # one row per (montage, ability) pair: the same montage twice, one ability each
        check(
            r.get((psy, "sPsyTwo", "sfx")) == "FxA"
            and r.get((psy, "sPsyTwo", "stype")) == "PSYStrike",
            "a refkey child inherits type and montage and de-duplicates effects: "
            f"{r.get((psy, 'sPsyTwo', 'sfx'))!r}",
        )
        # a positional refkey ([0] is the first struct of the file) is resolved
        roar = "s" + MONT.format("MG_Roar")
        check(
            r.get((roar, "sChildRoar", "sfx")) == "Fx1"
            and r.get((roar, "sChildRoar", "sdmax")) == "2500"
            and r.get((roar, "sChildRoar", "stype")) == "Roar",
            "positional refkey inherits effects and EffectsRadius",
        )
        check(
            " empty" not in txt and "\tempty" not in txt,
            "the sentinel is never emitted",
        )
        # summon templates: the one nobody else spawns is kept, the real species is dropped
        check(
            r.get(("ssummon", "sCloneOnly", "sab")) == "SummonTest",
            "template used only by a summon ability is listed",
        )
        check(
            not any(k[1] == "sRealSpecies" for k in r),
            "template that a spawn source places is a species, not a clone",
        )
        check(
            not any(k[1] in ("sEmpty", "s") for k in r if k[0] == "ssummon"),
            "the Empty prototype is not a template",
        )
        # effect types, chances, cooldown and line of sight
        check(
            r.get((psy, "sPsyOne", "sft")) == "Damage,Composite",
            f"effect types follow the effect list: {r.get((psy, 'sPsyOne', 'sft'))!r}",
        )
        check(r.get((psy, "sPsyOne", "scd")) == "18", "the ability's own cooldown tag")
        check(
            r.get((psy, "sPsyOne", "slos")) == "1", "a psy strike needs a line of sight"
        )
        ch = "s" + MONT.format("MG_Chance")
        check(
            r.get((ch, "sChanceRoar", "sfx")) == "FxB,FxC,FxD",
            f"a Chance 0 effect is dropped: {r.get((ch, 'sChanceRoar', 'sfx'))!r}",
        )
        check(
            r.get((ch, "sChanceRoar", "sfc")) == "0.5,1,1"
            and r.get((ch, "sChanceRoar", "sft")) == "Composite,Damage,Composite",
            "a fractional chance is kept and a chance above 1 is 1",
        )
        check(
            r.get((ch, "sChanceRoar", "sdmax")) == "1000"
            and r.get((ch, "sChanceRoar", "slos")) == "1",
            "a roar that cannot see through occluders is capped by its visibility range and needs a line of sight",
        )
        check(
            (roar, "sChildRoar", "slos") not in r, "an open roar needs no line of sight"
        )
        # deterministic
        first = txt
        gnc.main(["--gamedata", str(gd), "--out", str(out), "--no-mont"])
        check(abil.read_text(encoding="utf-8") == first, "output is deterministic")
        check(
            gnc.main(["--gamedata", str(gd), "--out", str(out), "--check", "--no-mont"])
            == 0,
            "--check accepts the generated tables",
        )
        abil.write_text(first + "x\n", encoding="utf-8")
        check(
            gnc.main(["--gamedata", str(gd), "--out", str(out), "--check", "--no-mont"])
            == 1,
            "--check rejects a changed abilities table",
        )


def unknown_effect():
    bad = ABILITIES.replace("FxB", "FxMissing")
    with tempfile.TemporaryDirectory() as td:
        gd = make(td, abilities=bad)
        try:
            gnc.main(
                ["--gamedata", str(gd), "--out", str(Path(td) / "c.tsv"), "--strict"]
            )
            check(
                False, "an effect missing from EffectPrototypes must fail a strict run"
            )
        except SystemExit as e:
            check("FxMissing" in str(e), f"failure names the unknown effect: {e}")
    # A merged mod tree: warn and drop, the sync goes on.
    with tempfile.TemporaryDirectory() as td:
        gd = make(td, abilities=bad)
        out = Path(td) / "c.tsv"
        try:
            rc = gnc.main(["--gamedata", str(gd), "--out", str(out), "--no-mont"])
        except SystemExit as e:
            rc = f"SystemExit {e}"
        check(rc == 0, f"a non-strict run drops the unknown effect and goes on: {rc}")
        if rc == 0:
            txt = (Path(td) / "nat_abilities.tsv").read_text(encoding="utf-8")
            check("FxMissing" not in txt, "the unknown effect is not emitted")
            check("PsyOne\tsfx\ts\tFxA\n" in txt, "the rest of the list survives")
    # The vanilla dangling reference is dropped only while it is really undefined.
    dangling = ABILITIES.replace("FxB", "MediumWeaponStagger")
    with tempfile.TemporaryDirectory() as td:
        gd = make(td, abilities=dangling)
        out = Path(td) / "c.tsv"
        rc = gnc.main(
            ["--gamedata", str(gd), "--out", str(out), "--no-mont", "--strict"]
        )
        txt = (Path(td) / "nat_abilities.tsv").read_text(encoding="utf-8")
        check(
            rc == 0 and "MediumWeaponStagger" not in txt,
            "undefined dangling effect is dropped quietly",
        )
    with tempfile.TemporaryDirectory() as td:
        gd = make(
            td,
            abilities=dangling,
            effects=EFFECTS
            + "MediumWeaponStagger : struct.begin\n   SID = MediumWeaponStagger\n   Type = EEffectType::VelocityChange\nstruct.end\n",
        )
        out = Path(td) / "c.tsv"
        gnc.main(["--gamedata", str(gd), "--out", str(out), "--no-mont", "--strict"])
        txt = (Path(td) / "nat_abilities.tsv").read_text(encoding="utf-8")
        check("MediumWeaponStagger" in txt, "a mod that defines the effect keeps it")


def committed():
    check(DATA.is_file(), "data/nat_abilities.tsv exists")
    if not DATA.is_file():
        return
    lines = DATA.read_text(encoding="utf-8").splitlines()
    check(lines[0] == "k1\tk2\tk3\tt\tv", "committed header")
    r = rows(DATA)
    check(
        r.get(("ssummon", "sFaustSummon", "sab")) == "Faust_CombatSummonAbility",
        "Faust's summon template row",
    )
    for sid in (
        "PseudoDogCombatSummon",
        "PseudoDogRetreatSummon",
        "Bayun_Collar_Clone",
    ):
        check(("ssummon", "s" + sid, "sab") in r, f"{sid} template row")
    for sid in ("Blinddog", "Boar", "Tushkan"):
        check(
            ("ssummon", "s" + sid, "sab") not in r,
            f"deer-summoned species {sid} is not a template",
        )
    faust = "s/Game/_STALKER2/Animations/Characters/Faust/Montages/MG_Faust_PSY_Strike.MG_Faust_PSY_Strike"
    cands = sorted(k[1] for k in r if k[0] == faust and k[2] == "stype")
    check(
        cands
        == ["sFaust_IntroPSYAttack", "sHuman_CombatPSYAttack", "sNoDamagePSYAttack"],
        f"Faust psy strike has three candidates: {cands}",
    )
    check(
        all(
            "empty" not in v.split(",") and "" not in v.split(",")
            for k, v in r.items()
            if k[2] == "sfx"
        ),
        "no sentinel effect in the committed table",
    )
    check(
        "MediumWeaponStagger" not in DATA.read_text(encoding="utf-8"),
        "the dangling vanilla effect is dropped",
    )
    keys = [ln.split("\t")[:3] for ln in lines[1:]]
    check(len({tuple(k) for k in keys}) == len(keys), "keys are unique")


def main():
    synthetic()
    unknown_effect()
    committed()
    print("nat abilities generator: " + ("FAIL" if fails else "ok"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
