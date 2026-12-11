#!/usr/bin/env python3
"""Unit tests for tools/gen_mod_patch.py."""

import os
import struct
import sys
import tempfile
import unittest
from unittest import mock

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(REPO, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import gen_mod_patch as gmp

LIVE_UTOC = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
    r"\Stalker2\Content\Paks\pakchunk20-Windows.utoc"
)


def _build_fstr(s: str) -> bytes:
    b = s.encode("utf-8") + b"\x00"
    return struct.pack("<i", len(b)) + b


def _utoc_header(
    hdr_sz: int,
    entry_cnt: int,
    blk_cnt: int,
    blk_sz: int,
    meth_cnt: int,
    meth_len: int,
    dir_sz: int,
    cont_flags: int = 9,
    seed_cnt: int = 0,
    without_hash_cnt: int = 0,
) -> bytearray:
    """Build a UE 5.5 FIoStoreTocHeader (Version=8, 144 bytes) with exact field offsets."""
    hdr = bytearray(hdr_sz)
    hdr[:16] = b"-==--==--==--==-"
    struct.pack_into(
        "<B3xIIIIIIIII",
        hdr,
        16,
        8,
        hdr_sz,
        entry_cnt,
        blk_cnt,
        blk_sz,
        meth_cnt,
        meth_len,
        0x40000,  # CompressionBlockSize (off 44)
        dir_sz,  # DirectoryIndexSize (off 48)
        1,  # PartitionCount (off 52)
    )
    hdr[80] = cont_flags
    struct.pack_into("<I", hdr, 84, seed_cnt)
    struct.pack_into("<I", hdr, 96, without_hash_cnt)
    return hdr


def _utoc_pad(
    entry_cnt: int,
    blk_cnt: int,
    blk_sz: int,
    meth_cnt: int,
    meth_len: int,
    seed_cnt: int,
    without_hash_cnt: int,
) -> bytes:
    return b"\x00" * (
        entry_cnt * 12
        + entry_cnt * 10
        + seed_cnt * 4
        + without_hash_cnt * 4
        + blk_cnt * blk_sz
        + meth_cnt * meth_len
    )


def _build_synthetic_utoc_v8(
    mount: str,
    files: list[tuple[str, str]],
    *,
    cont_flags: int = 9,
    seed_cnt: int = 0,
    without_hash_cnt: int = 0,
) -> bytes:
    """Build minimal UE 5.5 .utoc v8 with FIoDirectoryIndexResource."""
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
    hdr = _utoc_header(
        hdr_sz,
        entry_cnt,
        blk_cnt,
        blk_sz,
        meth_cnt,
        meth_len,
        len(dir_buf),
        cont_flags=cont_flags,
        seed_cnt=seed_cnt,
        without_hash_cnt=without_hash_cnt,
    )
    pad = _utoc_pad(
        entry_cnt, blk_cnt, blk_sz, meth_cnt, meth_len, seed_cnt, without_hash_cnt
    )
    return bytes(hdr) + pad + bytes(dir_buf)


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


