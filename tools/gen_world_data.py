"""Generate data/s2u_destruct.tsv, data/s2u_artspawn.tsv, and data/s2u_anomaly.tsv from GameData."""

from __future__ import annotations

import argparse
import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import s2cfg

# An anomaly prototype that carries any of these cfg keys moves on its own (the wandering balls). The set is read
# from the dump rather than named here: every prototype with such a key becomes a roaming row, whatever its type.
ROAM_MARKERS = (
    "MovementSpeed",
    "MoveToTargetUpdateDelay",
    "MovementLocationPriorityRadius",
)

# Runtime sync overrides for anomalies whose raw cfg values (Cooldown=0 -> C++ ambient_skip,
# huge outer radius, or multi-shape Box/Cylinder split) need tuned sync parameters.
ANOMALY_RUNTIME_OVERRIDES: dict[str, tuple[int, int, str, int]] = {
    "BP_ClickerAnomaly_C": (3, 250, "ClickerAnomaly", 400),
    "BP_DiamondAnomaly_C": (3, 250, "DiamondAnomaly", 300),
    "BP_PsyAnomaly_C": (3, 250, "PsyAnomaly", 300),
    "BP_SteamAnomaly_C": (5, 400, "ClassicFireAnomaly", 250),
    "BP_ToxicCloudAnomaly_C": (3, 250, "ToxicCloudAnomaly", 300),
}

SKIP_ANOMALY_TYPES = {"EAnomalyType::PSYAnomaly"}
SKIP_ANOMALY_BPS = {"BP_PsyAnomaly_Sphere"}


def _pkg_mesh_name(ref_str: str) -> str:
    """Extract UE package basename (before '.') to preserve canonical mesh casing."""
    path = s2cfg.asset_path(ref_str)
    if not path:
        return ""
    leaf = path.rsplit("/", 1)[-1]
    return leaf.split(".", 1)[0].strip()


def _parse_int(val: object, default: int) -> int:
    if val is None:
        return default
    s = str(val).strip().rstrip("fF")
    if not s:
        return default
    try:
        return round(float(s))
    except ValueError:
        return default


def build_destruct(gd: str) -> dict[str, dict[str, str]]:
    dests = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "DestructibleObjectPrototypes"))
    out: dict[str, dict[str, str]] = {}
    for k in dests:
        if k in ("[0]", "Empty"):
            continue
        m = s2cfg.resolve_merged(dests, k)
        sid = m.get("SID", "")
        mesh = _pkg_mesh_name(m.get("OriginalMesh", ""))
        if not mesh or not sid or sid == "Empty":
            continue
        if mesh in out:
            continue

        au = s2cfg.asset_path(m.get("DestructAudioEvent", ""))
        sx = m.get("ExplosionPrototypeSID", "")
        phases = s2cfg.list_values(m.get("ObjectPhaseSettings"))
        fx = ""
        nm = ""
        acts = set()
        for ph in phases:
            if not isinstance(ph, dict):
                continue
            for act in s2cfg.list_values(ph.get("DestructibleActions")):
                if not isinstance(act, dict):
                    continue
                at = act.get("ActionType", "")
                acts.add(at)
                opts = s2cfg.list_values(act.get("AssetOptions"))
                ap = (
                    s2cfg.asset_path(opts[0].get("AssetPath", ""))
                    if opts and isinstance(opts[0], dict)
                    else ""
                )
                if at == "EDestructionActionType::PlayVisualEffect" and not fx and ap:
                    fx = ap
                elif at == "EDestructionActionType::SetNewMesh" and not nm and ap:
                    nm = ap

        if "EDestructionActionType::Explode" in acts or sx:
            kind = "explode"
        elif "EDestructionActionType::Destroy" in acts:
            kind = "destroy"
        elif "EDestructionActionType::SetNewMesh" in acts:
            kind = "mesh"
        elif "EDestructionActionType::EnablePhysics" in acts:
            kind = "physics"
        else:
            kind = "movable"

        out[mesh] = {
            "au": au,
            "fx": fx,
            "k": kind,
            "nm": nm,
            "p": str(max(1, len(phases))),
            "q": "0",
            "s": sid,
            "x": sx,
        }
    return out


