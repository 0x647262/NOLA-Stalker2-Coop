"""Shared UE animation JSON export helpers for gen_wrl_tab.py and gen_wsh_tab.py."""

import glob
import json
import os

ADD = {
    "EAdditiveAnimationType::AAT_None": 0,
    "EAdditiveAnimationType::AAT_LocalSpaceBase": 1,
    "EAdditiveAnimationType::AAT_RotationOffsetMeshSpace": 2,
}


def load_dirs(roots):
    if isinstance(roots, str):
        roots = [roots]
    out = {}
    for root in roots:
        for p in glob.glob(os.path.join(root, "**", "*.json"), recursive=True):
            with open(p, encoding="utf-8") as f:
                d = json.load(f)
            out[d[0]["Name"]] = d
    return out


def leaf(op):
    return op.split("/")[-1].split(".")[0]


def game_path(op):
    base = op.rsplit(".", 1)[0]
    return base + "." + base.split("/")[-1]