def _write_patch(patch_dir: str, name: str, text: str) -> None:
    with open(os.path.join(patch_dir, name), "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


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

    def test_pup_actions_two_key_overlay(self):
        # pup_actions.tsv keys on (match, fam): a second family for the same montage is an insert, not an upsert
        self.assertEqual(gmp.schema_for("pup_actions.tsv"), ("keyed_tsv", 2, True))
        hdr = gmp.PUP_ACTIONS_HDR
        base = (
            f"{hdr}\n"
            "MG_down\tar\t/CoolMod/AS_tp_down_ar.AS_tp_down_ar\t\t0.0\tonce\tfull\n"
        )
        mod = (
            base
            + "MG_down\tpt\t/CoolMod/AS_tp_down_pt.AS_tp_down_pt\t\t0.0\tonce\tfull\n"
        )
        diff = gmp.diff_table_rows("pup_actions.tsv", base, mod)
        self.assertEqual(
            diff,
            f"{hdr}\nMG_down\tpt\t/CoolMod/AS_tp_down_pt.AS_tp_down_pt\t\t0.0\tonce\tfull\n",
        )
        # removing one family tombstones only that (match, fam) pair and keeps its sibling
        diff_drop = gmp.diff_table_rows("pup_actions.tsv", mod, base)
        self.assertEqual(diff_drop, f"{hdr}\n-MG_down\tpt\n")
        self.assertIsNone(gmp.diff_table_rows("pup_actions.tsv", mod, mod))
        # same (match, fam) with new columns upserts in place
        mod_upsert = (
            f"{hdr}\n"
            "MG_down\tar\t/CoolMod/AS_tp_down_ar_v2.AS_tp_down_ar_v2\t\t0.0\thold\tupper\n"
            "MG_down\tpt\t/CoolMod/AS_tp_down_pt.AS_tp_down_pt\t\t0.0\tonce\tfull\n"
        )
        self.assertEqual(
            gmp.diff_table_rows("pup_actions.tsv", mod, mod_upsert),
            f"{hdr}\nMG_down\tar\t/CoolMod/AS_tp_down_ar_v2.AS_tp_down_ar_v2\t\t0.0\thold\tupper\n",
        )

    def test_validate_patch_dir_pup_actions_two_key_tombstone(self):
        with tempfile.TemporaryDirectory() as td:
            _write_patch(
                td,
                "pup_actions.tsv",
                f"{gmp.PUP_ACTIONS_HDR}\n"
                "MG_down\tpt\t/CoolMod/AS_tp_down_pt.AS_tp_down_pt\t\t0.0\tonce\tfull\n"
                "-MG_down\tar\n",
            )
            self.assertEqual(gmp.validate_patch_dir(td), [])

            # a tombstone missing its fam column is rejected
            _write_patch(
                td,
                "pup_actions.tsv",
                f"{gmp.PUP_ACTIONS_HDR}\n-MG_down\n",
            )
            errs = gmp.validate_patch_dir(td)
            self.assertTrue(any("malformed tombstone" in e for e in errs), errs)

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
        hdr = _utoc_header(hdr_sz, n, 1, 12, 1, 32, len(dir_buf))
        raw = bytes(hdr) + _utoc_pad(n, 1, 12, 1, 32, 0, 0) + bytes(dir_buf)
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "deep.utoc")
            with open(p, "wb") as fh:
                fh.write(raw)
            _m, files = gmp.parse_utoc_directory(p)
            self.assertEqual(len(files), n)

    def test_utoc_directory_index_offset(self):
        # Directory index sits past seed and without-hash tables; index sizes > 256 KB must
        # not be confused with CompressionBlockSize (off 44 vs off 48).
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "big.utoc")
            with open(p, "wb") as fh:
                fh.write(
                    _build_synthetic_utoc_v8(
                        "../../../Stalker2/Mods/Big/Content/",
                        [("", "MWS_Big.uasset"), ("", "MG_Wave.uasset")],
                        seed_cnt=17,
                        without_hash_cnt=5,
                    )
                )
            mount, files = gmp.parse_utoc_directory(p)
            self.assertEqual(mount, "../../../Stalker2/Mods/Big/Content/")
            self.assertEqual(len(files), 2)

    def test_utoc_rejects_encrypted_and_signed(self):
        with tempfile.TemporaryDirectory() as td:
            for flags in (9 | 2, 9 | 4):
                p = os.path.join(td, f"mod_{flags}.utoc")
                with open(p, "wb") as fh:
                    fh.write(
                        _build_synthetic_utoc_v8(
                            "../../../Stalker2/Mods/Crypt/Content/",
                            [("", "MG_Crypt.uasset")],
                            cont_flags=flags,
                        )
                    )
                self.assertEqual(gmp.parse_utoc_directory(p), ("", []))

    def test_utoc_live_pakchunk20(self):
        if not os.path.isfile(LIVE_UTOC):
            self.skipTest("live pakchunk20-Windows.utoc not present")
        mount, files = gmp.parse_utoc_directory(LIVE_UTOC)
        self.assertEqual(mount, "../../../Stalker2/")
        self.assertGreater(len(files), 100000)
        self.assertTrue(all(f.startswith("../../../Stalker2/") for f in files[:200]))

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
            self.assertEqual(
                scaff["pup_actions.tsv"].split("\n")[0], gmp.PUP_ACTIONS_HDR
            )
            self.assertIn("# TODO: map 3P AS_tp_* clip", scaff["pup_actions.tsv"])

            patch_dir = os.path.join(td, "patch")
            os.makedirs(patch_dir)
            for fn, txt in scaff.items():
                _write_patch(patch_dir, fn, txt)
            self.assertEqual(gmp.validate_patch_dir(patch_dir), [])

    def test_scan_mod_assets_skips_subsystem_data_assets(self):
        utoc_files = [
            "../../../Stalker2/Mods/ZoneKit/Content/Autogenerated_1790168973_WorldSubsystemData.uasset",
            "../../../Stalker2/Mods/ZoneKit/Content/MWS_Data.uasset",
            "../../../Stalker2/Mods/ZoneKit/Content/ZoneKit_Settings_ModWorldSubsystemData.uasset",
            "../../../Stalker2/Mods/CoolMod/Content/MyMod_ModWorldSubsystem.uasset",
            "../../../Stalker2/Mods/CoolMod/Content/MWS_Custom.uasset",
            "../../../Stalker2/Mods/CoolMod/Content/BP_FooSubsystem.uasset",
        ]
        reg_names = [
            "ModWorldSubsystem",
            "Autogenerated_1790168973_WorldSubsystemData_C",
        ]
        assets = gmp.scan_mod_assets(utoc_files, reg_names)
        self.assertEqual(
            assets["subsystems"],
            ["BP_FooSubsystem_C", "MWS_Custom_C", "MyMod_ModWorldSubsystem_C"],
        )
        self.assertNotIn(
            "Autogenerated_1790168973_WorldSubsystemData_C", assets["subsystems"]
        )
        self.assertNotIn(
            "Autogenerated", gmp.build_scaffold_tables(assets)["mod_meta.tsv"]
        )

        # registry-only discovery drops data assets too; bare "*Subsystem_C" class names are NOT
        # emitted from AssetRegistry.bin (only ModWorldSubsystem/MWS_ names), to avoid engine noise
        assets_reg = gmp.scan_mod_assets(
            [], reg_names + ["MWS_Custom_C", "BP_FooSubsystem_C"]
        )
        self.assertEqual(assets_reg["subsystems"], ["MWS_Custom_C"])

    def test_scaffold_tables_v2_contract(self):
        assets = {
            "subsystems": [],
            "anim_actions": [
                "/CoolMod/AS_tp_wave_a.AS_tp_wave_a",
                "/CoolMod/MG_wave_a.MG_wave_a",
                "/CoolMod/PG_MG_fp_dialogue_applause.PG_MG_fp_dialogue_applause",
                "/CoolMod/AS_fp_lonely.AS_fp_lonely",
                "/CoolMod/AM_Special.AM_Special",
            ],
            "anim_wreload": [],
            "anim_wshot": [],
            "ai_classes": [],
        }
        txt = gmp.build_scaffold_tables(assets)["pup_actions.tsv"]
        lines = txt.rstrip("\n").split("\n")
        self.assertEqual(lines[0], "match\tfam\ttarget\tslot\tdur\tmode\tlayer")
        rows = [ln for ln in lines[1:] if not ln.startswith("#") and ln.strip()]
        # bare AS_* assets are never match rows
        self.assertFalse([ln for ln in rows if ln.startswith("AS_")])
        # the montage pairs with the mod's own 3P clip and leaves slot blank
        self.assertIn(
            "MG_wave_a\t*\t/CoolMod/AS_tp_wave_a.AS_tp_wave_a\t\t0.0\tonce\tfull",
            rows,
        )
        # montage without a 3P clip gets a TODO placeholder, never a *_fp_* target
        self.assertTrue(
            any("TODO" in ln and "PG_MG_fp_dialogue_applause" in ln for ln in lines)
        )
        self.assertFalse(any("fp_" in ln.split("\t")[2] for ln in rows))
        self.assertIn("AM_Special", txt)

    def test_validate_patch_dir_v2_and_legacy(self):
        with tempfile.TemporaryDirectory() as td:
            # legacy 5-col TSV stays valid
            _write_patch(
                td,
                "pup_actions.tsv",
                f"{gmp.PUP_ACTIONS_HDR_LEGACY}\n"
                "wave\t*\t/CoolMod/AS_tp_wave.AS_tp_wave\tx0\t1.0\n"
                "sit\t*\t/CoolMod/AS_tp_sit.AS_tp_sit\tyz\t0.0\n",
            )
            self.assertEqual(gmp.validate_patch_dir(td), [])

            # 7-col v2 TSV: hash slot, z-id, suppress rule, hold/upper
            _write_patch(
                td,
                "pup_actions.tsv",
                f"{gmp.PUP_ACTIONS_HDR}\n"
                "=wave\t*\t/CoolMod/AS_tp_wave.AS_tp_wave\t\t0.0\tonce\tupper\n"
                "=sit\t*\t/CoolMod/AS_tp_sit.AS_tp_sit\tz0abc\t0.0\thold\tfull\n"
                "=MG_weapon_up\t*\t-\t\t0.0\tonce\tfull\n",
            )
            self.assertEqual(gmp.validate_patch_dir(td), [])

            # 1P targets, invalid slots/mode/layer and 8 columns are rejected
            _write_patch(
                td,
                "pup_actions.tsv",
                f"{gmp.PUP_ACTIONS_HDR}\n"
                "wave\t*\t/Game/_STALKER2/Animations/Player/AS_fp_wave.AS_fp_wave\t\t0.0\n"
                "sit\t*\t/CoolMod/AS_tp_sit.AS_tp_sit\tm0\t0.0\n"
                "clap\t*\t/CoolMod/AS_tp_clap.AS_tp_clap\tz01\t0.0\tloop\tfull\n"
                "talk\t*\t/CoolMod/AS_tp_talk.AS_tp_talk\t\t0.0\tonce\tlower\textra\n",
            )
            errs = gmp.validate_patch_dir(td)
            self.assertTrue(any("1P target" in e for e in errs), errs)
            self.assertTrue(any("m0" in e for e in errs), errs)
            self.assertTrue(any("invalid mode" in e for e in errs), errs)
            self.assertTrue(any("invalid layer" in e for e in errs), errs)
            self.assertTrue(any("<=7 cols" in e for e in errs), errs)

    def test_pack_uses_zlib_compression(self):
        calls: list[list[str]] = []

        def fake_run(argv, **kw):
            calls.append(list(argv))
            return mock.Mock(returncode=0)

        with tempfile.TemporaryDirectory() as td:
            patch = os.path.join(td, "patch")
            os.makedirs(patch)
            _write_patch(patch, "mod_meta.tsv", "subsystem\tS_C\tworld\tauto\n")
            out = os.path.join(td, "out.pak")
            with mock.patch.object(gmp.subprocess, "run", fake_run):
                gmp.pack_patch_v11("repak.exe", patch, "CoolMod", out)
            pk = [c for c in calls if c[:2] == ["repak.exe", "pack"]]
            self.assertEqual(len(pk), 1)
            self.assertIn("--version", pk[0])
            self.assertEqual(pk[0][pk[0].index("--version") + 1], "V11")
            self.assertIn("--compression", pk[0])
            self.assertEqual(pk[0][pk[0].index("--compression") + 1], "Zlib")

    def test_in_place_repack_uses_zlib_compression(self):
        calls: list[list[str]] = []

        def fake_run(argv, **kw):
            calls.append(list(argv))
            return mock.Mock(returncode=0)

        with tempfile.TemporaryDirectory() as td:
            mod_pak = os.path.join(td, "CoolMod.pak")
            _write_patch(td, "CoolMod.pak", "")
            out_dir = os.path.join(td, "patch")
            argv = [
                "--mod-pak",
                mod_pak,
                "--mod-name",
                "CoolMod",
                "--out-dir",
                out_dir,
                "--in-place",
                "--repak",
                mod_pak,
            ]
            with (
                mock.patch.object(gmp.subprocess, "run", fake_run),
                mock.patch.object(
                    gmp, "_unpack_pak_assets", return_value=([], [], False)
                ),
                mock.patch.object(gmp, "build_scaffold_tables", return_value={}),
                mock.patch.object(gmp, "validate_patch_dir", return_value=[]),
            ):
                self.assertEqual(gmp.main(argv), 0)
            pk = [c for c in calls if len(c) > 1 and c[1] == "pack"]
            self.assertEqual(len(pk), 1)
            self.assertEqual(pk[0][pk[0].index("--version") + 1], "V11")
            self.assertEqual(pk[0][pk[0].index("--compression") + 1], "Zlib")


if __name__ == "__main__":
    unittest.main()