def _load_artspawn_seed(path: str) -> list[tuple[str, str, str, str, str, str]]:
    rows: list[tuple[str, str, str, str, str, str]] = []
    if not os.path.isfile(path):
        return rows
    with open(path, encoding="utf-8", errors="replace") as f:
        for idx, raw in enumerate(f):
            ln = raw.rstrip("\n")
            if idx == 0 or not ln.strip():
                continue
            sid, proto, x, y, z, onstart = ln.split("\t")
            rows.append((sid, proto, x, y, z, onstart))
    return rows


def build_artspawn(
    gd: str, seed_path: str | None = None
) -> list[tuple[str, str, str, str, str, str]]:
    if seed_path is None:
        seed_path = os.path.join(ROOT, "data", "s2u_artspawn.tsv")
    fresh: dict[str, tuple[str, str, str, str, str, str]] = {}
    for key, _attrs, lines in s2cfg.iter_top_blocks(
        s2cfg.cfg_sources(gd, "SpawnActorPrototypes")
    ):
        stype = psid = px = py = pz = ons = level = ""
        for ln in lines:
            if ln.startswith("SpawnType ="):
                stype = ln.split("=", 1)[1].strip()
            elif ln.startswith("SpawnedPrototypeSID ="):
                psid = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionX ="):
                px = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionY ="):
                py = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionZ ="):
                pz = ln.split("=", 1)[1].strip()
            elif ln.startswith("SpawnOnStart ="):
                ons = ln.split("=", 1)[1].strip()
            elif ln.startswith("LevelName ="):
                level = ln.split("=", 1)[1].strip()
        if stype == "ESpawnType::ArtifactSpawner" and level.startswith("WorldMap_WP"):
            fresh[key] = (key, psid, px, py, pz, ons)
    # The seed file is append-only: a seeded row keeps its 1-based index even when the game dump no longer
    # has it (the old row is kept verbatim). Rows new to the dump are appended in SID order.
    rows: list[tuple[str, str, str, str, str, str]] = []
    for seed_row in _load_artspawn_seed(seed_path):
        rows.append(fresh.pop(seed_row[0], seed_row))
    rows.extend(fresh[sid] for sid in sorted(fresh))
    return rows


def is_roaming(proto: dict[str, object]) -> bool:
    """True when the merged prototype carries movement parameters (a self-moving actor)."""
    return any(k in proto for k in ROAM_MARKERS)


def _truthy(val: object) -> bool:
    return str(val).strip().lower() == "true"


def build_anomaly(
    gd: str,
    roam: dict[str, tuple[int, int]] | None = None,
) -> dict[str, tuple[int, int, str, int]]:
    """Blueprint class -> (cooldown, height, type name, radius).

    `roam`, when given, is filled with Blueprint class -> (hunt distance cm, hunts slotted artifacts 0/1) for every
    roaming prototype. Prototypes sharing a Blueprint keep the first one in key order.
    """
    anoms = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "AnomalyPrototypes"))
    out: dict[str, tuple[int, int, str, int]] = {}
    for k in sorted(anoms.keys()):
        if k in ("AnomalyBase", "Empty") or k.startswith("["):
            continue
        m = s2cfg.resolve_merged(anoms, k)
        atype = m.get("Type", "")
        if atype in SKIP_ANOMALY_TYPES:
            continue
        bp = s2cfg.asset_name(m.get("Blueprint", ""))
        if not bp or bp in SKIP_ANOMALY_BPS:
            continue
        bp_c = bp + "_C"
        if bp_c in out:
            continue
        cd = _parse_int(m.get("Cooldown"), 0)
        h = _parse_int(m.get("CollisionHeight"), 200)
        r = _parse_int(m.get("Radius"), 200)
        name = atype.split("::", 1)[-1] if "::" in atype else m.get("SID", k)
        out[bp_c] = (cd, h, name, r)
        if roam is not None and is_roaming(m):
            roam[bp_c] = (
                _parse_int(m.get("HuntDistance"), 0),
                1 if _truthy(m.get("OnlyDetectSlotsArtifacts", "false")) else 0,
            )

    out.update(ANOMALY_RUNTIME_OVERRIDES)
    return out


