"""Generate data/s2u_detector.tsv from GameData ItemPrototypes."""

from __future__ import annotations

import argparse
import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import s2cfg

HEADER = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"


def _fmt_num(val: object) -> str:
    s = str(val if val is not None else "").strip().rstrip("fF")
    if not s:
        return "0"
    v = float(s)
    if v.is_integer():
        return str(int(v))
    return f"{v:.6g}"


def build(gd: str) -> list[tuple[str, str, str, str, str]]:
    gd = s2cfg.normalize_gamedata(gd)
    ip_paths = s2cfg.cfg_sources(gd, "ItemPrototypes")
    if not ip_paths:
        raise SystemExit("no ItemPrototypes found under " + gd)
    items = s2cfg.load_cfg(ip_paths)
    rows: list[tuple[str, str, str, str, str]] = []
    for key in items:
        if (
            key.startswith("[")
            or s2cfg.is_template_sid(key)
            or key.lower().endswith(("patch", "_patch"))
        ):
            continue
        if s2cfg.resolve_get(items, key, "Type", default="") != "EItemType::Detector":
            continue
        m = s2cfg.resolve_merged(items, key)
        sid = m.get("SID") if isinstance(m.get("SID"), str) and m.get("SID") else key
        det_type = str(m.get("DetectorType") or "").split("::")[-1]
        work_rad = _fmt_num(m.get("DetectorWorkRadius"))
        show_rad = _fmt_num(m.get("ShowArtifactRadius"))
        min_rad = _fmt_num(m.get("MinDetectRadius"))
        rows.append((sid, det_type, work_rad, show_rad, min_rad))
    rows.sort(key=lambda r: r[0])
    return rows


def _resolve_out(out_arg: str) -> str:
    if os.path.isdir(out_arg) or not out_arg.lower().endswith(".tsv"):
        return os.path.join(out_arg, "s2u_detector.tsv")
    return out_arg


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Generate s2u_detector.tsv from ItemPrototypes"
    )
    ap.add_argument(
        "--gamedata", "--cfg", dest="gamedata", default=s2cfg.default_gamedata()
    )
    ap.add_argument("--out", default=os.path.join(ROOT, "data", "s2u_detector.tsv"))
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args(argv)
    rows = build(a.gamedata)
    txt = HEADER + "".join("\t".join(r) + "\n" for r in rows)
    out_path = _resolve_out(a.out)
    rc = s2cfg.write_or_check(out_path, txt, a.check)
    if not a.check and rc == 0:
        print(f"{out_path}: {len(rows)} rows")
    return rc


if __name__ == "__main__":
    sys.exit(main())
