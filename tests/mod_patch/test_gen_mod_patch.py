#!/usr/bin/env python3
"""Unit tests for tools/gen_mod_patch.py."""

import os
import struct
import sys
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(REPO, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import gen_mod_patch as gmp


def _build_fstr(s: str) -> bytes:
    b = s.encode("utf-8") + b"\x00"
    return struct.pack("<i", len(b)) + b


def _build_synthetic_utoc_v8(mount: str, files: list[tuple[str, str]]) -> bytes:
    """Build minimal UE 5.5 .utoc v8 with FIoDirectoryIndexResource."""
    # Directory tree: root dir (index 0) -> single child dir "" or flat files under root
    str_tab: list[str] = []
    str_idx: dict[str, int] = {}

    def intern(s: str) -> int:
        if s not in str_idx:
            str_idx[s] = len(str_tab)
            str_tab.append(s)
        return str_idx[s]

    dir_entries = [(0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0 if files else 0xFFFFFFFF)]
    file_entries = []
    for i, (_d, fname) in enumerate(files):
        nxt = i + 1 if i + 1 < len(files) else 0xFFFFFFFF
        file_entries.append((intern(fname), nxt, i))

    dir_buf = bytearray()
    dir_buf += _build_fstr(mount)
    dir_buf += struct.pack("<I", len(dir_entries))
    for de in dir_entries:
        dir_buf += struct.pack("<IIII", *de)
    dir_buf += struct.pack("<I", len(file_entries))
    for fe in file_entries:
        dir_buf += struct.pack("<III", *fe)
    dir_buf += struct.pack("<I", len(str_tab))
    for s in str_tab:
        dir_buf += _build_fstr(s)

    hdr_sz = 144
    entry_cnt = len(files)
    blk_cnt = 1
    blk_sz = 12
    meth_cnt = 1
    meth_len = 32
    seed_cnt = 0
    cont_flags = 9

    hdr = bytearray(hdr_sz)
    hdr[:16] = b"-==--==--==--==-"
    struct.pack_into(
        "<B3xIIIIIIII",
        hdr,
        16,
        8,
        hdr_sz,
        entry_cnt,
        blk_cnt,
        blk_sz,
        meth_cnt,
        meth_len,
        len(dir_buf),
        1,
    )
    struct.pack_into("<II", hdr, 80, cont_flags, seed_cnt)

    body_pad = b"\x00" * (
        entry_cnt * 12
        + entry_cnt * 10
        + seed_cnt * 4
        + blk_cnt * blk_sz
        + meth_cnt * meth_len
    )
    return bytes(hdr) + body_pad + bytes(dir_buf)


def _build_asset_registry_names(names: list[str]) -> bytes:
    """Build UE5 FAssetRegistryState LoadNameBatch prefix."""
    headers = bytearray()
    strings = bytearray()
    for n in names:
        enc = n.encode("utf-8")
        ln = len(enc)
        # ((h & 0x7F) << 8) | (h >> 8) == ln -> high byte = ln & 0x7F, low byte = ln >> 8
        h = ((ln & 0xFF) << 8) | ((ln >> 8) & 0x7F)
        headers += struct.pack("<H", h)
        strings += enc
    hdr = bytearray(40)
    struct.pack_into("<IIIIQ", hdr, 16, 18, 1, len(names), len(strings), 0xC1640000)
    hashes = b"\x00" * (len(names) * 8)
    return bytes(hdr) + hashes + bytes(headers) + bytes(strings)


class TestGenModPatch(unittest.TestCase):
    def test_row_level_diffs_all_modes(self):
        self.assertIsNone(gmp.diff_table_rows("flags.tsv", "a\n", "b\n"))
        self.assertIsNone(gmp.diff_table_rows("mc_tags.tsv", "a\n", "b\n"))
        self.assertIsNone(gmp.diff_table_rows("nola_runtime.tsv", "a\n", "b\n"))

        # D1 EAV: widening k1..k2 -> k1..k3 preserves unchanged 2-key rows, emits -tombstones before upserts
        base_d1 = "k1\tk2\tk3\tt\tv\nGunA\tDmg\t\tf\t10\nGunB\tDmg\t\tf\t20\nGunDel\tDmg\t\tf\t1\n"
        self.assertIsNone(gmp.diff_table_rows("weapons_main.tsv", base_d1, base_d1))
        mod_d1 = (
            "k1\tk2\tk3\tt\tv\n"
            "GunA\tDmg\t\tf\t10\n"
            "GunB\tDmg\t\tf\t25\n"
            "GunC\tMode\tAuto\tf\t50\n"
        )
        diff_d1 = gmp.diff_table_rows("weapons_main.tsv", base_d1, mod_d1)
        self.assertEqual(
            diff_d1,
            "k1\tk2\tk3\tt\tv\n-GunDel\tDmg\nGunB\tDmg\t\tf\t25\nGunC\tMode\tAuto\tf\t50\n",
        )

        # Prefix-shadow re-emission: deleting parent GunX while child GunX\tSub survives
        base_px = "k1\tk2\tt\tv\nGunX\ti\t1\nGunX\tSub\tf\t9\n"
        mod_px = "k1\tk2\tt\tv\nGunX\tSub\tf\t9\n"
        self.assertEqual(
            gmp.diff_table_rows("weapons_main.tsv", base_px, mod_px),
            "k1\tk2\tt\tv\n-GunX\nGunX\tSub\tf\t9\n",
        )

        # Keyed 1 col, no header (pup_armor_gen.tsv)
        diff_k1 = gmp.diff_table_rows(
            "pup_armor_gen.tsv",
            "ArmorA\tMeshA\nArmorB\tMeshB\n",
            "ArmorA\tMeshA\nArmorC\tMeshC\n",
        )
        self.assertEqual(diff_k1, "ArmorC\tMeshC\n-ArmorB\n")

        # Keyed 1 col, with header (s2u_drop.tsv)
        diff_k1h = gmp.diff_table_rows(
            "s2u_drop.tsv", "sid\tdrop\nA\t1\nB\t2\n", "sid\tdrop\nA\t1\nB\t3\n"
        )
        self.assertEqual(diff_k1h, "sid\tdrop\nB\t3\n")

        # Keyed 2 cols, no header (mod_meta.tsv)
        diff_k2 = gmp.diff_table_rows(
            "mod_meta.tsv",
            "subsystem\tSubA_C\tworld\tb\n",
            "subsystem\tSubA_C\tworld\tb\nsubsystem\tSubB_C\tplayer\tauto\n",
        )
        self.assertEqual(diff_k2, "subsystem\tSubB_C\tplayer\tauto\n")

        # LineSet
        diff_ls = gmp.diff_table_rows("s2c_skip.txt", "Keep\nOld\n", "Keep\nNew\n")
        self.assertEqual(diff_ls, "New\n-Old\n")

        # AppendIndexed (1D loot_sids + srows s2u_vendor)
        diff_ai = gmp.diff_table_rows(
            "loot_sids.tsv",
            "k1\tt\tv\ni1\ts\tItemA\n",
            "k1\tt\tv\ni1\ts\tItemA\ni2\ts\tItemB\n",
        )
        self.assertEqual(diff_ai, "ItemB\n")

        base_v = "k1\tk2\tk3\tt\tv\nsn\t\t\ti\t1\nsrows\ti1\ti1\ti\t100\nsrows\ti1\ti4\ts\tbartender\n"
        self.assertIsNone(gmp.diff_table_rows("s2u_vendor.tsv", base_v, base_v))
        mod_v = (
            base_v.replace("\ti\t1\n", "\ti\t2\n")
            + "srows\ti2\ti1\ti\t200\nsrows\ti2\ti4\ts\tmedic\n"
        )
        diff_v = gmp.diff_table_rows("s2u_vendor.tsv", base_v, mod_v)
        self.assertEqual(
            diff_v,
            "k1\tk2\tk3\tt\tv\nsrows\ti1\ti1\ti\t200\nsrows\ti1\ti4\ts\tmedic\n",
        )

        # Non-additive srows emits #replace
        mod_v_del = "k1\tk2\tk3\tt\tv\nsn\t\t\ti\t1\nsrows\ti1\ti1\ti\t999\nsrows\ti1\ti4\ts\tmedic\n"
        diff_v_rep = gmp.diff_table_rows("s2u_vendor.tsv", base_v, mod_v_del)
        self.assertTrue(diff_v_rep is not None and diff_v_rep.startswith("#replace\n"))

    def test_utoc_v8_deep_siblings_no_recursion_error(self):
        # >1200 sibling directories must parse iteratively without RecursionError
        n = 1205
        dir_buf = bytearray()
        dir_buf += _build_fstr("../../../Stalker2/Mods/Deep/Content/")
        dir_buf += struct.pack("<I", n)
        for i in range(n):
            nxt = i + 1 if i + 1 < n else 0xFFFFFFFF
            dir_buf += struct.pack("<IIII", i, 0xFFFFFFFF, nxt, i)
        dir_buf += struct.pack("<I", n)
        for i in range(n):
            dir_buf += struct.pack("<III", n, 0xFFFFFFFF, i)
        dir_buf += struct.pack("<I", n + 1)
        for i in range(n):
            dir_buf += _build_fstr(f"D{i}")
        dir_buf += _build_fstr("f.uasset")

        hdr_sz = 144
        hdr = bytearray(hdr_sz)
        hdr[:16] = b"-==--==--==--==-"
        struct.pack_into(
            "<B3xIIIIIIII", hdr, 16, 8, hdr_sz, n, 1, 12, 1, 32, len(dir_buf), 1
        )
        struct.pack_into("<II", hdr, 80, 9, 0)
        raw = bytes(hdr) + b"\x00" * (n * 12 + n * 10 + 12 + 32) + bytes(dir_buf)
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "deep.utoc")
            with open(p, "wb") as fh:
                fh.write(raw)
            _m, files = gmp.parse_utoc_directory(p)
            self.assertEqual(len(files), n)

    def test_utoc_v8_and_asset_registry_scan(self):
        with tempfile.TemporaryDirectory() as td:
            utoc = os.path.join(td, "CoolMod_NC.utoc")
            raw_utoc = _build_synthetic_utoc_v8(
                "../../../Stalker2/Mods/CoolMod/Content/",
                [
                    ("", "MWS_CoolMod.uasset"),
                    ("", "PG_MG_Wave.uasset"),
                    ("", "AS_ReloadCool.uasset"),
                    ("", "AS_ShotCool.uasset"),
                    ("", "BP_AI_BloodMutant.uasset"),
                ],
            )
            with open(utoc, "wb") as fh:
                fh.write(raw_utoc)
            mount, files = gmp.parse_utoc_directory(utoc)
            self.assertEqual(mount, "../../../Stalker2/Mods/CoolMod/Content/")
            self.assertEqual(len(files), 5)

            reg_raw = _build_asset_registry_names(
                ["ModWorldSubsystem", "AnimMontage", "AnimSequence", "MWS_CoolMod_C"]
            )
            reg_names = gmp.parse_asset_registry_names(reg_raw)
            self.assertIn("MWS_CoolMod_C", reg_names)

            assets = gmp.scan_mod_assets(files, reg_names)
            self.assertEqual(assets["subsystems"], ["MWS_CoolMod_C"])
            self.assertEqual(assets["anim_actions"], ["/CoolMod/PG_MG_Wave.PG_MG_Wave"])
            self.assertEqual(
                assets["anim_wreload"], ["/CoolMod/AS_ReloadCool.AS_ReloadCool"]
            )
            self.assertEqual(assets["anim_wshot"], ["/CoolMod/AS_ShotCool.AS_ShotCool"])
            self.assertEqual(assets["ai_classes"], ["BP_AI_BloodMutant_C"])

            scaff = gmp.build_scaffold_tables(assets)
            self.assertIn("mod_meta.tsv", scaff)
            self.assertIn("pup_actions.tsv", scaff)
            self.assertIn("pup_wreload_anim.tsv", scaff)
            self.assertIn("pup_wshot_anim.tsv", scaff)
            self.assertIn("nat_classes.tsv", scaff)
            self.assertIn("\tx0\t", scaff["pup_actions.tsv"])

            patch_dir = os.path.join(td, "patch")
            os.makedirs(patch_dir)
            for fn, txt in scaff.items():
                with open(
                    os.path.join(patch_dir, fn), "w", encoding="utf-8", newline="\n"
                ) as fh:
                    fh.write(txt)
            self.assertEqual(gmp.validate_patch_dir(patch_dir), [])

            # Reject bad slot m0 in pup_actions.tsv & deny-listed flags.tsv
            with open(
                os.path.join(patch_dir, "pup_actions.tsv"),
                "w",
                encoding="utf-8",
                newline="\n",
            ) as fh:
                fh.write(
                    f"{gmp.PUP_ACTIONS_HDR}\nwave\t*\t/CoolMod/PG_MG_Wave.PG_MG_Wave\tm0\t1.0\n"
                )
            with open(
                os.path.join(patch_dir, "flags.tsv"),
                "w",
                encoding="utf-8",
                newline="\n",
            ) as fh:
                fh.write("bad\n")
            errs = gmp.validate_patch_dir(patch_dir)
            self.assertTrue(any("m0" in e for e in errs))
            self.assertTrue(any("flags.tsv" in e for e in errs))


if __name__ == "__main__":
    unittest.main()