def build_artifact_tiers(gd: str) -> dict[str, int]:
    """Artifact SID -> tier. A tier is the rank of the item's rarity among all rarities, ordered by mean cost."""
    items = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "ItemPrototypes"))
    sids: dict[str, str] = {}
    costs: dict[str, list[float]] = {}
    for k in sorted(items.keys()):
        if k.startswith("[") or k.startswith("Template"):
            continue
        m = items[k]
        if not isinstance(m, dict):
            continue
        m = s2cfg.resolve_merged(items, k)
        if m.get("Type") != "EItemType::Artifact":
            continue
        rarity = str(m.get("Rarity", "")).strip()
        if not rarity:
            continue
        sids[k] = rarity
        try:
            costs.setdefault(rarity, []).append(
                float(str(m.get("Cost", "0")).rstrip("fF") or 0)
            )
        except ValueError:
            costs.setdefault(rarity, []).append(0.0)
    order = sorted(costs, key=lambda r: (sum(costs[r]) / len(costs[r]), r))
    rank = {r: i for i, r in enumerate(order)}
    return {sid: rank[r] for sid, r in sids.items()}


def render_destruct(dest_map: dict[str, dict[str, str]]) -> str:
    lines = ["k1\tk2\tt\tv"]
    for mesh in sorted(dest_map.keys()):
        d = dest_map[mesh]
        lines.append(f"s{mesh}\tsau\ts\t{d['au']}")
        lines.append(f"s{mesh}\tsfx\ts\t{d['fx']}")
        lines.append(f"s{mesh}\tsk\ts\t{d['k']}")
        lines.append(f"s{mesh}\tsnm\ts\t{d['nm']}")
        lines.append(f"s{mesh}\tsp\ti\t{d['p']}")
        lines.append(f"s{mesh}\tsq\ti\t{d['q']}")
        lines.append(f"s{mesh}\tss\ts\t{d['s']}")
        lines.append(f"s{mesh}\tsx\ts\t{d['x']}")
    return "\n".join(lines) + "\n"


def render_artspawn(rows: list[tuple[str, str, str, str, str, str]]) -> str:
    lines = ["sid\tproto\tx\ty\tz\tonstart"]
    for r in rows:
        lines.append("\t".join(r))
    return "\n".join(lines) + "\n"


def render_anomaly(
    anom_map: dict[str, tuple[int, int, str, int]],
    roam: dict[str, tuple[int, int]] | None = None,
    tiers: dict[str, int] | None = None,
) -> str:
    lines = ["k1\tk2\tt\tv"]
    roam = roam or {}
    for bp_c in sorted(anom_map.keys()):
        cd, h, name, r = anom_map[bp_c]
        lines.append(f"s{bp_c}\tscd\ti\t{cd}")
        lines.append(f"s{bp_c}\tsh\ti\t{h}")
        lines.append(f"s{bp_c}\tsn\ts\t{name}")
        lines.append(f"s{bp_c}\tsr\ti\t{r}")
        if bp_c in roam:
            hunt, slots = roam[bp_c]
            lines.append(f"s{bp_c}\tsm\ti\t1")
            lines.append(f"s{bp_c}\tshd\ti\t{hunt}")
            lines.append(f"s{bp_c}\tsas\ti\t{slots}")
    for sid in sorted(tiers or {}):
        lines.append(f"s{sid}\tstier\ti\t{tiers[sid]}")
    return "\n".join(lines) + "\n"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="Generate s2u_destruct.tsv, s2u_artspawn.tsv, s2u_anomaly.tsv"
    )
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata())
    ap.add_argument("--out", default=os.path.join(ROOT, "data"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    dest_map = build_destruct(args.gamedata)
    art_rows = build_artspawn(args.gamedata)
    roam: dict[str, tuple[int, int]] = {}
    anom_map = build_anomaly(args.gamedata, roam)
    tiers = build_artifact_tiers(args.gamedata)

    files = {
        "s2u_destruct.tsv": render_destruct(dest_map),
        "s2u_artspawn.tsv": render_artspawn(art_rows),
        "s2u_anomaly.tsv": render_anomaly(anom_map, roam, tiers),
    }

    bad = 0
    for name, txt in files.items():
        out_path = os.path.join(args.out, name)
        nrows = txt.count("\n") - 1
        rc = s2cfg.write_or_check(out_path, txt, args.check)
        if rc:
            bad += 1
        elif not args.check:
            print(f"wrote {out_path} ({nrows} rows)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
