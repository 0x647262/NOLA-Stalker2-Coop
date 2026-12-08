"""Generate data/s2u_destruct.tsv, data/s2u_artspawn.tsv, and data/s2u_anomaly.tsv from GameData."""
from __future__ import annotations

import argparse
import os
import sys
from typing import Dict, List, Tuple

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import s2cfg

# Three arch-anomalies without matching stationary Blueprint rows in AnomalyPrototypes.cfg.
MANUAL_ARCH_ANOMALIES: Dict[str, Tuple[int, int, str, int]] = {
    "BP_LightningBallAnomaly_C": (3, 250, "LightningBallAnomaly", 300),
    "BP_VortexAnomaly_C": (4, 250, "VortexAnomaly", 300),
    "BP_WhirlwindAnomaly_C": (4, 250, "WhirlwindAnomaly", 300),
}

# Runtime sync overrides for anomalies whose raw cfg values (Cooldown=0 -> C++ ambient_skip,
# huge outer radius, or multi-shape Box/Cylinder split) need tuned sync parameters.
ANOMALY_RUNTIME_OVERRIDES: Dict[str, Tuple[int, int, str, int]] = {
    "BP_ClickerAnomaly_C": (3, 250, "ClickerAnomaly", 400),
    "BP_DiamondAnomaly_C": (3, 250, "DiamondAnomaly", 300),
    "BP_PsyAnomaly_C": (3, 250, "PsyAnomaly", 300),
    "BP_SteamAnomaly_C": (5, 400, "ClassicFireAnomaly", 250),
    "BP_ToxicCloudAnomaly_C": (3, 250, "ToxicCloudAnomaly", 300),
}

SKIP_ANOMALY_TYPES = {"EAnomalyType::LightningBallAnomaly", "EAnomalyType::PSYAnomaly"}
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
        return int(round(float(s)))
    except ValueError:
        return default


def build_destruct(gd: str) -> Dict[str, Dict[str, str]]:
    dests = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "DestructibleObjectPrototypes"))
    out: Dict[str, Dict[str, str]] = {}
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
                ap = s2cfg.asset_path(opts[0].get("AssetPath", "")) if opts and isinstance(opts[0], dict) else ""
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


def build_artspawn(gd: str) -> List[Tuple[str, str, str, str, str, str]]:
    rows: List[Tuple[str, str, str, str, str, str]] = []
    for key, _attrs, lines in s2cfg.iter_top_blocks(s2cfg.cfg_sources(gd, "SpawnActorPrototypes")):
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
            rows.append((key, psid, px, py, pz, ons))
    rows.sort(key=lambda r: r[0])
    return rows


def build_anomaly(gd: str) -> Dict[str, Tuple[int, int, str, int]]:
    anoms = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "AnomalyPrototypes"))
    out: Dict[str, Tuple[int, int, str, int]] = {}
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

    out.update(MANUAL_ARCH_ANOMALIES)
    out.update(ANOMALY_RUNTIME_OVERRIDES)
    return out


def render_destruct(dest_map: Dict[str, Dict[str, str]]) -> str:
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


def render_artspawn(rows: List[Tuple[str, str, str, str, str, str]]) -> str:
    lines = ["sid\tproto\tx\ty\tz\tonstart"]
    for r in rows:
        lines.append("\t".join(r))
    return "\n".join(lines) + "\n"


def render_anomaly(anom_map: Dict[str, Tuple[int, int, str, int]]) -> str:
    lines = ["k1\tk2\tt\tv"]
    for bp_c in sorted(anom_map.keys()):
        cd, h, name, r = anom_map[bp_c]
        lines.append(f"s{bp_c}\tscd\ti\t{cd}")
        lines.append(f"s{bp_c}\tsh\ti\t{h}")
        lines.append(f"s{bp_c}\tsn\ts\t{name}")
        lines.append(f"s{bp_c}\tsr\ti\t{r}")
    return "\n".join(lines) + "\n"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate s2u_destruct.tsv, s2u_artspawn.tsv, s2u_anomaly.tsv")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata())
    ap.add_argument("--out", default=os.path.join(ROOT, "data"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    dest_map = build_destruct(args.gamedata)
    art_rows = build_artspawn(args.gamedata)
    anom_map = build_anomaly(args.gamedata)

    files = {
        "s2u_destruct.tsv": render_destruct(dest_map),
        "s2u_artspawn.tsv": render_artspawn(art_rows),
        "s2u_anomaly.tsv": render_anomaly(anom_map),
    }

    bad = 0
    for name, txt in files.items():
        out_path = os.path.join(args.out, name)
        nrows = txt.count("\n") - 1
        if args.check:
            cur = open(out_path, encoding="utf-8", newline="").read() if os.path.exists(out_path) else ""
            if cur != txt:
                bad += 1
                print(f"DIFF {name} ({nrows} rows)")
            else:
                print(f"OK {name} ({nrows} rows)")
        else:
            os.makedirs(args.out, exist_ok=True)
            with open(out_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(txt)
            print(f"wrote {out_path} ({nrows} rows)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
