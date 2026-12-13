"""Unit tests for tools/mod_overlay.py AST merger, subtable layout, and UE5 pak precedence."""

import collections
import contextlib
import hashlib
import io
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from unittest import mock

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(REPO, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)
TESTS = os.path.join(REPO, "tests")
if TESTS not in sys.path:
    sys.path.insert(0, TESTS)

import bundle_support as bs
import check_ci_data as cci
import gen_b164
import gen_equip
import gen_loot_sids
import gen_pak
import mod_overlay as mo
import refresh_gamedata as rg
import run_clang_tidy as rct
import s2cfg
import stage_dist as sd
import symbolize as sz
import sync_modpack as sm
import test_build as tb


class TestModOverlayAST(unittest.TestCase):
    def test_inline_comments_preserve_ue_paths(self):
        self.assertEqual(
            mo.strip_inline_comment(
                "Icon = Texture2D'/Game/UI/Icon.Icon' // trailing comment"
            ),
            "Icon = Texture2D'/Game/UI/Icon.Icon'",
        )
        self.assertEqual(
            mo.strip_inline_comment('Url = "https://example.com/a//b" // real comment'),
            'Url = "https://example.com/a//b"',
        )
        self.assertEqual(mo.strip_inline_comment("   // full comment"), "")

    SPLIT_TEXT = (
        "Alpha : struct.begin {refkey=[0]}\n"
        "   Note = text struct.begin and struct.end inside a value\n"
        "   Inner : struct.begin\n"
        "      [0] : struct.begin\n"
        "         A = 1\n"
        "      struct.end\n"
        "   struct.end\n"
        "struct.endBeta : struct.begin\n"
        "   B = 2\n"
        "struct.end\n"
        "struct.end\n"
        "Loose = 1\n"
        "  Alpha : struct.begin\n"
        "   C = 3\n"
        "struct.end\n"
        "Tail : struct.begin\n"
        "   D = 4\n"
    )

    def test_block_splitter_finds_the_full_parsers_blocks(self):
        with contextlib.redirect_stderr(io.StringIO()):
            roots = mo.parse_cfg_text(self.SPLIT_TEXT, warn=False)
            spans = mo.split_top_blocks(self.SPLIT_TEXT, warn=False)
        self.assertEqual([n for n, _ in roots], ["Alpha", "Beta", "Alpha"])
        self.assertEqual([n for n, _, _ in spans], [n for n, _ in roots])
        for (_, node), (_, a, b) in zip(roots, spans, strict=True):
            (piece,) = mo.parse_cfg_text(self.SPLIT_TEXT[a:b], warn=False)
            self.assertEqual(mo.render_struct(piece[1]), mo.render_struct(node))

    def test_block_splitter_leaves_comments_wildcards_and_removals_to_the_parser(self):
        for extra in (
            "   X = 1 // note\n",
            "   [*] = 5\n",
            "   Y : removenode\n",
            "   Z = 1\r",
        ):
            text = "A : struct.begin\n" + extra + "struct.end\n"
            self.assertIsNone(mo.split_top_blocks(text, warn=False), extra)

    def test_lazy_store_writes_untouched_blocks_verbatim_and_patched_ones_rendered(
        self,
    ):
        with tempfile.TemporaryDirectory() as td:
            gd = os.path.join(td, "GameData")
            os.makedirs(gd)
            with open(os.path.join(gd, "TradePrototypes.cfg"), "w") as fh:
                fh.write(
                    "Keep : struct.begin\n"
                    "   Odd   =   spacing kept\n"
                    "struct.end\n"
                    "Patch : struct.begin\n"
                    "   Price = 10\n"
                    "struct.end\n"
                )
            db = mo.load_subtables(gd, ["TradePrototypes"])
            store = db["TradePrototypes"]
            self.assertIsInstance(store.get("Patch"), mo.CfgStruct)
            store["Patch"].items["Price"] = "20"
            out = os.path.join(td, "out")
            mo.write_subtable(out, "TradePrototypes", store)
            with open(os.path.join(out, "TradePrototypes.cfg")) as fh:
                written = fh.read()
        self.assertIn(
            "Keep : struct.begin\n   Odd   =   spacing kept\nstruct.end", written
        )
        self.assertIn("Patch : struct.begin\n   Price = 20\nstruct.end", written)
        self.assertNotIn("Price = 10", written)

    def test_nested_bpatch_and_plain_child_merge(self):
        base_txt = """
GunM16_ST : struct.begin
   Damage = 10
   WeaponParams : struct.begin
      FireRate = 600
      Nested : struct.begin
         A = 1
         B = 2
      struct.end
   struct.end
struct.end
"""
        patch_txt = """
GunM16_ST : struct.begin {bpatch}
   WeaponParams : struct.begin
      Nested : struct.begin {bpatch}
         B = 99
         C = 3
      struct.end
   struct.end
struct.end
"""
        _, base = mo.parse_cfg_text(base_txt)[0]
        _, patch = mo.parse_cfg_text(patch_txt)[0]
        stats = collections.Counter()
        mo.apply_bpatch(base, patch, stats)
        self.assertEqual(base.items["Damage"], "10")
        wp = base.items["WeaponParams"]
        self.assertEqual(wp.items["FireRate"], "600")
        nested = wp.items["Nested"]
        self.assertEqual(nested.items["A"], "1")
        self.assertEqual(nested.items["B"], "99")
        self.assertEqual(nested.items["C"], "3")

    def test_bskipref_replaces_wholesale(self):
        base_txt = """
Gen1 : struct.begin
   Items : struct.begin
      [0] : struct.begin
         SID = OldItem
      struct.end
      [1] : struct.begin
         SID = OldItem2
      struct.end
   struct.end
struct.end
"""
        patch_txt = """
Gen1 : struct.begin {bpatch}
   Items : struct.begin {bskipref}
      [0] : struct.begin
         SID = NewOnly
      struct.end
   struct.end
struct.end
"""
        _, base = mo.parse_cfg_text(base_txt)[0]
        _, patch = mo.parse_cfg_text(patch_txt)[0]
        stats = collections.Counter()
        mo.apply_bpatch(base, patch, stats)
        self.assertEqual(list(base.items["Items"].items.keys()), ["[0]"])
        self.assertEqual(base.items["Items"].items["[0]"].items["SID"], "NewOnly")
        self.assertEqual(stats["bskipref_replace"], 1)

    def test_removenode_sparse_keys_and_wildcard_append(self):
        base_txt = """
Stash1 : struct.begin
   Items : struct.begin
      [0] : struct.begin
         SID = A
      struct.end
      [1] : struct.begin
         SID = B
      struct.end
      [5] : struct.begin
         SID = C
      struct.end
   struct.end
   OldField = yes
struct.end
"""
        patch_txt = """
Stash1 : struct.begin {bpatch}
   OldField = removenode
   Items : struct.begin {bpatch}
      [1] : removenode
      [*] : struct.begin
         SID = D
      struct.end
      [*] : struct.begin
         SID = E
      struct.end
   struct.end
struct.end
"""
        _, base = mo.parse_cfg_text(base_txt)[0]
        _, patch = mo.parse_cfg_text(patch_txt)[0]
        stats = collections.Counter()
        mo.apply_bpatch(base, patch, stats)
        self.assertNotIn("OldField", base.items)
        items = base.items["Items"].items
        # Sparse key lookup preserved ([0], [5]), [*] appended at max+1 = [6], [7]
        self.assertEqual(list(items.keys()), ["[0]", "[5]", "[6]", "[7]"])
        self.assertEqual(items["[6]"].items["SID"], "D")
        self.assertEqual(items["[7]"].items["SID"], "E")
        self.assertEqual(stats["removenode"], 2)
        self.assertEqual(stats["wildcard_append"], 2)

    def test_wildcard_normalization_in_new_non_bpatch_struct(self):
        new_txt = """
NewItem : struct.begin
   Tags : struct.begin
      [*] = TagA
      [*] = TagB
   struct.end
   Sub : struct.begin
      [*] : struct.begin
         X = 1
      struct.end
   struct.end
struct.end
"""
        _, node = mo.parse_cfg_text(new_txt)[0]
        resolved = mo.resolve_refkey_scoped(node, "ItemPrototypes", {})
        rendered = "\n".join(mo.render_struct(resolved, 0))
        self.assertNotIn("[*#", rendered)
        self.assertIn("[0] = TagA", rendered)
        self.assertIn("[1] = TagB", rendered)
        self.assertIn("[0] : struct.begin", rendered)
        # Verify s2cfg parses rendered output cleanly
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "ItemPrototypes.cfg")
            with open(p, "w", encoding="utf-8") as fh:
                fh.write(rendered + "\n")
            parsed = s2cfg.load_cfg([p])
            self.assertIn("NewItem", parsed)
            self.assertEqual(parsed["NewItem"]["Tags"]["[0]"], "TagA")
            self.assertEqual(parsed["NewItem"]["Tags"]["[1]"], "TagB")

    def test_bpatch_refkey_template_chain(self):
        base_txt = """
GunA : struct.begin
   Weight = 3.0
   Cost = 1000
   Durability = 100
struct.end
"""
        mod_txt = """
MyPatchTpl : struct.begin {bpatch}
   Weight = 2.0
   Cost = 500
struct.end
GunA : struct.begin {bpatch; refkey=MyPatchTpl}
   Cost = 750
struct.end
"""
        _, base = mo.parse_cfg_text(base_txt)[0]
        roots = mo.parse_cfg_text(mod_txt)
        tpls = {"ItemPrototypes": {n: node for n, node in roots}}
        stats = collections.Counter()
        mo.apply_bpatch_with_templates(base, roots[1][1], "ItemPrototypes", tpls, stats)
        self.assertEqual(base.items["Weight"], "2.0")
        self.assertEqual(base.items["Cost"], "750")
        self.assertEqual(base.items["Durability"], "100")

    def test_scoped_refkey_prevents_global_zero_collision(self):
        gvar_zero = mo.parse_cfg_text(
            "[0] : struct.begin\n   GVarOnly = 1\nstruct.end\n"
        )[0][1]
        item_zero = mo.parse_cfg_text(
            "[0] : struct.begin\n   Type = EItemType::Consumable\nstruct.end\n"
        )[0][1]
        db = {
            "GlobalVariablePrototypes": collections.OrderedDict([("[0]", gvar_zero)]),
            "ItemPrototypes": collections.OrderedDict([("[0]", item_zero)]),
        }
        mod_item = mo.parse_cfg_text(
            "ModMedkit : struct.begin {refurl=@BaseGame/ItemPrototypes.cfg; refkey=[0]}\n   SID = ModMedkit\nstruct.end\n"
        )[0][1]
        resolved = mo.resolve_refkey_scoped(mod_item, "ItemPrototypes", db)
        self.assertEqual(resolved.items.get("Type"), "EItemType::Consumable")
        self.assertNotIn("GVarOnly", resolved.items)

    def test_refkey_preserved_and_non_bpatch_child_merges(self):
        parent_txt = """
GunM16_ST : struct.begin {refkey=TemplateRifle}
   Type = EItemType::Weapon
   MeshPrototypeSID = Mesh_M16
   Stats : struct.begin
      Weight = 3.2
      Noise = 1.0
   struct.end
   Slots : struct.begin
      [0] = ScopeA
      [1] = MagA
   struct.end
struct.end
"""
        child_txt = """
Mod_M16_Custom : struct.begin {refurl=@BaseGame/ItemPrototypes.cfg; refkey=GunM16_ST}
   SID = Mod_M16_Custom
   Stats : struct.begin
      Weight = 2.8
   struct.end
   Slots : struct.begin {bskipref}
      [0] = ScopeB
   struct.end
struct.end
"""
        _, parent = mo.parse_cfg_text(parent_txt)[0]
        _, child = mo.parse_cfg_text(child_txt)[0]
        db = {"ItemPrototypes": collections.OrderedDict([("GunM16_ST", parent)])}
        resolved = mo.resolve_refkey_scoped(child, "ItemPrototypes", db)
        # refkey MUST be preserved so gen_weapons_main sees len(chain) >= 2 (no SK_* mesh hijack!)
        self.assertEqual(resolved.meta.get("refkey"), "GunM16_ST")
        # Same-group @BaseGame/ItemPrototypes.cfg refurl normalized to None
        self.assertIsNone(resolved.meta.get("refurl"))
        # Inherited child struct without bskipref MUST merge (Noise kept, Weight overridden)
        self.assertEqual(resolved.items["Stats"].items["Weight"], "2.8")
        self.assertEqual(resolved.items["Stats"].items["Noise"], "1.0")
        # Child struct WITH bskipref MUST replace wholesale
        self.assertEqual(list(resolved.items["Slots"].items.keys()), ["[0]"])
        self.assertEqual(resolved.items["Slots"].items["[0]"], "ScopeB")

    def test_subtable_classification_and_layout_preservation(self):
        self.assertEqual(
            mo.classify_subtable(
                "Stalker2/Content/GameLite/GameData/WeaponData/WeaponGeneralSetupPrototypes/Mod.cfg"
            ),
            "WeaponData/WeaponGeneralSetupPrototypes",
        )
        self.assertEqual(
            mo.classify_subtable(
                "Stalker2/Content/GameLite/GameData/WeaponData/CharacterWeaponSettingsPrototypes.cfg_patch_1"
            ),
            "WeaponData/CharacterWeaponSettingsPrototypes",
        )
        self.assertEqual(
            mo.classify_subtable(
                "Stalker2/Content/GameLite/GameData/ItemPrototypes/QuestItemPrototypes.cfg"
            ),
            "ItemPrototypes/QuestItemPrototypes",
        )
        self.assertEqual(
            mo.classify_subtable(
                "Stalker2/Mods/Backpacks/Content/GameLite/ModGameData/Backpacks/ItemPrototypes/BP.cfg"
            ),
            "ItemPrototypes",
        )

        with tempfile.TemporaryDirectory() as td:
            # Simulate split GameData with ItemPrototypes/QuestItemPrototypes.cfg and WeaponData/*
            os.makedirs(os.path.join(td, "ItemPrototypes"), exist_ok=True)
            os.makedirs(
                os.path.join(td, "WeaponData", "WeaponGeneralSetupPrototypes"),
                exist_ok=True,
            )
            with open(
                os.path.join(td, "ItemPrototypes", "QuestItemPrototypes.cfg"),
                "w",
                encoding="utf-8",
            ) as fh:
                fh.write("QItem1 : struct.begin\n   IsQuestItem = true\nstruct.end\n")
            with open(
                os.path.join(td, "ItemPrototypes", "Consumable.cfg"),
                "w",
                encoding="utf-8",
            ) as fh:
                fh.write(
                    "Medkit : struct.begin\n   Type = EItemType::Consumable\nstruct.end\n"
                )

            _, item_node = mo.parse_cfg_text(
                "Medkit : struct.begin\n   Type = EItemType::Consumable\nstruct.end\n"
            )[0]
            _, wgs_node = mo.parse_cfg_text(
                "Wgs1 : struct.begin\n   MaxAmmo = 30\nstruct.end\n"
            )[0]
            _, cws_node = mo.parse_cfg_text(
                "Cws1 : struct.begin\n   BaseDamage = 25\nstruct.end\n"
            )[0]

            mo.write_subtable(
                td, "ItemPrototypes", collections.OrderedDict([("Medkit", item_node)])
            )
            mo.write_subtable(
                td,
                "WeaponData/WeaponGeneralSetupPrototypes",
                collections.OrderedDict([("Wgs1", wgs_node)]),
            )
            mo.write_subtable(
                td,
                "WeaponData/CharacterWeaponSettingsPrototypes",
                collections.OrderedDict([("Cws1", cws_node)]),
            )

            # QuestItemPrototypes.cfg MUST still exist separately and NOT be merged into ItemPrototypes.cfg
            self.assertTrue(
                os.path.isfile(
                    os.path.join(td, "ItemPrototypes", "QuestItemPrototypes.cfg")
                )
            )
            self.assertFalse(
                os.path.isfile(os.path.join(td, "ItemPrototypes", "Consumable.cfg"))
            )
            with open(os.path.join(td, "ItemPrototypes.cfg"), encoding="utf-8") as fh:
                ip_txt = fh.read()
            self.assertIn("Medkit", ip_txt)
            self.assertNotIn("QItem1", ip_txt)
            # Both WeaponData subtables MUST exist distinctly under WeaponData/
            self.assertTrue(
                os.path.isfile(
                    os.path.join(td, "WeaponData", "WeaponGeneralSetupPrototypes.cfg")
                )
            )
            self.assertTrue(
                os.path.isfile(
                    os.path.join(
                        td, "WeaponData", "CharacterWeaponSettingsPrototypes.cfg"
                    )
                )
            )

    def test_cfg_patch_discovery_and_ue_pak_order(self):
        self.assertTrue(mo.is_cfg_filename("Weapon.cfg"))
        self.assertTrue(mo.is_cfg_filename("Weapon.cfg_patch"))
        self.assertTrue(mo.is_cfg_filename("Weapon.cfg_patch_su"))
        self.assertFalse(mo.is_cfg_filename("Weapon.cfg.bin"))

        paks = [
            "a_mod_P.pak",
            "z_base_NC.pak",
            "m_base_OC.pak",
            "b_mod_P.pak",
            "0_plain.pak",
        ]
        ordered = sorted(paks, key=mo.pak_sort_key)
        # Non-_P paks first (alphabetical), then _P paks (alphabetical)
        self.assertEqual(
            ordered,
            [
                "0_plain.pak",
                "m_base_OC.pak",
                "z_base_NC.pak",
                "a_mod_P.pak",
                "b_mod_P.pak",
            ],
        )


class TestZeroCompilerModpackTooling(unittest.TestCase):
    def test_xxh64_canonical_vectors(self):
        self.assertEqual(f"{rg.xxh64(b'', 0):016X}", "EF46DB3751D8E999")
        self.assertEqual(f"{rg.xxh64(b'abc', 0):016X}", "44BC2CF5AD770999")
        self.assertEqual(
            f"{rg.xxh64(b'a.pak|123\nb/c.pak|456\n', 0):016X}", "D0EDAC1A4ED60B14"
        )
        # Multi-stripe (>32 bytes) official xxHash64 sanity buffer vectors
        buf = bytearray(101)
        bg = 2654435761
        for i in range(101):
            buf[i] = (bg >> 24) & 0xFF
            bg = (bg * bg) & 0xFFFFFFFF
        self.assertEqual(f"{rg.xxh64(bytes(buf[:14]), 0):016X}", "CFFA8DB881BC3A3D")
        self.assertEqual(f"{rg.xxh64(bytes(buf[:101]), 0):016X}", "0EAB543384F878AD")

    def test_compute_pak_sig_sorting_case_nested_and_exclusions(self):
        with tempfile.TemporaryDirectory() as td:
            # Empty dir -> ("vanilla", 0)
            self.assertEqual(rg.compute_pak_sig(td), ("vanilla", 0))
            self.assertEqual(
                rg.compute_pak_sig(os.path.join(td, "missing")), ("vanilla", 0)
            )

            # Only NOLA paks -> still ("vanilla", 0)
            with open(os.path.join(td, "zzzzzz_Nola_P.pak"), "wb") as fh:
                fh.write(b"x" * 999)
            with open(os.path.join(td, "zzzzzz9_nola_test.pak"), "wb") as fh:
                fh.write(b"y" * 500)
            os.makedirs(os.path.join(td, "SubDir"), exist_ok=True)
            with open(os.path.join(td, "SubDir", "ZZZZZZ_Extra_NOLA.PAK"), "wb") as fh:
                fh.write(b"z" * 100)
            # Non-.pak file ignored
            with open(os.path.join(td, "readme.txt"), "wb") as fh:
                fh.write(b"hello")
            self.assertEqual(rg.compute_pak_sig(td), ("vanilla", 0))

            # Add two third-party paks with mixed case and nested subdir matching exact vector
            with open(os.path.join(td, "A.PAK"), "wb") as fh:
                fh.write(b"a" * 123)
            os.makedirs(os.path.join(td, "B"), exist_ok=True)
            with open(os.path.join(td, "B", "C.Pak"), "wb") as fh:
                fh.write(b"b" * 456)

            sig, count = rg.compute_pak_sig(td)
            self.assertEqual(count, 2)
            self.assertEqual(sig, "AA89F9F9044C8763")

            # Identical path & size with different bytes MUST produce a different pak_sig
            with open(os.path.join(td, "A.PAK"), "wb") as fh:
                fh.write(b"x" * 123)
            sig2, count2 = rg.compute_pak_sig(td)
            self.assertEqual(count2, 2)
            self.assertNotEqual(sig2, sig)

    def test_diff_only_overlay_filtering_and_denylist(self):
        with tempfile.TemporaryDirectory() as td:
            vanilla = os.path.join(td, "vanilla")
            staged = os.path.join(td, "staged")
            overlay = os.path.join(td, "overlay")
            os.makedirs(vanilla)
            os.makedirs(staged)
            os.makedirs(overlay)

            # Seed stale file and pack_manifest.txt in overlay
            with open(
                os.path.join(overlay, "stale_old.tsv"),
                "w",
                encoding="utf-8",
                newline="\n",
            ) as fh:
                fh.write("stale\n")
            with open(
                os.path.join(overlay, "pack_manifest.txt"),
                "w",
                encoding="utf-8",
                newline="\n",
            ) as fh:
                fh.write("pak_sig=OLD\n")

            # Vanilla files (CRLF on one to test LF normalization)
            with open(os.path.join(vanilla, "same.tsv"), "wb") as fh:
                fh.write(b"k\tv\r\na\t1\r\n")
            with open(os.path.join(vanilla, "changed.tsv"), "wb") as fh:
                fh.write(b"k\tv\na\t1\n")
            for denied in (
                "flags.tsv",
                "mc_tags.tsv",
                "nola_runtime.tsv",
                "s2x_data.rc",
            ):
                with open(os.path.join(vanilla, denied), "wb") as fh:
                    fh.write(b"old\n")

            # Staged files
            with open(os.path.join(staged, "same.tsv"), "wb") as fh:
                fh.write(b"k\tv\na\t1\n")  # identical after LF normalization
            with open(os.path.join(staged, "changed.tsv"), "wb") as fh:
                fh.write(b"k\tv\r\na\t2\r\n")  # modified
            with open(os.path.join(staged, "s2u_b164.tsv"), "wb") as fh:
                fh.write(
                    b"add\tNodeA\nrem\tNodeB\t" + b"1" * 32 + b"\n"
                )  # new file not in vanilla
            for denied in (
                "flags.tsv",
                "mc_tags.tsv",
                "nola_runtime.tsv",
                "s2x_data.rc",
            ):
                with open(os.path.join(staged, denied), "wb") as fh:
                    fh.write(b"MODIFIED_SHOULD_NEVER_COPY\n")

            res = rg.write_overlay_diff(staged, vanilla, overlay, diff_only=True)
            self.assertEqual(res["written"], ["changed.tsv", "s2u_b164.tsv"])
            self.assertEqual(res["unchanged"], ["same.tsv"])
            self.assertEqual(
                sorted(res["denied"]),
                ["flags.tsv", "mc_tags.tsv", "nola_runtime.tsv", "s2x_data.rc"],
            )

            self.assertFalse(os.path.exists(os.path.join(overlay, "same.tsv")))
            self.assertFalse(os.path.exists(os.path.join(overlay, "stale_old.tsv")))
            self.assertTrue(os.path.isfile(os.path.join(overlay, "pack_manifest.txt")))
            for denied in (
                "flags.tsv",
                "mc_tags.tsv",
                "nola_runtime.tsv",
                "s2x_data.rc",
            ):
                self.assertFalse(os.path.exists(os.path.join(overlay, denied)))
            # Output written with normalized LF endings
            with open(os.path.join(overlay, "changed.tsv"), "rb") as fh:
                self.assertEqual(fh.read(), b"k\tv\na\t2\n")

    def test_overlay_diff_replaces_regenerated_ability_tables(self):
        with tempfile.TemporaryDirectory() as td:
            staged = os.path.join(td, "staged")
            vanilla = os.path.join(td, "vanilla")
            overlay = os.path.join(td, "overlay")
            os.makedirs(staged)
            os.makedirs(vanilla)
            table = "k1\tk2\tk3\tt\tv\nssummon\tsFaustSummon\tsab\ts\tA\n"
            for name in ("nat_abilities.tsv", "nat_classes.tsv", "other.tsv"):
                with open(os.path.join(staged, name), "wb") as fh:
                    fh.write(table.encode().replace(b"A\n", b"B\n"))
                with open(os.path.join(vanilla, name), "wb") as fh:
                    fh.write(table.encode())
            res = rg.write_overlay_diff(staged, vanilla, overlay, diff_only=True)
            self.assertEqual(
                sorted(res["written"]),
                ["nat_abilities.tsv", "nat_classes.tsv", "other.tsv"],
            )
            for name in ("nat_abilities.tsv", "nat_classes.tsv"):
                with open(os.path.join(overlay, name), "rb") as fh:
                    self.assertEqual(
                        fh.read(),
                        b"#replace\n" + table.encode().replace(b"A\n", b"B\n"),
                    )
            with open(os.path.join(overlay, "other.tsv"), "rb") as fh:
                self.assertFalse(fh.read().startswith(b"#replace"))

    def test_gen_b164_tsv_format(self):
        tsv = gen_b164.render_tsv(
            ["NodeAddA", "NodeAddB"],
            [("NodeRem1", "A" * 32), ("NodeRem2", "B" * 32)],
        )
        self.assertEqual(
            tsv,
            "add\tNodeAddA\nadd\tNodeAddB\n"
            f"rem\tNodeRem1\t{'A' * 32}\n"
            f"rem\tNodeRem2\t{'B' * 32}\n",
        )
        self.assertNotIn("\r", tsv)

    def test_gen_pak_mod_quests_file_and_mod_data_dir(self):
        with tempfile.TemporaryDirectory() as td:
            qf1 = os.path.join(td, "extra.txt")
            with open(qf1, "w", encoding="utf-8") as fh:
                fh.write(
                    "# comment line\n\n  CustomQuest_A  \nCustomQuest_B # inline note\n"
                )
            mod_data = os.path.join(td, "mod_data")
            os.makedirs(os.path.join(mod_data, "story_mod_1"))
            os.makedirs(os.path.join(mod_data, "weapon_mod_only"))
            with open(
                os.path.join(mod_data, "story_mod_1", "mod_quests.txt"),
                "w",
                encoding="utf-8",
            ) as fh:
                fh.write("ModStory_01\n# ignored\nModStory_02\n")

            sids = gen_pak.load_mod_quests(
                mod_quests_arg="CliQuest_1",
                mod_quests_files=[qf1],
                mod_data_dir=mod_data,
            )
            self.assertEqual(
                sids,
                {
                    "CliQuest_1",
                    "CustomQuest_A",
                    "CustomQuest_B",
                    "ModStory_01",
                    "ModStory_02",
                },
            )

    def test_sync_modpack_conditional_quest_pak_decision(self):
        with tempfile.TemporaryDirectory() as td:
            game_dir = os.path.join(td, "Stalker2")
            mods_dir = os.path.join(game_dir, "Content", "Paks", "~mods")
            mod_dir = os.path.join(
                game_dir, "Binaries", "Win64", "ue4ss", "Mods", "NolaNative"
            )
            os.makedirs(mods_dir)
            os.makedirs(mod_dir)

            # 1. Vanilla (no paks) exits cleanly without invoking refresh_gamedata or gen_pak
            calls = []

            def fake_runner(cmd, cwd):
                calls.append(cmd)
                if "--delta-out" in cmd:
                    with open(cmd[cmd.index("--delta-out") + 1], "wb") as fh:
                        fh.write(b"DELTA")
                return (
                    0,
                    "subtables_touched=ItemPrototypes\nchanged_tables=loot_sids.tsv\n",
                )

            res_v = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=fake_runner,
                list_pak_fn=lambda p: [],
            )
            self.assertEqual(res_v["pak_sig"], "vanilla")
            self.assertEqual(calls, [])

            # 2. Non-quest mod (ItemPrototypes only): runs refresh_gamedata, SKIPS gen_pak.py
            nonquest_pak = os.path.join(mods_dir, "weapons_pack_P.pak")
            with open(nonquest_pak, "wb") as fh:
                fh.write(b"w" * 1024)
            # Pre-create stock zzzzzz_Nola_P.pak to confirm it is untouched
            stock_nola = os.path.join(mods_dir, "zzzzzz_Nola_P.pak")
            with open(stock_nola, "wb") as fh:
                fh.write(b"STOCK_NOLA")

            calls.clear()
            res_nq = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=fake_runner,
                list_pak_fn=lambda p: [
                    "Stalker2/Content/GameLite/GameData/ItemPrototypes/Weapons.cfg"
                ],
            )
            self.assertFalse(res_nq["quest_pak_rebuilt"])
            self.assertEqual(len(calls), 1)
            self.assertIn("refresh_gamedata.py", os.path.basename(calls[0][2]))
            self.assertTrue(
                os.path.isfile(os.path.join(res_nq["overlay_out"], "pack_manifest.txt"))
            )
            with open(stock_nola, "rb") as fh:
                self.assertEqual(fh.read(), b"STOCK_NOLA")

            # 3. QuestNodePrototypes override in mod pak: triggers gen_pak.py
            calls.clear()
            res_q = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=fake_runner,
                list_pak_fn=lambda p: [
                    "Stalker2/Content/GameLite/GameData/QuestNodePrototypes/E01_MQ01.cfg"
                ],
                read_pak_file_fn=lambda p, e: "x",
            )
            self.assertTrue(res_q["quest_pak_rebuilt"])
            self.assertEqual(len(calls), 2)
            self.assertIn("refresh_gamedata.py", os.path.basename(calls[0][2]))
            self.assertIn("gen_pak.py", os.path.basename(calls[1][2]))
            self.assertIn("--delta-out", calls[1])
            self.assertNotIn("--out", calls[1])
            self.assertTrue(res_q["quest_input_sha16"])

            # 4. mod_quests.txt under <mod_dir>/mod_data/<mod>/ triggers gen_pak.py with --mod-data-dir
            os.makedirs(
                os.path.join(mod_dir, "mod_data", "my_story_mod"), exist_ok=True
            )
            with open(
                os.path.join(mod_dir, "mod_data", "my_story_mod", "mod_quests.txt"),
                "w",
                encoding="utf-8",
            ) as fh:
                fh.write("MyStoryQuest_01\n")

            calls.clear()
            res_mq = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=fake_runner,
                list_pak_fn=lambda p: [
                    "Stalker2/Content/GameLite/GameData/ItemPrototypes/Weapons.cfg"
                ],
                read_pak_file_fn=lambda p, e: "x",
            )
            self.assertTrue(res_mq["quest_pak_rebuilt"])
            self.assertEqual(len(calls), 2)
            self.assertIn("--mod-data-dir", calls[1])

            # 5. --clean-stale removes old 16-hex sig dirs while keeping current sig
            stale_dir = os.path.join(mod_dir, "pack_data", "0123456789ABCDEF")
            os.makedirs(stale_dir, exist_ok=True)
            with open(
                os.path.join(stale_dir, "pack_manifest.txt"), "w", encoding="utf-8"
            ) as fh:
                fh.write("pak_sig=0123456789ABCDEF\n")
            res_clean = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                clean_stale=True,
                dry_run=False,
                runner=fake_runner,
                list_pak_fn=lambda p: [],
            )
            self.assertEqual(res_clean["stale_removed"], ["0123456789ABCDEF"])
            self.assertFalse(os.path.exists(stale_dir))
            self.assertTrue(os.path.isdir(res_clean["overlay_out"]))


class TestS2CfgAndDLCParity(unittest.TestCase):
    def test_strip_comment_preserves_unquoted_scheme_and_strips_comments(self):
        self.assertEqual(
            s2cfg.strip_comment("http://example.com/path // trailing comment"),
            "http://example.com/path",
        )
        self.assertEqual(
            s2cfg.strip_comment("https://example.com/a/b"),
            "https://example.com/a/b",
        )
        self.assertEqual(
            s2cfg.strip_comment("custom://foo/bar // inline note"),
            "custom://foo/bar",
        )
        self.assertEqual(
            s2cfg.strip_comment("Texture2D'/Game/UI/Icon.Icon' // trailing"),
            "Texture2D'/Game/UI/Icon.Icon'",
        )
        self.assertEqual(
            s2cfg.strip_comment('"https://example.com/a//b" // real comment'),
            '"https://example.com/a//b"',
        )
        self.assertEqual(s2cfg.strip_comment("  // full line comment"), "")
        self.assertEqual(s2cfg.strip_comment("123 // numeric comment"), "123")

    def test_parse_attrs_preserves_bare_flags(self):
        self.assertEqual(s2cfg.parse_attrs("bpatch"), {"bpatch": True})
        self.assertEqual(s2cfg.parse_attrs("bskipref"), {"bskipref": True})
        self.assertEqual(
            s2cfg.parse_attrs(
                "bpatch; bskipref; refurl=../ItemPrototypes.cfg; refkey=BaseItem"
            ),
            {
                "bpatch": True,
                "bskipref": True,
                "refurl": "../ItemPrototypes.cfg",
                "refkey": "BaseItem",
            },
        )
        self.assertEqual(s2cfg.parse_attrs(" ; bskipref ; "), {"bskipref": True})
        self.assertEqual(s2cfg.parse_attrs(None), {})

    def test_resolve_merged_honors_bskipref_on_substructs_and_root(self):
        cfg_txt = """
BaseItem : struct.begin
   KeepMe = 10
   Items : struct.begin
      [0] : struct.begin
         SID = OldA
      struct.end
      [1] : struct.begin
         SID = OldB
      struct.end
   struct.end
   Nested : struct.begin
      Outer = 1
      Inner : struct.begin
         X = 10
         Y = 20
      struct.end
   struct.end
struct.end
ChildItem : struct.begin {refkey=BaseItem}
   Items : struct.begin {bskipref}
      [0] : struct.begin
         SID = NewOnly
      struct.end
   struct.end
   Nested : struct.begin
      Inner : struct.begin {bskipref}
         X = 99
      struct.end
   struct.end
struct.end
EmptySkipChild : struct.begin {refkey=BaseItem}
   Items : struct.begin {bskipref}
   struct.end
struct.end
RootSkipChild : struct.begin {refkey=BaseItem; bskipref}
   OwnField = 42
struct.end
"""
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "Test.cfg")
            with open(p, "w", encoding="utf-8") as fh:
                fh.write(cfg_txt)
            nodes = s2cfg.load_cfg([p])

        merged = s2cfg.resolve_merged(nodes, "ChildItem")
        self.assertEqual(merged["KeepMe"], "10")
        self.assertEqual(list(merged["Items"].keys()), ["[0]"])
        self.assertEqual(merged["Items"]["[0]"]["SID"], "NewOnly")
        self.assertEqual(merged["Nested"]["Outer"], "1")
        self.assertEqual(merged["Nested"]["Inner"], {"X": "99"})
        self.assertNotIn("Y", merged["Nested"]["Inner"])
        self.assertIsNone(s2cfg.resolve_get(nodes, "ChildItem", "Nested", "Inner", "Y"))

        empty_skip = s2cfg.resolve_merged(nodes, "EmptySkipChild")
        self.assertEqual(empty_skip["Items"], {})

        root_skip = s2cfg.resolve_merged(nodes, "RootSkipChild")
        self.assertEqual(root_skip, {"OwnField": "42"})
        self.assertIsNone(s2cfg.resolve_get(nodes, "RootSkipChild", "KeepMe"))

    def test_cfg_sources_discovers_sibling_dlc_gamedata_in_order(self):
        with tempfile.TemporaryDirectory() as td:
            gl = os.path.join(td, "Stalker2", "Content", "GameLite")
            gd = os.path.join(gl, "GameData")
            os.makedirs(os.path.join(gd, "WeaponData"), exist_ok=True)
            base_ip = os.path.join(gd, "ItemPrototypes.cfg")
            with open(base_ip, "w", encoding="utf-8") as fh:
                fh.write("BaseArmor : struct.begin\nstruct.end\n")

            dlc_paths = []
            for dlc in ("Ultimate", "Deluxe", "PreOrder"):
                d_dir = os.path.join(gl, "DLCGameData", dlc)
                os.makedirs(os.path.join(d_dir, "WeaponData"), exist_ok=True)
                p = os.path.join(d_dir, "ItemPrototypes.cfg")
                with open(p, "w", encoding="utf-8") as fh:
                    fh.write(f"{dlc}Armor : struct.begin\nstruct.end\n")
                dlc_paths.append((dlc, p))

            found = s2cfg.cfg_sources(gd, "ItemPrototypes")
            expected = [base_ip] + [p for _, p in sorted(dlc_paths, key=lambda t: t[0])]
            self.assertEqual(found, expected)

            # Also works with trailing slash and with project root passed to normalize_gamedata
            self.assertEqual(s2cfg.cfg_sources(gd + os.sep, "ItemPrototypes"), expected)
            self.assertEqual(s2cfg.cfg_sources(td, "ItemPrototypes"), expected)

    def test_gen_equip_accepts_dlc_relative_refurls(self):
        with tempfile.TemporaryDirectory() as td:
            gl = os.path.join(td, "Stalker2", "Content", "GameLite")
            gd = os.path.join(gl, "GameData")
            dlc_deluxe = os.path.join(gl, "DLCGameData", "Deluxe")
            dlc_ult = os.path.join(gl, "DLCGameData", "Ultimate")
            os.makedirs(os.path.join(gd, "WeaponData"), exist_ok=True)
            os.makedirs(os.path.join(dlc_deluxe, "WeaponData"), exist_ok=True)
            os.makedirs(os.path.join(dlc_ult, "WeaponData"), exist_ok=True)

            with open(
                os.path.join(gd, "ItemPrototypes.cfg"), "w", encoding="utf-8"
            ) as fh:
                fh.write(
                    """
Ammo556 : struct.begin
   Type = EItemType::Ammo
   AmmoType = EAmmoType::Default
   Caliber = EAmmoCaliber::A556
struct.end
SEVA_Neutral_Armor : struct.begin {refurl=../ItemPrototypes.cfg}
   Type = EItemType::Armor
   NpcMeshGenerator : struct.begin
      [0] : struct.begin
         MeshGeneratorPrototypeSID = Base_SEVA_Gen
      struct.end
   struct.end
struct.end
GunM16_ST : struct.begin {refurl=../ItemPrototypes.cfg}
   Type = EItemType::Weapon
   GeneralWeaponSetup = GunM16_GS
struct.end
QuestOnlyArmor : struct.begin {refurl=ArmorPrototypes.cfg; refkey=SEVA_Neutral_Armor}
   SID = QuestOnlyArmor
struct.end
"""
                )

            with open(
                os.path.join(gd, "WeaponData", "WeaponGeneralSetupPrototypes.cfg"),
                "w",
                encoding="utf-8",
            ) as fh:
                fh.write(
                    """
GunM16_GS : struct.begin
   AmmoCaliber = EAmmoCaliber::A556
   MaxAmmo = 30
struct.end
"""
                )

            with open(
                os.path.join(dlc_deluxe, "ItemPrototypes.cfg"), "w", encoding="utf-8"
            ) as fh:
                fh.write(
                    """
SEVA_Monolith_Armor : struct.begin {refurl=../../../GameData/ItemPrototypes/ArmorPrototypes.cfg; refkey=SEVA_Neutral_Armor}
   SID = SEVA_Monolith_Armor
   NpcMeshGenerator : struct.begin
      [0] : struct.begin
         MeshGeneratorPrototypeSID = MON_03_a_MeshGenerator
      struct.end
   struct.end
struct.end
Gun_RifleMonolith_AR : struct.begin {refurl=../../../GameData/ItemPrototypes/WeaponPrototypes.cfg; refkey=GunM16_ST}
   SID = Gun_RifleMonolith_AR
   GeneralWeaponSetup = Gun_Monolit_AR_GS
struct.end
DLC00_QuestNote : struct.begin {refurl=../../../GameData/ItemPrototypes/QuestItemPrototypes.cfg; refkey=SEVA_Neutral_Armor}
   SID = DLC00_QuestNote
struct.end
"""
                )

            with open(
                os.path.join(
                    dlc_deluxe, "WeaponData", "WeaponGeneralSetupPrototypes.cfg"
                ),
                "w",
                encoding="utf-8",
            ) as fh:
                fh.write(
                    """
Gun_Monolit_AR_GS : struct.begin {refkey=GunM16_GS}
   MaxAmmo = 30
struct.end
"""
                )

            with open(
                os.path.join(dlc_ult, "ItemPrototypes.cfg"), "w", encoding="utf-8"
            ) as fh:
                fh.write(
                    """
Deluxe_GunAK74_ST : struct.begin {refurl=../../GameData/ItemPrototypes/WeaponPrototypes.cfg; refkey=GunM16_ST}
   SID = Deluxe_GunAK74_ST
struct.end
"""
                )

            equip_rows, armor_gen_rows = gen_equip.build(gd)
            equip_map = {r[0]: r for r in equip_rows}
            armor_map = dict(armor_gen_rows)

            self.assertIn("SEVA_Monolith_Armor", equip_map)
            self.assertEqual(
                equip_map["SEVA_Monolith_Armor"],
                ("SEVA_Monolith_Armor", "armor", "", ""),
            )
            self.assertEqual(
                armor_map.get("SEVA_Monolith_Armor"), "MON_03_a_MeshGenerator"
            )

            self.assertIn("Gun_RifleMonolith_AR", equip_map)
            self.assertEqual(
                equip_map["Gun_RifleMonolith_AR"],
                ("Gun_RifleMonolith_AR", "weapon", "Ammo556", "30"),
            )

            self.assertIn("Deluxe_GunAK74_ST", equip_map)
            self.assertEqual(
                equip_map["Deluxe_GunAK74_ST"],
                ("Deluxe_GunAK74_ST", "weapon", "Ammo556", "30"),
            )

            # Base monolithic quest item and DLC QuestItemPrototypes refurl remain excluded
            self.assertNotIn("QuestOnlyArmor", equip_map)
            self.assertNotIn("DLC00_QuestNote", equip_map)

            # gen_loot_sids shares s2cfg.is_item_refurl parity
            loot_sids = gen_loot_sids.build(gd)
            self.assertIn("SEVA_Monolith_Armor", loot_sids)
            self.assertIn("Gun_RifleMonolith_AR", loot_sids)
            self.assertIn("Deluxe_GunAK74_ST", loot_sids)
            self.assertNotIn("QuestOnlyArmor", loot_sids)
            self.assertNotIn("DLC00_QuestNote", loot_sids)


class TestRound11ModSdkPhase1(unittest.TestCase):
    def test_mod_overlay_ability_groups_and_quest_vanilla_mutated(self):
        self.assertIn("AbilityPrototypes", mo.TOP_GROUPS)
        self.assertIn("AbilityPrototypes", mo.ALL_SUBTABLES)
        with tempfile.TemporaryDirectory() as td:
            base_gd = os.path.join(td, "base", "GameData")
            mods_dir = os.path.join(td, "~mods")
            qp_dir = os.path.join(base_gd, "QuestNodePrototypes")
            os.makedirs(qp_dir)
            os.makedirs(mods_dir)
            with open(os.path.join(qp_dir, "MQ01.cfg"), "w", encoding="utf-8") as fh:
                fh.write(
                    "VNode_01 : struct.begin\n"
                    "   SID = VNode_01\n"
                    "   QuestSID = VanillaMQ01\n"
                    "struct.end\n"
                    "VNode_02 : struct.begin\n"
                    "   SID = VNode_02\n"
                    "   QuestSID = VanillaMQ01\n"
                    "struct.end\n"
                )
            van_sids = {"VNode_01", "VNode_02"}
            van_roots = {"VanillaMQ01"}
            db = mo.load_subtables(base_gd, ["QuestNodePrototypes"])
            self.assertEqual(set(db["QuestNodePrototypes"].keys()), van_sids)
            # Standalone custom QuestSID (not in van_roots) leaves vanilla quests clean
            mod_only = {
                "ModNode_01": mo.CfgStruct("ModNode_01"),
            }
            mod_only["ModNode_01"].items["QuestSID"] = "MyCustomQuest"
            self.assertNotIn(mod_only["ModNode_01"].items["QuestSID"], van_roots)
            # Check decide_quest_pak_rebuild honors quest_vanilla_mutated=False vs True + mod_meta
            mod_dir = os.path.join(td, "NolaNative")
            need_f, _, _ = sm.decide_quest_pak_rebuild(
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                touched_subtables=["QuestNodePrototypes"],
                quest_vanilla_mutated=False,
            )
            self.assertFalse(need_f)
            need_t, reasons_t, _ = sm.decide_quest_pak_rebuild(
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                touched_subtables=["QuestNodePrototypes"],
                quest_vanilla_mutated=True,
            )
            self.assertTrue(need_t)
            self.assertTrue(any("vanilla QuestNodePrototypes" in r for r in reasons_t))

    def test_gen_pak_mod_meta_quest_directives_and_sync_gate(self):
        with tempfile.TemporaryDirectory() as td:
            mods_dir = os.path.join(td, "~mods")
            mod_dir = os.path.join(td, "NolaNative")
            meta_sub = os.path.join(mod_dir, "mod_data", "CustomStory")
            os.makedirs(mods_dir)
            os.makedirs(meta_sub)
            meta_path = os.path.join(meta_sub, "mod_meta.tsv")
            with open(meta_path, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(
                    "# kind\ttarget\tmode\textra\n"
                    "subsystem\tMyMod_World_C\tworld\t\n"
                    "quest\tStory_Custom01\tmirror\t\n"
                    "quest\tStory_LocalOnly\tlocal\t\n"
                )
            mirror, local = gen_pak.parse_mod_meta_quests(meta_path)
            self.assertEqual(mirror, {"Story_Custom01"})
            self.assertEqual(local, {"Story_LocalOnly"})
            allowed = gen_pak.load_mod_quests(
                mod_quests_arg="Story_LocalOnly,Story_Extra",
                mod_data_dir=os.path.join(mod_dir, "mod_data"),
            )
            self.assertEqual(allowed, {"Story_Custom01", "Story_Extra"})
            need, reasons, _ = sm.decide_quest_pak_rebuild(
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                quest_vanilla_mutated=False,
            )
            self.assertTrue(need)
            self.assertTrue(any("mod_meta.tsv quest mirror" in r for r in reasons))

    def test_gen_nat_classes_plugin_bp_and_no_mont(self):
        import gen_nat_classes as gnc

        with tempfile.TemporaryDirectory() as td:
            gd = os.path.join(td, "GameData")
            obj_dir = os.path.join(gd, "ObjPrototypes")
            ab_dir = os.path.join(gd, "AbilityPrototypes")
            os.makedirs(obj_dir)
            os.makedirs(ab_dir)
            with open(os.path.join(obj_dir, "Test.cfg"), "w", encoding="utf-8") as fh:
                fh.write(
                    "BaseBandit : struct.begin\n"
                    "   SID = BaseBandit\n"
                    "   Blueprint = Blueprint'/Game/GameLite/Blueprints/Characters/NPC/Bandit/BP_AI_Bandit.BP_AI_Bandit'\n"
                    "   VitalParams : struct.begin\n"
                    "      MaxHP = 120\n"
                    "   struct.end\n"
                    "struct.end\n"
                    "PluginMerc : struct.begin {refkey=BaseBandit}\n"
                    "   SID = PluginMerc\n"
                    "   Blueprint = Blueprint'/MyPluginMod/Custom/BP_Mercenary.BP_Mercenary'\n"
                    "   VitalParams : struct.begin\n"
                    "      MaxHP = 180\n"
                    "   struct.end\n"
                    "struct.end\n"
                    "PluginPhantom : struct.begin\n"
                    "   SID = PluginPhantom\n"
                    "   Blueprint = Blueprint'/AnotherMod/Monsters/BP_AI_PhantomBeast.BP_AI_PhantomBeast'\n"
                    "struct.end\n"
                )
            with open(os.path.join(ab_dir, "Ab.cfg"), "w", encoding="utf-8") as fh:
                fh.write(
                    "Dummy : struct.begin\n"
                    "   Montage = AnimMontage'/MyPluginMod/Anim/AM_Test.AM_Test'\n"
                    "struct.end\n"
                )
            out_tsv = os.path.join(td, "nat_classes.tsv")
            mont_tsv = os.path.join(td, "mab_montages.tsv")
            rc = gnc.main(
                ["--gamedata", gd, "--out", out_tsv, "--mont", mont_tsv, "--no-mont"]
            )
            self.assertEqual(rc, 0)
            self.assertFalse(os.path.exists(mont_tsv))
            with open(out_tsv, encoding="utf-8") as fh:
                txt = fh.read()
            self.assertIn("sBP_Mercenary_C\tskind\ts\thuman\n", txt)
            self.assertIn("sBP_AI_PhantomBeast_C\tskind\ts\tmutant_phantom\n", txt)

    def test_gen_world_data_fireball_and_artspawn_index_preserve(self):
        import gen_world_data as gwd

        self.assertFalse(hasattr(gwd, "MANUAL_ARCH_ANOMALIES"))
        with tempfile.TemporaryDirectory() as td:
            gd = os.path.join(td, "GameData")
            sp_dir = os.path.join(gd, "SpawnActorPrototypes")
            an_dir = os.path.join(gd, "AnomalyPrototypes")
            os.makedirs(sp_dir)
            os.makedirs(an_dir)
            seed_tsv = os.path.join(td, "seed_artspawn.tsv")
            # Intentionally unsorted seed order Z before A; B modded at end
            with open(seed_tsv, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(
                    "sid\tproto\tx\ty\tz\tonstart\n"
                    "ZZZZ1111ZZZZ1111ZZZZ1111ZZZZ1111\tUniversalArtifactSpawner\t1\t2\t3\ttrue\n"
                    "AAAA0000AAAA0000AAAA0000AAAA0000\tUniversalArtifactSpawner\t4\t5\t6\ttrue\n"
                )
            with open(os.path.join(sp_dir, "Art.cfg"), "w", encoding="utf-8") as fh:
                fh.write(
                    "ModSpawner_Custom_01 : struct.begin\n"
                    "   SpawnType = ESpawnType::ArtifactSpawner\n"
                    "   SpawnedPrototypeSID = UniversalArtifactSpawner\n"
                    "   PositionX = 7\n"
                    "   PositionY = 8\n"
                    "   PositionZ = 9\n"
                    "   SpawnOnStart = true\n"
                    "   LevelName = WorldMap_WP\n"
                    "struct.end\n"
                    "AAAA0000AAAA0000AAAA0000AAAA0000 : struct.begin\n"
                    "   SpawnType = ESpawnType::ArtifactSpawner\n"
                    "   SpawnedPrototypeSID = UniversalArtifactSpawner\n"
                    "   PositionX = 4\n"
                    "   PositionY = 5\n"
                    "   PositionZ = 6\n"
                    "   SpawnOnStart = true\n"
                    "   LevelName = WorldMap_WP\n"
                    "struct.end\n"
                    "ZZZZ1111ZZZZ1111ZZZZ1111ZZZZ1111 : struct.begin\n"
                    "   SpawnType = ESpawnType::ArtifactSpawner\n"
                    "   SpawnedPrototypeSID = UniversalArtifactSpawner\n"
                    "   PositionX = 1\n"
                    "   PositionY = 2\n"
                    "   PositionZ = 3\n"
                    "   SpawnOnStart = true\n"
                    "   LevelName = WorldMap_WP\n"
                    "struct.end\n"
                )
            with open(os.path.join(an_dir, "An.cfg"), "w", encoding="utf-8") as fh:
                fh.write(
                    "Empty : struct.begin\nstruct.end\n"
                    "FireBallAnomaly : struct.begin\n"
                    "   SID = FireBallAnomaly\n"
                    "   Blueprint = Blueprint'/Game/BP_FireBallAnomaly.BP_FireBallAnomaly'\n"
                    "   Type = EAnomalyType::LightningBallAnomaly\n"
                    "   Cooldown = 4.0\n"
                    "   Radius = 100.0\n"
                    "   MovementSpeed = 500.0\n"
                    "struct.end\n"
                )
            rows = gwd.build_artspawn(gd, seed_path=seed_tsv)
            self.assertEqual(
                [r[0] for r in rows],
                [
                    "ZZZZ1111ZZZZ1111ZZZZ1111ZZZZ1111",
                    "AAAA0000AAAA0000AAAA0000AAAA0000",
                    "ModSpawner_Custom_01",
                ],
            )
            anom = gwd.build_anomaly(gd)
            self.assertEqual(
                anom["BP_FireBallAnomaly_C"], (4, 200, "LightningBallAnomaly", 100)
            )

    def test_gen_world_data_emits_a_row_for_every_roaming_prototype(self):
        import gen_world_data as gwd

        def proto(sid, bp, extra):
            return (
                f"{sid} : struct.begin\n"
                f"   SID = {sid}\n"
                f"   Blueprint = Blueprint'/Game/{bp}.{bp}'\n"
                "   Type = EAnomalyType::LightningBallAnomaly\n"
                "   Cooldown = 4.0\n"
                "   Radius = 100.0\n" + extra + "struct.end\n"
            )

        with tempfile.TemporaryDirectory() as td:
            gd = os.path.join(td, "GameData")
            an_dir = os.path.join(gd, "AnomalyPrototypes")
            it_dir = os.path.join(gd, "ItemPrototypes")
            os.makedirs(an_dir)
            os.makedirs(it_dir)
            with open(os.path.join(an_dir, "An.cfg"), "w", encoding="utf-8") as fh:
                fh.write("Empty : struct.begin\nstruct.end\n")
                fh.write(
                    proto(
                        "BallA",
                        "BP_BallA",
                        "   MovementSpeed = 500.0\n   HuntDistance = 300.0\n"
                        "   OnlyDetectSlotsArtifacts = true\n",
                    )
                )
                fh.write(
                    proto(
                        "BallB",
                        "BP_BallB",
                        "   MoveToTargetUpdateDelay = 0.2\n"
                        "   OnlyDetectSlotsArtifacts = false\n",
                    )
                )
                fh.write(
                    proto("Still", "BP_Still", "").replace(
                        "LightningBallAnomaly", "CarouselAnomaly"
                    )
                )
            with open(os.path.join(it_dir, "It.cfg"), "w", encoding="utf-8") as fh:
                for sid, rarity, cost in (
                    ("ArtLow", "Common", "100.0"),
                    ("ArtHigh", "Epic", "9000.0"),
                    ("ArtMid", "Rare", "2000.0"),
                ):
                    fh.write(
                        f"{sid} : struct.begin\n   Type = EItemType::Artifact\n"
                        f"   Rarity = EArtifactRarity::{rarity}\n   Cost = {cost}\nstruct.end\n"
                    )
            roam: dict[str, tuple[int, int]] = {}
            anom = gwd.build_anomaly(gd, roam)
            tiers = gwd.build_artifact_tiers(gd)
            txt = gwd.render_anomaly(anom, roam, tiers)
        self.assertEqual(roam, {"BP_BallA_C": (300, 1), "BP_BallB_C": (0, 0)})
        self.assertIn("sBP_BallA_C\tsm\ti\t1\n", txt)
        self.assertIn("sBP_BallB_C\tsm\ti\t1\n", txt)
        self.assertNotIn("sBP_Still_C\tsm", txt)
        self.assertIn("sBP_Still_C\tscd\ti\t4\n", txt)
        self.assertEqual(tiers, {"ArtLow": 0, "ArtMid": 1, "ArtHigh": 2})
        self.assertIn("sArtHigh\tstier\ti\t2\n", txt)

    def test_artspawn_seed_is_append_only_when_game_dump_drops_rows(self):
        import gen_world_data as gwd

        sid_a = "AAAA0000AAAA0000AAAA0000AAAA0000"
        sid_b = "BBBB1111BBBB1111BBBB1111BBBB1111"
        sid_c = "CCCC2222CCCC2222CCCC2222CCCC2222"
        sid_d = "DDDD3333DDDD3333DDDD3333DDDD3333"
        seed_rows = [
            (sid_a, "ProtoA", "1", "2", "3", "true"),
            (sid_b, "ProtoB", "4", "5", "6", "true"),
            (sid_c, "ProtoC", "7", "8", "9", "true"),
        ]
        with tempfile.TemporaryDirectory() as td:
            seed_tsv = os.path.join(td, "seed_artspawn.tsv")
            with open(seed_tsv, "w", encoding="utf-8", newline="\n") as fh:
                fh.write("sid\tproto\tx\ty\tz\tonstart\n")
                fh.writelines("\t".join(row) + "\n" for row in seed_rows)
            gd = os.path.join(td, "GameData")
            sp_dir = os.path.join(gd, "SpawnActorPrototypes")
            os.makedirs(sp_dir)
            # The dump lacks seeded row B and adds D; A and C keep their seeded index.
            with open(os.path.join(sp_dir, "Art.cfg"), "w", encoding="utf-8") as fh:
                fh.writelines(
                    f"{sid} : struct.begin\n"
                    "   SpawnType = ESpawnType::ArtifactSpawner\n"
                    "   SpawnedPrototypeSID = UniversalArtifactSpawner\n"
                    "   PositionX = 9\n"
                    "   PositionY = 9\n"
                    "   PositionZ = 9\n"
                    "   SpawnOnStart = true\n"
                    "   LevelName = WorldMap_WP\n"
                    "struct.end\n"
                    for sid in (sid_a, sid_c, sid_d)
                )
            rows = gwd.build_artspawn(gd, seed_path=seed_tsv)
        self.assertEqual([r[0] for r in rows], [sid_a, sid_b, sid_c, sid_d])
        self.assertEqual(rows[1], seed_rows[1])

    def test_artspawn_prefix_check_rejects_removed_or_reordered_rows(self):
        header = "sid\tproto\tx\ty\tz\tonstart\n"
        old = (
            header
            + "AAA\tP\t1\t2\t3\ttrue\nBBB\tP\t4\t5\t6\ttrue\nCCC\tP\t7\t8\t9\ttrue\n"
        )
        appended = old + "DDD\tP\t0\t0\t0\ttrue\n"
        removed = header + "AAA\tP\t1\t2\t3\ttrue\nCCC\tP\t7\t8\t9\ttrue\n"
        reordered = (
            header
            + "AAA\tP\t1\t2\t3\ttrue\nCCC\tP\t7\t8\t9\ttrue\nBBB\tP\t4\t5\t6\ttrue\n"
        )
        self.assertEqual(cci.check_artspawn_prefix(old, appended, "t"), [])
        self.assertTrue(cci.check_artspawn_prefix(old, removed, "t"))
        self.assertTrue(cci.check_artspawn_prefix(old, reordered, "t"))

    def test_artspawn_base_revs_pr_needs_resolvable_merge_base(self):
        with (
            mock.patch.dict(os.environ, {"GITHUB_BASE_REF": "dev"}),
            mock.patch.object(cci, "_git_out", return_value="abc123\n"),
        ):
            self.assertEqual(
                cci._artspawn_base_revs("unused"), (["HEAD", "abc123"], [])
            )
        with (
            mock.patch.dict(os.environ, {"GITHUB_BASE_REF": "dev"}),
            mock.patch.object(cci, "_git_out", return_value=None),
        ):
            revs, errs = cci._artspawn_base_revs("unused")
        self.assertEqual(revs, ["HEAD"])
        self.assertTrue(any("merge-base" in e for e in errs))

    def test_artspawn_base_revs_push_compares_previous_commit(self):
        with (
            mock.patch.dict(os.environ),
            mock.patch.object(cci, "_git_out", return_value="abc123\n"),
        ):
            os.environ.pop("GITHUB_BASE_REF", None)
            self.assertEqual(
                cci._artspawn_base_revs("unused"), (["HEAD", "HEAD~1"], [])
            )
        with (
            mock.patch.dict(os.environ),
            mock.patch.object(cci, "_git_out", return_value=None),
        ):
            os.environ.pop("GITHUB_BASE_REF", None)
            self.assertEqual(cci._artspawn_base_revs("unused"), (["HEAD"], []))

    def test_artspawn_guard_rejects_row_removed_in_last_commit(self):
        # Regression: the guard compared only HEAD with the working tree, which is always equal in CI.
        header = "sid\tproto\tx\ty\tz\tonstart\n"
        row_a = "AAAA0000AAAA0000AAAA0000AAAA0000\tP\t1\t2\t3\ttrue\n"
        row_b = "BBBB1111BBBB1111BBBB1111BBBB1111\tP\t4\t5\t6\ttrue\n"
        row_c = "CCCC2222CCCC2222CCCC2222CCCC2222\tP\t7\t8\t9\ttrue\n"
        states = [
            header + row_a + row_b,
            header + row_a + row_b + row_c,
            header + row_b + row_c,
        ]
        if shutil.which("git") is None:
            self.skipTest("git not available")
        git = [
            "git",
            "-c",
            "user.name=t",
            "-c",
            "user.email=t@t",
            "-c",
            "commit.gpgsign=false",
        ]
        with tempfile.TemporaryDirectory() as td, mock.patch.dict(os.environ):
            os.environ.pop("GITHUB_BASE_REF", None)
            path = os.path.join(td, "s2u_artspawn.tsv")
            subprocess.run(["git", "init", "-q"], cwd=td, check=True)
            for n, text in enumerate(states):
                with open(path, "w", encoding="utf-8", newline="") as fh:
                    fh.write(text)
                subprocess.run(git + ["add", "s2u_artspawn.tsv"], cwd=td, check=True)
                subprocess.run(
                    git + ["commit", "-q", "-m", f"state {n}"], cwd=td, check=True
                )
            with contextlib.redirect_stdout(io.StringIO()):
                errs = cci.check_artspawn_tsv(path)
        self.assertTrue(any("HEAD~1" in e and "expected" in e for e in errs), errs)

    def test_inpak_mod_meta_discovery_and_layer_precedence(self):
        # 1. Path extraction parity with src/s2x_overlay_logic.h extract_pak_nola_target
        self.assertEqual(
            mo.extract_pak_nola_target("NOLA/MyStory/mod_meta.tsv"),
            ("MyStory", "mod_meta.tsv"),
        )
        self.assertEqual(
            mo.extract_pak_nola_target("Stalker2/Content/NOLA/MyStory/mod_meta.tsv"),
            ("MyStory", "mod_meta.tsv"),
        )
        self.assertEqual(
            mo.extract_pak_nola_target(
                "Content/GameLite/ModGameData/ZoneKitMod/NOLA/mod_meta.tsv"
            ),
            ("ZoneKitMod", "mod_meta.tsv"),
        )
        self.assertEqual(
            mo.extract_pak_nola_target(
                "mod_meta.tsv", "../../../Stalker2/Content/NOLA/MountedMod/"
            ),
            ("MountedMod", "mod_meta.tsv"),
        )
        self.assertIsNone(mo.extract_pak_nola_target("NOLA/mod_meta.tsv"))

        # 2. Zero-loose-files pak declaring quest mirror triggers rebuild; L3b local overrides L3a
        with tempfile.TemporaryDirectory() as td:
            mods_dir = os.path.join(td, "~mods")
            mod_dir = os.path.join(td, "NolaNative")
            os.makedirs(mods_dir)
            os.makedirs(mod_dir)
            base_pak = os.path.join(mods_dir, "A_Story.pak")
            patch_pak = os.path.join(mods_dir, "A_Story_P.pak")
            for p in (base_pak, patch_pak):
                with open(p, "wb") as fh:
                    fh.write(b"pak" * 200)

            entries = {
                base_pak: {
                    "Content/GameLite/ModGameData/AStory/NOLA/mod_meta.tsv": (
                        "quest\tInPak_Q1\tmirror\t\nquest\tInPak_OverrideMe\tmirror\t\n"
                    )
                },
                patch_pak: {
                    "Stalker2/Content/NOLA/AStoryPatch/mod_meta.tsv": (
                        "quest\tInPak_Q1\tlocal\t\nquest\tInPak_PatchMirror\tmirror\t\n"
                    )
                },
            }

            def fake_list(p):
                return list(entries.get(p, {}).keys())

            def fake_read(p, ep):
                return entries.get(p, {}).get(ep, "")

            # L3a _P pak overrides non-_P pak: InPak_Q1 becomes local; PatchMirror & OverrideMe active
            need, reasons, _ = sm.decide_quest_pak_rebuild(
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                list_pak_fn=fake_list,
                read_pak_file_fn=fake_read,
                quest_vanilla_mutated=False,
            )
            self.assertTrue(need)
            self.assertTrue(any("mod_meta.tsv quest mirror" in r for r in reasons))

            allowed = gen_pak.load_mod_quests(
                mods_dir=mods_dir,
                list_pak_fn=fake_list,
                read_pak_file_fn=fake_read,
            )
            self.assertEqual(allowed, {"InPak_OverrideMe", "InPak_PatchMirror"})

            # Loose L3b mod_data/*/mod_meta.tsv overrides both remaining L3a mirror quests to local
            l3b_dir = os.path.join(mod_dir, "mod_data", "Z_UserHotfix")
            os.makedirs(l3b_dir)
            with open(
                os.path.join(l3b_dir, "mod_meta.tsv"),
                "w",
                encoding="utf-8",
                newline="\n",
            ) as fh:
                fh.write(
                    "quest\tInPak_OverrideMe\tlocal\t\n"
                    "quest\tInPak_PatchMirror\tlocal\t\n"
                )
            need2, _, _ = sm.decide_quest_pak_rebuild(
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                list_pak_fn=fake_list,
                read_pak_file_fn=fake_read,
                quest_vanilla_mutated=False,
            )
            self.assertFalse(need2)


class TestPakGenerator(unittest.TestCase):
    """tools/gen_pak.py stage layout + pak_meta.txt contract."""

    def _fixture(self, tmp):
        gd = os.path.join(tmp, "gamedata")
        qnp = os.path.join(gd, "QuestNodePrototypes")
        os.makedirs(qnp)
        with open(
            os.path.join(qnp, "a.cfg"), "w", encoding="utf-8", newline="\n"
        ) as fh:
            fh.write(
                "N1 : struct.begin\n"
                "   SID = N1\n"
                "   QuestSID = SQ01\n"
                "   NodeType = EQuestNodeType::SetJournal\n"
                "   JournalQuestSID = SQ01\n"
                "   JournalQuestStageSID = SQ01_Stage1\n"
                "   JournalAction = EJournalAction::Start\n"
                "   LaunchOnQuestStart = true\n"
                "   BrokenGameDataFilter = QF_SQ01\n"
                # vanilla 1,585,533 glued close: must not swallow rootgraph_OnTickEvent_5
                "struct.endrootgraph_OnTickEvent_5 : struct.begin\n"
                "   SID = rootgraph_OnTickEvent_5\n"
                "   QuestSID = SQ02\n"
                "   NodeType = EQuestNodeType::SendSignal\n"
                "struct.end\n"
            )
        with open(
            os.path.join(gd, "RelationPrototypes.cfg"),
            "w",
            encoding="utf-8",
            newline="\n",
        ) as fh:
            fh.write(
                "Default : struct.begin\n"
                "   SID = Default\n"
                "   Factions : struct.begin\n"
                "      Humanoid =\n"
                "      Player =\n"
                "      Faction_With_Comment = // patched by a mod\n"
                "   struct.end\n"
                "struct.end\n"
            )
        data = os.path.join(tmp, "data")
        os.makedirs(data)
        tables = {
            "s2u_qevent.tsv": "k1\tk2\tt\tv\nsev\tN1\ts\tSQ01 Event 0\n",
            "s2u_qdrop.tsv": "k1\tk2\tt\tv\nsD\tQITEM1\ti\t1\n",
            "s2u_qitems.tsv": "k1\tk2\tk3\tt\tv\nsS\tQITEM1\t\ti\t1\n",
            "loot_sids.tsv": "k1\tt\tv\ni1\tA012A\tA012A\n",
            "s2u_cont.tsv": "hdr\nGUID1\tItemContainer\tBigSafe\t1\t2\t3\tR01_00\t7\n",
            "s2u_contk.tsv": "hdr\nGUID1\t1\t2\t3\tBigSafe\tA012A,A045A\n",
        }
        for name, text in tables.items():
            with open(
                os.path.join(data, name), "w", encoding="utf-8", newline="\n"
            ) as fh:
                fh.write(text)
        return gd, data

    def test_merged_families_and_pak_meta(self):
        with tempfile.TemporaryDirectory() as tmp:
            gd, data = self._fixture(tmp)
            stage = os.path.join(tmp, "stage")
            os.makedirs(stage)
            _static, counts, stats = gen_pak.generate_stage(gd, data, stage)

            qnp = os.path.join(
                stage,
                "Stalker2",
                "Content",
                "GameLite",
                "GameData",
                "QuestNodePrototypes",
            )
            names = sorted(os.listdir(qnp))
            for fam in (
                "S2Q",
                "S2C",
                "S2XQ_world",
                "S2XC_world",
                "S2E",
                "S2QD",
                "S2QI_Client",
            ):
                self.assertIn(f"zzzzzz_{fam}.cfg", names)
            self.assertEqual([n for n in names if n.startswith("zzzzzz_S2Q_")], [])
            self.assertEqual([n for n in names if n.startswith("zzzzzz_S2P")], [])

            blocks = 0
            for _root, _dirs, files in os.walk(qnp):
                for f in files:
                    with open(os.path.join(_root, f), encoding="utf-8") as fh:
                        text = fh.read()
                    self.assertNotIn("_S2L", text)
                    self.assertNotIn("_S2D", text)
                    self.assertNotIn("s2q L ", text)
                    blocks += sum(
                        1
                        for ln in text.splitlines()
                        if not ln.startswith((" ", "\t"))
                        and ln.endswith(" : struct.begin")
                    )
            self.assertEqual(stats["nodes"], blocks)
            self.assertEqual(counts["s2q"], 1)

            # Glued vanilla close is split, so both nodes survive with their own families.
            with open(os.path.join(qnp, "zzzzzz_S2Q.cfg"), encoding="utf-8") as fh:
                s2q = fh.read()
            self.assertIn("N1_S2Q", s2q)
            with open(
                os.path.join(qnp, "zzzzzz_S2XQ_world.cfg"), encoding="utf-8"
            ) as fh:
                world = fh.read()
            self.assertIn("rootgraph_OnTickEvent_5_S2Q", world)
            self.assertIn("s2q W rootgraph_OnTickEvent_5", world)
            with open(os.path.join(qnp, "zzzzzz_S2E.cfg"), encoding="utf-8") as fh:
                self.assertIn("BrokenGameDataFilter = QF_SQ01", fh.read())
            with open(os.path.join(qnp, "zzzzzz_S2C.cfg"), encoding="utf-8") as fh:
                s2c = fh.read()
            self.assertNotIn("LaunchOnQuestStart", s2c)
            self.assertNotIn("StartDelay", s2c)
            self.assertIn("BrokenGameDataFilter = QF_SQ01", s2c)

            # Dynamic faction table keeps hand-authored values and appends discovered factions.
            rel = os.path.join(
                stage,
                "Stalker2",
                "Content",
                "GameLite",
                "GameData",
                "RelationPrototypes",
                "zzzzzz_NolaPuppet.cfg",
            )
            with open(rel, encoding="utf-8") as fh:
                relations = fh.read()
            self.assertIn("NolaPuppet<->Player = 800", relations)
            self.assertIn("NolaCopy<->Player = 0", relations)
            self.assertIn("NolaPuppet<->Faction_With_Comment = 0", relations)
            self.assertIn("NolaCopy<->Humanoid = 0", relations)

            meta_path = os.path.join(
                stage, "Stalker2", "Content", "NOLA", "pak_meta.txt"
            )
            with open(meta_path, encoding="utf-8") as fh:
                meta = dict(
                    ln.split("=", 1) for ln in fh.read().splitlines() if "=" in ln
                )
            self.assertEqual(meta["pak_schema"], "2")
            self.assertEqual(meta["s2p_folded"], "1")
            self.assertEqual(meta["loot_body_proto"], "1")
            self.assertEqual(int(meta["node_count"]), blocks)
            self.assertEqual(int(meta["file_count"]), stats["files"])
            self.assertEqual(len(meta["static_sha16"]), 16)
            self.assertEqual(meta["static_sha16"], stats["static_sha16"])

            obj = os.path.join(
                stage,
                "Stalker2",
                "Content",
                "GameLite",
                "GameData",
                "ObjPrototypes",
                "zzzzzz_NolaAvatar.cfg",
            )
            with open(obj, encoding="utf-8") as fh:
                proto = fh.read()
            self.assertIn("Nola_LootBody : struct.begin", proto)
            self.assertIn("Faction = Player", proto)
            self.assertNotIn("zzzzzzz_NolaNpcCopy", proto)

    def test_split_files_layout(self):
        with tempfile.TemporaryDirectory() as tmp:
            gd, data = self._fixture(tmp)
            stage = os.path.join(tmp, "stage")
            os.makedirs(stage)
            gen_pak.generate_stage(gd, data, stage, split_files=True)
            qnp = os.path.join(
                stage,
                "Stalker2",
                "Content",
                "GameLite",
                "GameData",
                "QuestNodePrototypes",
            )
            names = sorted(os.listdir(qnp))
            self.assertIn("zzzzzz_S2Q_SQ01.cfg", names)
            self.assertNotIn("zzzzzz_S2Q.cfg", names)

    def test_cfg_parsers_glued_end_stray_end_and_warnings(self):
        import contextlib
        import io

        cfg = (
            "rootgraph_AudioContainer : struct.begin\n"
            "   SID = rootgraph_AudioContainer\n"
            "   struct.endrootgraph_OnTickEvent_5 : struct.begin\n"
            "      SID = rootgraph_OnTickEvent_5\n"
            "   struct.end//inline comment after close\n"
            "   rootgraph_Launcher_PostRelease : struct.begin\n"
            "      SID = rootgraph_Launcher_PostRelease\n"
            "   struct.end\n"
            "struct.end\n"
            "Rostok_GD_Start : struct.begin\n"
            "   SID = Rostok_GD_Start\n"
            "struct.end\n"
        )
        expected = [
            "rootgraph_AudioContainer",
            "rootgraph_OnTickEvent_5",
            "rootgraph_Launcher_PostRelease",
            "Rostok_GD_Start",
        ]
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "QuestNodePrototypes.cfg")
            with open(p, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(cfg)

            buf = io.StringIO()
            with contextlib.redirect_stderr(buf):
                s2_keys = [k for k, _, _ in s2cfg.iter_top_blocks([p])]
            self.assertEqual(s2_keys, expected)
            self.assertIn("WARN s2cfg:", buf.getvalue())
            self.assertIn("glued struct.end", buf.getvalue())
            self.assertIn("stray struct.end", buf.getvalue())
            self.assertNotIn("inline comment", buf.getvalue())

            buf = io.StringIO()
            with contextlib.redirect_stderr(buf):
                gp_keys = [k for k, _ in gen_pak.iter_top_blocks([p])]
            self.assertEqual(gp_keys, expected)
            self.assertIn("WARN gen_pak:", buf.getvalue())
            self.assertIn("glued struct.end", buf.getvalue())
            self.assertIn("stray struct.end", buf.getvalue())

            buf = io.StringIO()
            with contextlib.redirect_stderr(buf):
                mo_keys = [k for k, _ in mo.parse_cfg_text(cfg, source=p)]
            self.assertEqual(mo_keys, expected)
            self.assertIn("WARN mod_overlay:", buf.getvalue())
            self.assertIn("glued struct.end", buf.getvalue())
            self.assertIn("stray struct.end", buf.getvalue())

            # Unclosed block at EOF warns cleanly
            bad_p = os.path.join(tmp, "Unclosed.cfg")
            bad_cfg = "BrokenNode : struct.begin\n   SID = BrokenNode\n"
            with open(bad_p, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(bad_cfg)
            for label, fn in (
                ("WARN s2cfg:", lambda: list(s2cfg.iter_top_blocks([bad_p]))),
                ("WARN gen_pak:", lambda: list(gen_pak.iter_top_blocks([bad_p]))),
                ("WARN mod_overlay:", lambda: mo.parse_cfg_text(bad_cfg, source=bad_p)),
            ):
                buf = io.StringIO()
                with contextlib.redirect_stderr(buf):
                    fn()
                self.assertIn(label, buf.getvalue())
                self.assertIn("unclosed block", buf.getvalue())


class TestModDeltaPakSync(unittest.TestCase):
    QUEST = "Stalker2/Content/GameLite/GameData/QuestNodePrototypes/E01_MQ01.cfg"
    WEAPON = "Stalker2/Content/GameLite/GameData/ItemPrototypes/Weapons.cfg"
    DELTA = "zzzzzz_Nola_zMod_P.pak"
    STOCK = "zzzzzz_Nola_P.pak"

    def _setup(self, td):
        game_dir = os.path.join(td, "Stalker2")
        mods_dir = os.path.join(game_dir, "Content", "Paks", "~mods")
        mod_dir = os.path.join(
            game_dir, "Binaries", "Win64", "ue4ss", "Mods", "NolaNative"
        )
        os.makedirs(mods_dir)
        os.makedirs(mod_dir)
        with open(os.path.join(mods_dir, "a_pack_P.pak"), "wb") as fh:
            fh.write(b"x" * 1024)
        return game_dir, mods_dir, mod_dir

    @staticmethod
    def _runner(calls, subtables="QuestNodePrototypes", delta_bytes=b"DELTA"):
        """Fake refresh/gen_pak runner: gen_pak writes the delta pak, or removes it when delta_bytes is None (empty delta)."""

        def run(cmd, cwd):
            calls.append(cmd)
            if "--delta-out" in cmd:
                out = cmd[cmd.index("--delta-out") + 1]
                if delta_bytes is None:
                    if os.path.isfile(out):
                        os.remove(out)
                else:
                    with open(out, "wb") as fh:
                        fh.write(delta_bytes)
            return (
                0,
                f"subtables_touched={subtables}\nchanged_tables={subtables}.cfg\n",
            )

        return run

    def test_quest_input_sha16_ignores_non_quest_churn(self):
        with tempfile.TemporaryDirectory() as td:
            _, mods_dir, mod_dir = self._setup(td)

            def digest(files):
                return sm.quest_input_sha16(
                    mods_dir, mod_dir, lambda p: list(files), lambda p, e: files[e]
                )

            base = digest({self.QUEST: "A", self.WEAPON: "w1"})
            self.assertEqual(base, digest({self.QUEST: "A", self.WEAPON: "w2"}))
            self.assertNotEqual(base, digest({self.QUEST: "B", self.WEAPON: "w1"}))

    def test_delta_pak_is_current_requires_matching_key(self):
        meta = {
            "pak_schema": str(gen_pak.PAK_SCHEMA),
            "mod_delta": "1",
            "quest_input_sha16": "ABCD",
        }
        self.assertTrue(sm.delta_pak_is_current(meta, "ABCD"))
        self.assertFalse(sm.delta_pak_is_current(meta, "EEEE"))
        self.assertFalse(sm.delta_pak_is_current({**meta, "mod_delta": "0"}, "ABCD"))
        self.assertFalse(sm.delta_pak_is_current({}, "ABCD"))

    def test_unchanged_quest_inputs_skip_delta_rebuild_unless_forced(self):
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            files = {self.QUEST: "A"}

            def list_fn(p):
                return list(files)

            def read_fn(p, e):
                if e == sm.MOD_META_ENTRY:
                    return (
                        f"pak_schema={gen_pak.PAK_SCHEMA}\nmod_delta=1\n"
                        f"quest_input_sha16={sha}\n"
                    )
                return files.get(e, "")

            sha = sm.quest_input_sha16(mods_dir, mod_dir, list_fn, read_fn)
            delta = os.path.join(mods_dir, self.DELTA)
            with open(delta, "wb") as fh:
                fh.write(b"DELTA")
            stock = os.path.join(mods_dir, self.STOCK)
            with open(stock, "wb") as fh:
                fh.write(b"STOCK")

            calls = []
            res = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=self._runner(calls),
                list_pak_fn=list_fn,
                read_pak_file_fn=read_fn,
            )
            self.assertEqual(res["quest_input_sha16"], sha)
            self.assertFalse(res["quest_pak_rebuilt"])
            self.assertEqual(len(calls), 1)

            calls.clear()
            res_f = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=self._runner(calls),
                list_pak_fn=list_fn,
                read_pak_file_fn=read_fn,
                force_pak=True,
            )
            self.assertTrue(res_f["quest_pak_rebuilt"])
            self.assertEqual(len(calls), 2)
            self.assertIn(delta, calls[1])
            self.assertNotIn("--out", calls[1])
            with open(stock, "rb") as fh:
                self.assertEqual(fh.read(), b"STOCK")

    def test_return_to_vanilla_removes_stale_delta(self):
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            os.remove(os.path.join(mods_dir, "a_pack_P.pak"))
            stock = os.path.join(mods_dir, self.STOCK)
            with open(stock, "wb") as fh:
                fh.write(b"STOCK")
            delta = os.path.join(mods_dir, self.DELTA)
            with open(delta, "wb") as fh:
                fh.write(b"DELTA")

            calls = []
            res = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=self._runner(calls),
                list_pak_fn=lambda p: [],
                read_pak_file_fn=lambda p, e: "",
            )
            self.assertEqual(res["pak_sig"], "vanilla")
            self.assertTrue(res["mod_pak_removed"])
            self.assertFalse(os.path.exists(delta))
            self.assertEqual(calls, [])
            with open(stock, "rb") as fh:
                self.assertEqual(fh.read(), b"STOCK")

    def test_no_pak_keeps_delta_and_skips_build(self):
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            files = {self.QUEST: "A"}
            delta = os.path.join(mods_dir, self.DELTA)
            with open(delta, "wb") as fh:
                fh.write(b"KEEP")

            calls = []
            res = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=self._runner(calls),
                list_pak_fn=lambda p: list(files),
                read_pak_file_fn=lambda p, e: files.get(e, ""),
                no_pak=True,
            )
            self.assertFalse(res["quest_pak_rebuilt"])
            self.assertEqual(len(calls), 1)
            with open(delta, "rb") as fh:
                self.assertEqual(fh.read(), b"KEEP")

    def test_no_pak_conflicts_with_force_pak(self):
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            with self.assertRaises(ValueError):
                sm.sync_modpack(
                    game_dir=game_dir,
                    mods_dir=mods_dir,
                    mod_dir=mod_dir,
                    runner=self._runner([]),
                    list_pak_fn=lambda p: [],
                    read_pak_file_fn=lambda p, e: "",
                    no_pak=True,
                    force_pak=True,
                )

    def test_relation_only_mod_triggers_delta_build(self):
        rel = "Stalker2/Content/GameLite/GameData/RelationPrototypes/E01_Rel.cfg"
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            calls = []

            run = self._runner(calls, subtables="RelationPrototypes")

            res = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=run,
                list_pak_fn=lambda p: [rel],
                read_pak_file_fn=lambda p, e: "",
            )
            self.assertTrue(res["quest_pak_rebuilt"])
            self.assertIn("--delta-out", calls[1])
            self.assertTrue(res["quest_input_sha16"])
            manifest = os.path.join(
                mod_dir, "pack_data", res["pak_sig"], "pack_manifest.txt"
            )
            with open(manifest, encoding="utf-8") as fh:
                self.assertIn(
                    f"quest_input_sha16={res['quest_input_sha16']}\n", fh.read()
                )

    def test_relation_pak_override_triggers_without_touched_list(self):
        rel = "Stalker2/Content/GameLite/GameData/RelationPrototypes/E01_Rel.cfg"
        with tempfile.TemporaryDirectory() as td:
            _, mods_dir, mod_dir = self._setup(td)
            should, reasons, _ = sm.decide_quest_pak_rebuild(
                mods_dir,
                mod_dir,
                touched_subtables=None,
                quest_vanilla_mutated=None,
                list_pak_fn=lambda p: [rel],
                read_pak_file_fn=lambda p, e: "",
            )
            self.assertTrue(should)
            self.assertTrue(
                any(r.startswith("RelationPrototypes overridden in:") for r in reasons)
            )

    def test_empty_delta_is_not_rebuilt_on_every_run(self):
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            calls = []
            kwargs = {
                "game_dir": game_dir,
                "mods_dir": mods_dir,
                "mod_dir": mod_dir,
                "runner": self._runner(
                    calls, subtables="RelationPrototypes", delta_bytes=None
                ),
                "list_pak_fn": lambda p: [],
                "read_pak_file_fn": lambda p, e: "",
            }
            res1 = sm.sync_modpack(**kwargs)
            self.assertEqual(len(calls), 2)
            self.assertFalse(res1["quest_pak_rebuilt"])
            self.assertTrue(res1["delta_empty"])
            manifest = sm.read_pack_manifest(
                os.path.join(res1["overlay_out"], "pack_manifest.txt")
            )
            self.assertEqual(manifest.get("delta_empty"), "1")
            self.assertEqual(
                manifest.get("quest_input_sha16"), res1["quest_input_sha16"]
            )

            calls.clear()
            res2 = sm.sync_modpack(**kwargs)
            self.assertEqual(len(calls), 1)
            self.assertTrue(res2["delta_empty"])
            self.assertFalse(res2["quest_pak_rebuilt"])

            calls.clear()
            sm.sync_modpack(**kwargs, force_pak=True)
            self.assertEqual(len(calls), 2)
            self.assertIn("--delta-out", calls[1])

    def test_empty_delta_removes_stale_pak_and_reports_it(self):
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            delta = os.path.join(mods_dir, self.DELTA)
            with open(delta, "wb") as fh:
                fh.write(b"OLD")
            calls = []
            res = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=self._runner(
                    calls, subtables="RelationPrototypes", delta_bytes=None
                ),
                list_pak_fn=lambda p: [],
                read_pak_file_fn=lambda p, e: "",
            )
            self.assertTrue(res["mod_pak_removed"])
            self.assertFalse(res["quest_pak_rebuilt"])
            self.assertTrue(res["delta_empty"])
            self.assertFalse(os.path.exists(delta))

    def test_empty_delta_carries_over_to_a_new_pak_set_with_the_same_quest_inputs(
        self,
    ):
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            vanilla = os.path.join(td, "GameData")
            os.makedirs(vanilla)
            quest = os.path.join(vanilla, "QuestNodePrototypes.cfg")
            with open(quest, "w") as fh:
                fh.write("Q : struct.begin\nstruct.end\n")
            calls = []
            kwargs = {
                "game_dir": game_dir,
                "mods_dir": mods_dir,
                "mod_dir": mod_dir,
                "gamedata": vanilla,
                "runner": self._runner(
                    calls, subtables="RelationPrototypes", delta_bytes=None
                ),
                "list_pak_fn": lambda p: [],
                "read_pak_file_fn": lambda p, e: "",
            }
            first = sm.sync_modpack(**kwargs)
            self.assertEqual(len(calls), 2)

            # Another non-quest mod: new pak set, same quest inputs.
            with open(os.path.join(mods_dir, "b_other_P.pak"), "wb") as fh:
                fh.write(b"y" * 2048)
            calls.clear()
            second = sm.sync_modpack(**kwargs)
            self.assertNotEqual(second["pak_sig"], first["pak_sig"])
            self.assertEqual(second["quest_input_sha16"], first["quest_input_sha16"])
            self.assertEqual(len(calls), 1)
            self.assertTrue(second["delta_empty"])

            # The vanilla quest data it was found empty against changed: evaluate again.
            with open(os.path.join(mods_dir, "c_more_P.pak"), "wb") as fh:
                fh.write(b"z" * 2048)
            st = os.stat(quest)
            os.utime(quest, ns=(st.st_atime_ns, st.st_mtime_ns + 10**9))
            calls.clear()
            sm.sync_modpack(**kwargs)
            self.assertEqual(len(calls), 2)
            self.assertIn("--delta-out", calls[1])

    def test_quest_input_sha16_hashes_raw_cfg_bin_bytes(self):
        entry = (
            "Stalker2/Content/GameLite/GameData/QuestNodePrototypes/E01_MQ01.cfg.bin"
        )
        with tempfile.TemporaryDirectory() as td:
            _, mods_dir, mod_dir = self._setup(td)

            def digest(payload):
                return sm.quest_input_sha16(
                    mods_dir, mod_dir, lambda p: [entry], lambda p, e: payload
                )

            self.assertNotEqual(digest(b"\x80\xfe"), digest(b"\x81\xff"))
            self.assertNotEqual(digest(b"a\r\nb"), digest(b"a\nb"))

    def test_default_pak_bytes_reader_returns_raw_payload(self):
        raw = b"\xff\x80\r\n"
        seen = {}

        def fake_run(args, **kw):
            seen.update(kw)
            return subprocess.CompletedProcess(args, 0, stdout=raw, stderr=b"")

        with mock.patch.object(sm.subprocess, "run", side_effect=fake_run):
            got = sm._default_read_pak_bytes("repak")("a.pak", "E01_MQ01.cfg.bin")
        self.assertEqual(got, raw)
        self.assertFalse(seen.get("text", False))

    def test_no_pak_records_quest_digest_in_manifest(self):
        with tempfile.TemporaryDirectory() as td:
            game_dir, mods_dir, mod_dir = self._setup(td)
            delta = os.path.join(mods_dir, self.DELTA)
            with open(delta, "wb") as fh:
                fh.write(b"KEEP")
            calls = []
            res = sm.sync_modpack(
                game_dir=game_dir,
                mods_dir=mods_dir,
                mod_dir=mod_dir,
                runner=self._runner(calls),
                list_pak_fn=lambda p: [self.QUEST],
                read_pak_file_fn=lambda p, e: "x",
                no_pak=True,
            )
            self.assertEqual(len(calls), 1)
            self.assertFalse(res["quest_pak_rebuilt"])
            self.assertTrue(res["quest_input_sha16"])
            with open(delta, "rb") as fh:
                self.assertEqual(fh.read(), b"KEEP")
            manifest = sm.read_pack_manifest(
                os.path.join(res["overlay_out"], "pack_manifest.txt")
            )
            self.assertEqual(
                manifest.get("quest_input_sha16"), res["quest_input_sha16"]
            )


class TestModDeltaStage(unittest.TestCase):
    """gen_pak.generate_delta_stage: only changed quest nodes and new faction relations."""

    VANILLA_QUEST = (
        "N1 : struct.begin\n"
        "   SID = N1\n"
        "   QuestSID = SQ01\n"
        "   NodeType = EQuestNodeType::SetJournal\n"
        "   JournalQuestSID = SQ01\n"
        "   JournalQuestStageSID = SQ01_Stage1\n"
        "   JournalAction = EJournalAction::Start\n"
        "struct.end\n"
        "rootgraph_OnTickEvent_5 : struct.begin\n"
        "   SID = rootgraph_OnTickEvent_5\n"
        "   QuestSID = SQ02\n"
        "   NodeType = EQuestNodeType::SendSignal\n"
        "struct.end\n"
    )
    MOD_QUEST = VANILLA_QUEST.replace("SQ01_Stage1", "SQ01_Stage2") + (
        "N2 : struct.begin\n"
        "   SID = N2\n"
        "   QuestSID = SQ03\n"
        "   NodeType = EQuestNodeType::SendSignal\n"
        "struct.end\n"
    )
    RELATION = (
        "Default : struct.begin\n"
        "   SID = Default\n"
        "   Factions : struct.begin\n"
        "      Humanoid =\n"
        "      Player =\n"
        "   struct.end\n"
        "struct.end\n"
    )
    MOD_RELATION = RELATION.replace(
        "      Player =\n", "      Player =\n      NewFaction =\n"
    )

    @staticmethod
    def _gamedata(root, quest, relation):
        qnp = os.path.join(root, "QuestNodePrototypes")
        os.makedirs(qnp)
        with open(
            os.path.join(qnp, "a.cfg"), "w", encoding="utf-8", newline="\n"
        ) as fh:
            fh.write(quest)
        with open(
            os.path.join(root, "RelationPrototypes.cfg"),
            "w",
            encoding="utf-8",
            newline="\n",
        ) as fh:
            fh.write(relation)
        return root

    @staticmethod
    def _staged_files(stage):
        out = []
        for root, _dirs, files in os.walk(stage):
            out += [os.path.relpath(os.path.join(root, f), stage) for f in files]
        return out

    def test_delta_stage_holds_only_changed_nodes_and_new_factions(self):
        with tempfile.TemporaryDirectory() as td:
            vanilla = self._gamedata(
                os.path.join(td, "vanilla"), self.VANILLA_QUEST, self.RELATION
            )
            mod = self._gamedata(
                os.path.join(td, "mod"), self.MOD_QUEST, self.MOD_RELATION
            )
            stage = os.path.join(td, "stage")
            os.makedirs(stage)
            nodes, factions = gen_pak.generate_delta_stage(
                mod, vanilla, stage, pak_sig="abc123", quest_input_sha16="ffff"
            )
            # Each changed node emits one observer and one replay block.
            self.assertEqual((nodes, factions), (4, 1))

            staged = self._staged_files(stage)
            meta_rel = os.path.normpath(gen_pak.MOD_META_REL)
            for rel in staged:
                self.assertTrue(
                    os.path.basename(rel).startswith("zzzzzz_zMod_") or rel == meta_rel,
                    rel,
                )
            sids = set()
            for rel in staged:
                if "QuestNodePrototypes" in rel:
                    with open(os.path.join(stage, rel), encoding="utf-8") as fh:
                        sids |= {
                            ln.split("=", 1)[1].strip()
                            for ln in fh
                            if ln.strip().startswith("SID =")
                        }
            self.assertEqual({s.split("_", 1)[0] for s in sids}, {"N1", "N2"})
            self.assertFalse(any("rootgraph" in s for s in sids))

            rel_path = os.path.join(
                stage,
                gen_pak.GAMEDATA_REL,
                "RelationPrototypes",
                gen_pak.DELTA_RELATION_NAME,
            )
            with open(rel_path, encoding="utf-8") as fh:
                rel_text = fh.read()
            self.assertIn("NolaPuppet<->NewFaction = 0", rel_text)
            self.assertNotIn("Humanoid", rel_text)

            with open(
                os.path.join(stage, gen_pak.MOD_META_REL), encoding="utf-8"
            ) as fh:
                meta = fh.read()
            for line in (
                "mod_delta=1\n",
                "pak_sig=abc123\n",
                "quest_input_sha16=ffff\n",
                "delta_nodes=4\n",
                "delta_factions=1\n",
            ):
                self.assertIn(line, meta)

    def test_unchanged_gamedata_stages_nothing(self):
        with tempfile.TemporaryDirectory() as td:
            vanilla = self._gamedata(
                os.path.join(td, "vanilla"), self.VANILLA_QUEST, self.RELATION
            )
            mod = self._gamedata(
                os.path.join(td, "mod"), self.VANILLA_QUEST, self.RELATION
            )
            stage = os.path.join(td, "stage")
            os.makedirs(stage)
            self.assertEqual(gen_pak.generate_delta_stage(mod, vanilla, stage), (0, 0))
            self.assertEqual(self._staged_files(stage), [])


class TestModOverlayStrayEndSummary(unittest.TestCase):
    CFG = (
        "A : struct.begin\n"
        "  SID = A\n"
        "struct.end\n"
        "struct.end\n"
        "struct.end\n"
        "B : struct.begin\n"
        "  SID = B\n"
        "struct.end\n"
    )

    def test_stray_struct_end_collapses_to_one_summary(self):
        import contextlib
        import io

        buf = io.StringIO()
        with contextlib.redirect_stderr(buf):
            blocks = list(mo.parse_cfg_text(self.CFG, source="mod.cfg"))
        out = buf.getvalue()
        self.assertEqual(len(blocks), 2)
        self.assertEqual(out.count("stray struct.end"), 1)
        self.assertIn("mod.cfg: 2 stray struct.end line(s)", out)
        self.assertIn("first at line 4", out)

    def test_warn_false_is_silent(self):
        import contextlib
        import io

        buf = io.StringIO()
        with contextlib.redirect_stderr(buf):
            list(mo.parse_cfg_text(self.CFG, source="mod.cfg", warn=False))
        self.assertEqual(buf.getvalue(), "")


class TestBuildRegistry(unittest.TestCase):
    """tests/test_build.py must resolve every target the suites name."""

    @staticmethod
    def _build_steps():
        with open(os.path.join(TESTS, "suites.tsv"), encoding="utf-8") as f:
            rows = [line.rstrip("\n").split("\t") for line in f][1:]
        for row in rows:
            for step in row[4].split(" ;; "):
                parts = step.split()
                if len(parts) >= 2 and parts[0] == "build":
                    yield row[0], parts[1]

    def test_every_suite_build_step_resolves(self):
        steps = list(self._build_steps())
        self.assertTrue(steps)
        for suite, token in steps:
            with self.subTest(suite=suite, target=token):
                tb.lookup(token)

    def test_build_inputs_exist_on_disk(self):
        for suite, token in self._build_steps():
            for rel in tb.inputs(token):
                with self.subTest(suite=suite, target=token, path=rel):
                    self.assertTrue(os.path.isfile(os.path.join(tb.REPO, rel)))

    def test_aliases_resolve_to_their_targets(self):
        self.assertTrue(tb.ALIASES)
        for alias, target in tb.ALIASES.items():
            with self.subTest(alias=alias):
                self.assertEqual(tb.lookup(alias), tb.lookup(target))

    def test_object_cache_key_follows_source_and_flags(self):
        tdir = tb.REPO / "tests" / "bodies"

        def obj(flags):
            return tb._cc_edge("test_hold.cpp", tdir, flags, False)[1]

        base = obj(["/O2", "/DX=1"])
        self.assertEqual(base, obj(["/O2", "/DX=1"]))
        for other in (
            ["/O2", "/DX=2"],
            ["/Od", "/DX=1"],
            ["/O2", "/DX=1", "/fsanitize=address"],
        ):
            with self.subTest(flags=other):
                self.assertNotEqual(base, obj(other))

    def test_parallel_and_banner_flags_do_not_change_object_cache(self):
        tdir = tb.REPO / "tests" / "bodies"

        def obj(*extra):
            products = {}
            tb._cl_edges(
                ["cl", "/nologo", *extra, "/c", "/O2", "test_hold.cpp"], tdir, products
            )
            return next(iter(products.values()))[0]

        base = obj()
        self.assertEqual(base, obj("/MP4"))
        self.assertEqual(base, obj("/MP16"))

    def test_generated_out_files_are_not_inputs(self):
        self.assertNotIn(
            "tests/natlayer/out/ue4ss_stub.c", tb.inputs("natlayer/build_test")
        )

    def test_coverage_argv_leaves_syntax_only_compiles_alone(self):
        argv = ["cl", "/nologo", "/Zs", "/W3", "/Isrc", "src\\s2m_lock.cpp"]
        with mock.patch.dict(os.environ, {"NOLA_TEST_COV": "1"}):
            self.assertEqual(tb._coverage_argv(argv), argv)

    def test_coverage_argv_pins_pdb_beside_object_dir_with_fs(self):
        with mock.patch.dict(os.environ, {"NOLA_TEST_COV": "1"}):
            out = tb._coverage_argv(["cl", "/nologo", "/MP", "/c", "/Foout\\", "a.cpp"])
        self.assertIn("/Zi", out)
        self.assertIn("/FS", out)
        self.assertIn("/MP", out)
        self.assertIn("/Fd" + os.path.join("out\\", "a.pdb"), out)
        self.assertNotIn("/DEBUG", out)

    def test_coverage_argv_names_pdb_after_fe_output(self):
        with mock.patch.dict(os.environ, {"NOLA_TEST_COV": "1"}):
            out = tb._coverage_argv(["cl", "/nologo", "/Feout\\t.exe", "t.cpp"])
        self.assertIn("/Fd" + os.path.splitext("out\\t.exe")[0] + ".pdb", out)
        self.assertIn("/DEBUG", out)


class TestCheckCiDataPragmasAndTags(unittest.TestCase):
    """check_ci_data rejects linker alternate-name pragmas in headers and view0 broadcast tags."""

    PRAGMA = '#pragma comment(linker, "/alternatename:s2x_foo=s2x_foo_none")\n'

    def _src_dir(self, files):
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        for name, text in files.items():
            with open(os.path.join(td.name, name), "w", encoding="utf-8") as fh:
                fh.write(text)
        return td.name

    def test_alternatename_in_header_rejected_even_once(self):
        src = self._src_dir({"s2x_thing.h": self.PRAGMA})
        errs = cci.check_alternatename_pragmas(src)
        self.assertTrue(any("s2x_thing.h" in e for e in errs), errs)

    def test_extern_c_declaration_in_cpp_rejected(self):
        for text in (
            'extern "C" bool s2x_foo(int a);\n',
            'extern "C"\n{\n    void s2x_foo();\n}\n',
            'extern "C" void s2x_foo(bool (*fn)(int, double *),\n                        int tail);\n',
            'extern "C"\n{\n    void s2x_bar()\n    {\n    }\n    int s2x_foo(int);\n}\n',
            'extern "C"\n{\n    const char *k = "}";\n    int s2x_foo(int);\n}\n',
            'extern "C"\n{\n    const char *k = "{";\n    int s2x_foo(int);\n}\n',
            "extern \"C\"\n{\n    char a = '}';\n    char b = '{';\n    int s2x_foo(int);\n}\n",
            'extern "C"\n{\n    const char *k = R"x(} { ")x";\n    int s2x_foo(int);\n}\n',
            'extern "C"\n{\n    const char *k = "a\\"}";\n    int s2x_foo(int);\n}\n',
            'extern "C"\n{\n    /* } */ int a = 1\'000;\n    int s2x_foo(int);\n}\n',
            "constexpr int n = 1'000'000;\n// it's fine\n"
            '#define KEEP(x) x\nextern "C" void s2x_foo(int);\n',
            '#define A \\\n    1\nextern "C" void s2x_foo(int);\n',
            'extern "C" /* c */ void s2x_foo(int);\n',
        ):
            errs = cci.check_extern_c_decls(self._src_dir({"a.cpp": text}))
            self.assertTrue(
                len(errs) == 1 and "a.cpp" in errs[0] and "s2x_foo" in errs[0],
                (text, errs),
            )

    def test_extern_c_definitions_and_headers_accepted(self):
        src = self._src_dir(
            {
                "a.cpp": 'extern "C" bool s2x_foo(int a)\n{\n    return a;\n}\n'
                'extern "C"\n{\n    void s2x_bar()\n    {\n        helper();\n    }\n}\n'
                '// extern "C" void s2x_commented();\n'
                'const char *k = R"(extern "C" void s2x_raw();)";\n'
                'extern "C" void s2x_baz(const char *)\n{\n}\n',
                "a.h": 'extern "C" bool s2x_foo(int a);\n',
            }
        )
        self.assertEqual(cci.check_extern_c_decls(src), [])

    def test_extern_c_scanner_ignores_literals_comments_and_macros(self):
        for text in (
            # a digit separator is not a character literal, so the comment stays a comment
            "constexpr int n = 1'000;\n// don't: extern \"C\" void s2x_c();\n",
            "constexpr int n = 0x1'F;\n// extern \"C\" void s2x_c();\n/* ' */\n",
            # a continued macro body is one preprocessor line
            '#define DECL \\\n    extern "C" void s2x_m(int)\n',
            '#if 1 // extern "C" void s2x_m();\n#endif\n',
            # braces inside literals never change the block depth
            'extern "C"\n{\n    const char *k = "{";\n}\nvoid f() { extern_free(); }\n',
            "extern \"C\"\n{\n}\nchar c = '}';\nvoid g(int);\n",
            'const char *a = "extern \\"C\\" void s2x_s();";\n',
            'const char *a = u8"x" "extern \\"C\\" void s2x_s();";\n',
            'const char *a = LR"(\nextern "C" void s2x_s();\n)";\n',
            '// line comment continued \\\nextern "C" void s2x_c();\n',
            'int tag = 1;\nextern "C" void s2x_d(void)\n{\n}\n',
        ):
            errs = cci.check_extern_c_decls(self._src_dir({"a.cpp": text}))
            self.assertEqual(errs, [], text)

    def test_extern_c_blanking_handles_crlf_continuations(self):
        text = '#define DECL \\\r\n    extern "C" void s2x_m(int)\r\nint x;\r\n'
        blank = cci._blank_code_noise(text)
        self.assertEqual(blank.strip(), "int x;")
        self.assertEqual(cci._extern_c_decls(blank), [])

    def test_extern_c_blanking_keeps_offsets(self):
        text = (
            '#define M(x) \\\n  x \'"\'\nconst char *s = "{\\"}";\n'
            "int n = 1'0; /* c\n */ int m;\n"
        )
        blank = cci._blank_code_noise(text)
        self.assertEqual(len(blank), len(text))
        self.assertEqual(blank.count("\n"), text.count("\n"))
        self.assertNotIn("{", blank)
        self.assertIn("int m;", blank)

    def test_duplicate_alternatename_rejected(self):
        src = self._src_dir({"a.cpp": self.PRAGMA, "b.cpp": self.PRAGMA})
        errs = cci.check_alternatename_pragmas(src)
        self.assertTrue(any("s2x_foo" in e and "2 times" in e for e in errs), errs)

    def test_view0_target_only_broadcast_own_tag_rejected(self):
        src = self._src_dir(
            {"x.cpp": 'own_tag(Mod::x0, "T1", [] { return std::string(); });\n'}
        )
        rows = [
            "k1\tk2\tt\tv",
            "sT1\tsmodule\ts\tsession",
            "sT1\tsfrom\ts\thost",
            "sT1\tsscope\ts\thost",
            "sT1\tsrelay\ti\t0",
            "sT1\tsrule\ts\tview0_target_only",
            "sT1\tslane\ti\t0",
        ]
        tsv = os.path.join(src, "mc_tags.tsv")
        with open(tsv, "w", encoding="utf-8", newline="") as fh:
            fh.write("\n".join(rows) + "\n")
        with contextlib.redirect_stdout(io.StringIO()):
            errs = cci.check_mc_tags_tsv(tsv, src)
        self.assertTrue(any("T1" in e and "broadcast own_tag" in e for e in errs), errs)


class TestCheckCiDataBuildchk(unittest.TestCase):
    """check_ci_data: buildchk.tsv and s2x_buildchk_tab.inc must carry every hooks.tsv row."""

    HOOKS = (
        "#exe\tbuild=7\tts=0000abcd\n"
        "name\tkind\trva\tat\taob\tpro\tvia\tval\tfn\tuse\tbuild\tfeature\n"
        "a.one\tcall\t1000\t\t56 48 83 EC\t\t\t\t\t\t7\tf1\n"
        "a.two\tread\t2000\t1100\t48 8B 05 ?? ?? ?? ??\t\trip:3:7\t\t\t\t7\tf2\n"
    )
    BUILDCHK = (
        "#exe\tts=0000abcd\ttextvs=1\tver=1.0.0.0\tbuild=7\n"
        "name\trva\tat\tsrc\tpattern\n"
        "a.one\t1000\t1000\tmanifest:f1\t56 48 83 EC\n"
        "a.two\t2000\t1100\tmanifest:f2\t48 8B 05 ?? ?? ?? ??\n"
        "s2x_src\t3000\t3000\ts2x_src.cpp\t90 90 90 90\n"
    )
    INC = (
        "static const uint32_t kBcTs = 0x0000abcd;\n"
        "static const uint32_t kBcTextVs = 0x1;\n"
        'static const char kBcVer[] = "1.0.0.0";\n'
        'static const char kBcBuild[] = "7";\n'
        "static const bchk::Sig kBcSigs[] = {\n"
        '    {R"(a.one)", 0x1000, "56 48 83 EC", true},\n'
        '    {R"(a.two)", 0x1100, "48 8B 05 ?? ?? ?? ??", true},\n'
        '    {R"(s2x_src)", 0x3000, "90 90 90 90", false},\n'
        "};\n"
    )

    def errs(self, hooks=None, buildchk=None, inc=None):
        return cci.check_buildchk_tsv(
            self.HOOKS if hooks is None else hooks,
            self.BUILDCHK if buildchk is None else buildchk,
            self.INC if inc is None else inc,
        )

    def test_consistent_tables_pass(self):
        self.assertEqual(self.errs(), [])

    def test_hooks_row_without_regeneration_rejected(self):
        extra = self.HOOKS + "a.new\tcall\t4000\t\t90 90\t\t\t\t\t\t7\tf3\n"
        errs = self.errs(hooks=extra)
        self.assertTrue(any("a.new" in e for e in errs), errs)

    def test_edited_hooks_pattern_rejected(self):
        errs = self.errs(hooks=self.HOOKS.replace("56 48 83 EC", "56 48 83 ED"))
        self.assertTrue(any("a.one" in e and "pattern" in e for e in errs), errs)

    def test_crlf_inc_and_non_hex_build_tag(self):
        hooks = self.HOOKS.replace("build=7", "build=7b-rc1")
        buildchk = self.BUILDCHK.replace("build=7", "build=7b-rc1")
        inc = self.INC.replace('"7"', '"7b-rc1"')
        self.assertEqual(self.errs(hooks, buildchk, inc), [])
        self.assertEqual(self.errs(hooks, buildchk, inc.replace("\n", "\r\n")), [])
        errs = self.errs(hooks, buildchk, inc.replace("7b-rc1", "7b-rc2"))
        self.assertTrue(any("kBcBuild" in e for e in errs), errs)

    def test_stale_inc_and_header_rejected(self):
        errs = self.errs(inc=self.INC.replace("0x1100", "0x1101"))
        self.assertTrue(any("tab.inc differs" in e for e in errs), errs)
        errs = self.errs(hooks=self.HOOKS.replace("ts=0000abcd", "ts=0000abce"))
        self.assertTrue(any("ts=" in e for e in errs), errs)


class TestCheckCiDataOverlayAndFlagMarks(unittest.TestCase):
    """check_ci_data: embedded tables need a schema_for() entry, FLAGS.md marks follow the hc column."""

    RC = (
        'FOO_TSV RCDATA "..\\\\data\\\\foo.tsv"\n'
        'BAR_TSV RCDATA "..\\\\data\\\\bar.tsv"\n'
        'FLAGS_TSV RCDATA "..\\\\data\\\\flags.tsv"\n'
    )
    HEADER = (
        "inline Schema schema_for(std::string_view name)\n"
        "{\n"
        "    std::string low = ascii_lower(name);\n"
        "    // bar.tsv is mentioned here only in a comment\n"
        '    if (low == "flags.tsv" || low == "foo.tsv")\n'
        "        return {Mode::Deny, 0, false};\n"
        "    return {Mode::FullReplace, 0, false};\n"
        "}\n"
    )

    def _write(self, td, name, text):
        path = os.path.join(td, name)
        with open(path, "w", encoding="utf-8", newline="") as fh:
            fh.write(text)
        return path

    def _schema_errs(self, header, exempt=frozenset()):
        with tempfile.TemporaryDirectory() as td:
            rc = self._write(td, "s2x_data.rc", self.RC)
            hdr = self._write(td, "s2x_overlay_logic.h", header)
            with contextlib.redirect_stdout(io.StringIO()):
                return cci.check_overlay_schema(rc, hdr, exempt)

    def test_embedded_table_without_schema_entry_rejected(self):
        errs = self._schema_errs(self.HEADER)
        self.assertEqual(len(errs), 1, errs)
        self.assertIn("'bar.tsv'", errs[0])

    def test_comment_mention_is_not_an_entry(self):
        errs = self._schema_errs(self.HEADER.replace('foo.tsv"', 'qux.tsv"'))
        self.assertTrue(any("'bar.tsv'" in e for e in errs), errs)
        self.assertTrue(any("'foo.tsv'" in e for e in errs), errs)

    def test_listed_full_replace_table_passes_and_stale_exemptions_fail(self):
        self.assertEqual(self._schema_errs(self.HEADER, frozenset(("bar.tsv",))), [])
        errs = self._schema_errs(self.HEADER, frozenset(("bar.tsv", "gone.tsv")))
        self.assertEqual(len(errs), 1, errs)
        self.assertIn("'gone.tsv'", errs[0])
        errs = self._schema_errs(self.HEADER, frozenset(("bar.tsv", "foo.tsv")))
        self.assertEqual(len(errs), 1, errs)
        self.assertIn("'foo.tsv'", errs[0])

    def test_real_tree_tables_are_all_covered(self):
        with contextlib.redirect_stdout(io.StringIO()):
            errs = cci.check_overlay_schema(
                os.path.join(REPO, "src", "s2x_data.rc"),
                os.path.join(REPO, "src", "s2x_overlay_logic.h"),
            )
        self.assertEqual(errs, [])

    FLAGS_HEAD = "key\ttype\tdefault\trole_host\trole_client\tscope\thc\tprivate\n"
    LINK = "\U0001f517"

    def _mark_errs(self, rows, doc):
        with tempfile.TemporaryDirectory() as td:
            tsv = self._write(
                td,
                "flags.tsv",
                self.FLAGS_HEAD
                + "".join(f"{k}\ti\t1\t\t\tuser\t{hc}\t0\n" for k, hc in rows),
            )
            md = self._write(td, "FLAGS.md", doc)
            with contextlib.redirect_stdout(io.StringIO()):
                return cci.check_flags_hc_marks(tsv, md)

    def test_unmarked_host_controlled_flag_rejected(self):
        errs = self._mark_errs([("aaa", 1)], "| `aaa` | `1` | text |\n")
        self.assertEqual(len(errs), 1, errs)
        self.assertIn("'aaa'", errs[0])

    def test_marked_local_flag_rejected(self):
        errs = self._mark_errs([("bbb", 0)], f"| `bbb` {self.LINK} | `1` | text |\n")
        self.assertEqual(len(errs), 1, errs)
        self.assertIn("'bbb'", errs[0])

    def test_mark_in_description_cell_does_not_count(self):
        doc = (
            f"| `ccc` | `1` | sends the {self.LINK} settings |\n"
            f"| `ddd` {self.LINK} | `1` | text |\n"
        )
        self.assertEqual(self._mark_errs([("ccc", 0), ("ddd", 1)], doc), [])

    def test_real_tree_marks_match_hc(self):
        with contextlib.redirect_stdout(io.StringIO()):
            errs = cci.check_flags_hc_marks(
                os.path.join(REPO, "data", "flags.tsv"), os.path.join(REPO, "FLAGS.md")
            )
        self.assertEqual(errs, [])


class TestBuildParity(unittest.TestCase):
    """tests/test_build.py: MSVC flag parity, opt-in coverage flags, clang ASan lookup."""

    TDIR = tb.REPO / "tests" / "mod_overlay"

    def _cl(self, cov, *args):
        with mock.patch.dict(os.environ, {"NOLA_TEST_COV": cov}):
            return tb.cl(*args).argv

    def _compile_edges(self, argv):
        edges, _ = tb._cl_edges(argv, self.TDIR, {})
        return edges

    def test_msvc_objects_compile_with_avx2(self):
        argv = self._cl("0", *tb.BASE, "/c", "/Od", "/Fo:out\\", "test_det_cfg.cpp")
        self.assertIn("/arch:AVX2", self._compile_edges(argv)[0].cmd.split())

    def test_coverage_env_adds_debug_flags_and_separate_objects(self):
        args = (*tb.BASE, "/O2", "/Fo:out\\", "/Fe:out\\t.exe", "test_det_cfg.cpp")
        off = self._cl("0", *args)
        on = self._cl("1", *args)
        self.assertNotIn("/Zi", off)
        self.assertNotIn("/DEBUG", off)
        for flag in ("/Od", "/Zi", "/DEBUG"):
            self.assertIn(flag, on)
        self.assertNotIn("/O2", on)
        self.assertNotEqual(
            self._compile_edges(off)[0].outs, self._compile_edges(on)[0].outs
        )

    def test_asan_dll_is_found_in_any_clang_version_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            for ver in ("9", "19"):
                win = os.path.join(tmp, "lib", "clang", ver, "lib", "windows")
                os.makedirs(win)
                with open(os.path.join(win, "clang_rt.asan_dynamic-x86_64.dll"), "wb"):
                    pass
            with mock.patch.dict(os.environ, {"NOLA_LLVM": tmp}):
                found = tb._find_clang_asan_dll(None)
        self.assertIsNotNone(found)
        self.assertEqual(found.parts[-4], "19")


GUID_RAW = bytes(range(16))
GUID_HEX = "030201000504070608090A0B0C0D0E0F"


def _pe_with_rsds(guid_raw, age, pdb_name):
    """Minimal PE32+ image whose debug directory holds one CodeView RSDS record."""
    rsds = b"RSDS" + guid_raw + struct.pack("<I", age) + pdb_name.encode() + b"\0"
    dbg = struct.pack("<IIHHIIII", 0, 0, 0, 0, 2, len(rsds), 0, 0x240)
    image = bytearray(0x240 + len(rsds))
    image[0:2] = b"MZ"
    struct.pack_into("<I", image, 0x3C, 0x40)
    image[0x40:0x44] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", image, 0x44, 0x8664, 1, 0, 0, 0, 240, 0x2022)
    struct.pack_into("<H", image, 0x58, 0x20B)
    struct.pack_into("<I", image, 0x58 + 108, 16)
    struct.pack_into("<II", image, 0x58 + 112 + 6 * 8, 0x1000, len(dbg))
    struct.pack_into(
        "<8sIIIIIIHHI",
        image,
        0x148,
        b".rdata",
        0x200,
        0x1000,
        0x200,
        0x200,
        0,
        0,
        0,
        0,
        0x40000040,
    )
    image[0x200 : 0x200 + len(dbg)] = dbg
    image[0x240 : 0x240 + len(rsds)] = rsds
    return bytes(image)


def _msf_pdb(guid_raw, age):
    """Minimal MSF 7.00 PDB: superblock, a one-block directory, and the PDB info stream."""

    def pad(b):
        return b.ljust(512, b"\0")

    stream1 = struct.pack("<III", 20000404, 0, age) + guid_raw
    directory = struct.pack("<IIII", 2, 0, len(stream1), 4)
    superblock = b"Microsoft C/C++ MSF 7.00\r\n\x1aDS\x00\x00\x00" + struct.pack(
        "<6I", 512, 1, 5, len(directory), 0, 2
    )
    return b"".join(
        pad(b)
        for b in (
            superblock,
            b"",
            struct.pack("<I", 3),
            directory,
            stream1,
        )
    )


class TestBundleSupport(unittest.TestCase):
    def test_redact_text_scrubs_identifiers_and_keeps_event_structure(self):
        text = (
            r"[12:00:01] [NOLA] seh.fault seq=7 rip=0x180001a2b "
            r"C:\Users\alice\AppData\Local\Stalker2 steam=76561198012345678 "
            "peer=203.0.113.42:7777 bind=127.0.0.1 any=0.0.0.0 "
            "puid=0002abcdef0123456789abcdef012345"
        )
        out = bs.redact_text(text, extra_names=["alice"])
        for leak in ("alice", "76561198012345678", "203.0.113.42", "0002abcdef"):
            self.assertNotIn(leak, out)
        self.assertIn(r"<USER_DIR>\AppData\Local\Stalker2", out)
        self.assertIn("<STEAM_ID>", out)
        self.assertIn("<IP>:7777", out)
        self.assertIn("bind=127.0.0.1", out)
        self.assertIn("any=0.0.0.0", out)
        self.assertIn("puid=<REDACTED>", out)
        self.assertIn("[12:00:01] [NOLA] seh.fault seq=7 rip=0x180001a2b", out)

    def test_ipv6_redacted_but_loopback_and_clock_times_kept(self):
        out = bs.redact_text("addr=2001:db8::1 lo=::1 t=12:34:56.789")
        self.assertNotIn("2001:db8::1", out)
        self.assertIn("<IPV6>", out)
        self.assertIn("lo=::1", out)
        self.assertIn("t=12:34:56.789", out)

    def test_spaced_user_path_and_unc_are_redacted(self):
        out = bs.redact_text(
            r"open C:\Users\Alice Smith\Documents\nola.log via \\fileserver\share\dump.log ok"
        )
        self.assertNotIn("Alice Smith", out)
        self.assertNotIn("fileserver", out)
        self.assertIn(r"<USER_DIR>\Documents\nola.log", out)
        self.assertIn("<UNC_PATH> ok", out)

    def test_unc_path_keeps_json_quoting(self):
        out = bs.redact_text(r'{"path": "\\\\fileserver\\share\\x.log", "ok": 1}')
        self.assertEqual(out, r'{"path": "<UNC_PATH>", "ok": 1}')

    def test_netpeer_redacted_but_loopback_endpoints_kept(self):
        out = bs.redact_text(
            "netpeer=198.51.100.7:7777 netpeer=gw.example.net netpeer=localhost netpeer=127.0.0.1:7777"
        )
        self.assertEqual(
            out,
            "netpeer=<REDACTED> netpeer=<REDACTED> netpeer=localhost netpeer=127.0.0.1:7777",
        )

    def test_steamid3_and_email_redacted(self):
        out = bs.redact_text("owner [U:1:123456789] contact ops@example.org")
        self.assertEqual(out, "owner <STEAM_ID> contact <EMAIL>")

    def test_bearer_and_quoted_credentials_redacted_whole(self):
        jwt = "eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.c2lnbmF0dXJl"
        out = bs.redact_text(
            f'token="Bearer {jwt}" Authorization: Bearer {jwt} raw Bearer {jwt} puid="a b c"'
        )
        self.assertNotIn("eyJ", out)
        self.assertNotIn("c2lnbmF0", out)
        self.assertIn('token="<REDACTED>"', out)
        self.assertIn('puid="<REDACTED>"', out)
        self.assertIn("Authorization: <REDACTED>", out)

    def test_collect_bundle_zips_redacted_logs_without_raw_identifiers(self):
        with tempfile.TemporaryDirectory() as tmp:
            ue4ss = os.path.join(tmp, "ue4ss")
            os.makedirs(os.path.join(ue4ss, "logs"))
            saved = os.path.join(tmp, "saved")
            os.makedirs(saved)
            with open(os.path.join(ue4ss, "UE4SS.log"), "w", encoding="utf-8") as f:
                f.write(
                    "[12:00:01] load C:\\Users\\alice\\Documents from 203.0.113.42\n"
                )
            with open(
                os.path.join(ue4ss, "logs", "nola.log"), "w", encoding="utf-8"
            ) as f:
                f.write(
                    "[12:00:02] [NOLA] alice steam=76561198012345678 peer=127.0.0.1 "
                    "puid=0002abcdef0123456789abcdef012345\n"
                )
            with open(os.path.join(saved, "flags.txt"), "w", encoding="utf-8") as f:
                f.write("nloglvl=2\n")
            with open(os.path.join(ue4ss, "crash.dmp"), "wb") as f:
                f.write(b"MDMP")
            out = os.path.join(tmp, "bundle.zip")
            res = bs.collect_bundle(
                out, ue4ss_dir=ue4ss, saved_dir=saved, extra_names=["alice"]
            )
            with zipfile.ZipFile(out) as z:
                names = set(z.namelist())
                blob = "\n".join(z.read(n).decode("utf-8") for n in names)
        self.assertEqual(res["files"], 3)
        self.assertEqual(
            names,
            {
                "ue4ss/UE4SS.log",
                "ue4ss-logs/nola.log",
                "saved/flags.txt",
                "bundle_summary.txt",
                "sha256.txt",
            },
        )
        for leak in ("alice", "203.0.113.42", "76561198012345678", "0002abcdef"):
            self.assertNotIn(leak, blob)
        self.assertIn("peer=127.0.0.1", blob)
        self.assertIn("[12:00:02] [NOLA]", blob)

    def test_collect_bundle_includes_and_redacts_nola_reports(self):
        with tempfile.TemporaryDirectory() as tmp:
            ue4ss = os.path.join(tmp, "ue4ss")
            os.makedirs(os.path.join(ue4ss, "logs"))
            report_path = os.path.join(ue4ss, "logs", "nola_report_1700000000.txt")
            with open(report_path, "w", encoding="utf-8") as f:
                f.write("# NOLA Support Report\npeer=203.0.113.55 user=alice\n")
            out = os.path.join(tmp, "bundle.zip")
            bs.collect_bundle(out, ue4ss_dir=ue4ss, extra_names=["alice"])
            with zipfile.ZipFile(out) as z:
                names = set(z.namelist())
                self.assertIn("ue4ss-logs/nola_report_1700000000.txt", names)
                body = z.read("ue4ss-logs/nola_report_1700000000.txt").decode("utf-8")
        self.assertNotIn("203.0.113.55", body)
        self.assertNotIn("alice", body)
        self.assertIn("# NOLA Support Report", body)

    def test_bundle_copies_binary_members_byte_exact(self):
        frd = (
            b"NOLAFR1\x00\x80\xff\xfe\x00"
            + bytes(range(256))
            + b" C:\\Users\\alice\\mods"
        )
        bread = b"role=host\x00\x80\xff\xfe\x00crumb\x00\x00"
        with tempfile.TemporaryDirectory() as tmp:
            ue4ss = os.path.join(tmp, "ue4ss")
            os.makedirs(os.path.join(ue4ss, "logs"))
            saved = os.path.join(tmp, "saved")
            os.makedirs(saved)
            with open(
                os.path.join(ue4ss, "logs", "fr_host_7_20261210_crash.frd"), "wb"
            ) as f:
                f.write(frd)
            with open(os.path.join(saved, "nola_bread.bin"), "wb") as f:
                f.write(bread)
            out = os.path.join(tmp, "bundle.zip")
            res = bs.collect_bundle(
                out, ue4ss_dir=ue4ss, saved_dir=saved, extra_names=["alice"]
            )
            with zipfile.ZipFile(out) as z:
                members = {n: z.read(n) for n in z.namelist() if n != "sha256.txt"}
                manifest = z.read("sha256.txt").decode("utf-8")
        self.assertEqual(res["files"], 2)
        self.assertEqual(
            set(members),
            {
                "ue4ss-logs/fr_host_7_20261210_crash.frd",
                "saved/nola_bread.bin",
                "bundle_summary.txt",
            },
        )
        self.assertEqual(members["ue4ss-logs/fr_host_7_20261210_crash.frd"], frd)
        self.assertEqual(members["saved/nola_bread.bin"], bread)
        rows = {}
        for line in manifest.splitlines():
            digest, size, arc = line.split("  ", 2)
            rows[arc] = (digest, int(size))
        self.assertEqual(set(rows), set(members))
        for arc, data in members.items():
            self.assertEqual(rows[arc], (hashlib.sha256(data).hexdigest(), len(data)))

    def test_include_saves_bundles_metadata_only_with_redacted_names(self):
        body = b"\x00SAVEBODY\x01"
        with tempfile.TemporaryDirectory() as tmp:
            ue4ss = os.path.join(tmp, "ue4ss")
            os.makedirs(ue4ss)
            saves = os.path.join(tmp, "Saved")
            os.makedirs(os.path.join(saves, "SaveGames", "alice"))
            with open(
                os.path.join(saves, "SaveGames", "alice", "slot1.sav"), "wb"
            ) as f:
                f.write(body)
            off = os.path.join(tmp, "off.zip")
            on = os.path.join(tmp, "on.zip")
            bs.collect_bundle(
                off, ue4ss_dir=ue4ss, saves_dir=saves, extra_names=["alice"]
            )
            bs.collect_bundle(
                on,
                ue4ss_dir=ue4ss,
                saves_dir=saves,
                include_saves=True,
                extra_names=["alice"],
            )
            with zipfile.ZipFile(off) as z:
                names_off = set(z.namelist())
            with zipfile.ZipFile(on) as z:
                names = set(z.namelist())
                index = z.read("saves/index.txt").decode("utf-8")
        self.assertNotIn("saves/index.txt", names_off)
        self.assertIn("saves/index.txt", names)
        self.assertFalse([n for n in names if n.endswith(".sav")])
        self.assertNotIn("alice", index)
        self.assertIn("SaveGames/<USER>/slot1.sav", index)
        self.assertIn(hashlib.sha256(body).hexdigest(), index)

    def test_netpeer_eospeers_steampeers_lists_redact_every_entry_but_loopback(self):
        out = bs.redact_text(
            "netpeer=203.0.113.5:7777,198.51.100.9:7777 rtt=12 "
            "netpeer=[::1]:7777 eospeers=EOS_A;EOS_B steampeers=76561198012345678"
        )
        self.assertEqual(
            out,
            "netpeer=<REDACTED>,<REDACTED> rtt=12 netpeer=[::1]:7777 "
            "eospeers=<REDACTED>;<REDACTED> steampeers=<REDACTED>",
        )

    def test_forward_unc_needs_a_path_boundary_and_onedrive_org_is_redacted(self):
        out = bs.redact_text(
            "see http://example.org/a open //corpfs/share/file "
            r"C:\Users\Alice Smith\OneDrive - Contoso Corp\Docs"
        )
        self.assertIn("http://example.org/a", out)
        self.assertNotIn("corpfs", out)
        self.assertNotIn("Contoso", out)
        self.assertIn(r"<USER_DIR>\OneDrive - <ORG>\Docs", out)

    def test_puid_room_code_and_epic_account_are_redacted(self):
        out = bs.redact_text(
            "peer=0002abcdef0123456789abcdef012345 code=ABCD1234 "
            "code=0x0000c0000005 EpicAccountId=1234abcd "
            '{"EpicAccountId": "5678efgh"}'
        )
        for leak in ("0002abcdef", "ABCD1234", "1234abcd", "5678efgh"):
            self.assertNotIn(leak, out)
        self.assertIn("peer=<REDACTED>", out)
        self.assertIn("code=<REDACTED>", out)
        self.assertIn("code=0x0000c0000005", out)
        self.assertIn("EpicAccountId=<REDACTED>", out)
        self.assertIn('"EpicAccountId": "<REDACTED>"', out)

    def test_machine_name_is_redacted_as_a_whole_word_only(self):
        out = bs.redact_text(
            "at NOLA-TESTBOX ok NOLA-TESTBOXY", extra_hosts=["NOLA-TESTBOX"]
        )
        self.assertEqual(out, "at <HOST> ok NOLA-TESTBOXY")

    def test_production_layout_collects_sessions_bridge_and_pack_manifests(self):
        session = "20261211_120000_host"
        frd_name = "fr_host_1234_20261211_120000_digest.frd"
        frd = b"NOLAFR1\x00\x80\xff\xfe\x00" + bytes(range(256)) * 2
        ring = bytes((i * 37) & 0xFF for i in range(1024))
        bread = bytes((i * 131 + 7) & 0xFF for i in range(4096))
        log = (
            "[12:00:01] [NOLA] netpeer=127.0.0.1:7777,203.0.113.5:7777 host=NOLA-TESTBOX\n"
            "[12:00:01] [NOLA] netpeer=[::1]:7777\n"
            "[12:00:02] [NOLA] eospeers=0002abc0000000000000000000000001;EOSPEER2 "
            "steampeers=76561198012345678,76561198087654321\n"
            "[12:00:02] [NOLA] peer=0002abcdef0123456789abcdef012345 code=ABCD1234 "
            "EpicAccountId=1234abcd\n"
            '[12:00:02] [NOLA] {"EpicAccountId": "5678efgh"}\n'
            "[12:00:03] [NOLA] open //corpfs/share/file "
            "C:\\Users\\Alice Smith\\OneDrive - Contoso Corp\\Docs\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            bridge = os.path.join(tmp, "bridge")
            sess_dir = os.path.join(bridge, "nola_debug", "sessions", session)
            pack_dir = os.path.join(bridge, "pack_data", "deadbeef")
            os.makedirs(sess_dir)
            os.makedirs(pack_dir)
            for path, data in (
                (os.path.join(sess_dir, frd_name), frd),
                (os.path.join(sess_dir, "fr_1234.ring"), ring),
                (os.path.join(bridge, "nola_bread.bin"), bread),
            ):
                with open(path, "wb") as f:
                    f.write(data)
            with open(
                os.path.join(pack_dir, "pack_manifest.txt"), "w", encoding="utf-8"
            ) as f:
                f.write("sig=deadbeef pak=nola_pak\n")
            with open(os.path.join(bridge, "nola.log"), "w", encoding="utf-8") as f:
                f.write(log)
            out = os.path.join(tmp, "bundle.zip")
            res = bs.collect_bundle(
                out,
                ue4ss_dir=os.path.join(tmp, "no-ue4ss"),
                saved_dir=os.path.join(tmp, "no-saved"),
                bridge_dir=bridge,
                extra_names=["alice"],
                extra_hosts=["NOLA-TESTBOX"],
            )
            with zipfile.ZipFile(out) as z:
                members = {n: z.read(n) for n in z.namelist() if n != "sha256.txt"}
                manifest = z.read("sha256.txt").decode("utf-8")
        self.assertEqual(res["files"], 5)
        binaries = {
            f"nola_debug/sessions/{session}/{frd_name}": frd,
            f"nola_debug/sessions/{session}/fr_1234.ring": ring,
            "bridge/nola_bread.bin": bread,
        }
        for arc, data in binaries.items():
            with self.subTest(arc=arc):
                self.assertIn(arc, members)
                self.assertEqual(len(members[arc]), len(data))
                self.assertEqual(
                    hashlib.sha256(members[arc]).digest(), hashlib.sha256(data).digest()
                )
        self.assertIn("bridge/pack_data/deadbeef/pack_manifest.txt", members)
        text = members["bridge/nola.log"].decode("utf-8")
        for leak in (
            "203.0.113.5",
            "76561198012345678",
            "76561198087654321",
            "0002abc",
            "EOSPEER2",
            "ABCD1234",
            "1234abcd",
            "5678efgh",
            "corpfs",
            "Alice Smith",
            "Contoso",
            "NOLA-TESTBOX",
        ):
            self.assertNotIn(leak, text)
        self.assertNotIn("alice", text.lower())
        self.assertIn("netpeer=127.0.0.1:7777,<REDACTED> host=<HOST>", text)
        self.assertIn("netpeer=[::1]:7777", text)
        self.assertIn("127.0.0.1:7777", text)
        self.assertIn("<UNC_PATH>", text)
        self.assertIn(r"<USER_DIR>\OneDrive - <ORG>\Docs", text)
        rows = {}
        for line in manifest.splitlines():
            digest, size, arc = line.split("  ", 2)
            rows[arc] = (digest, int(size))
        self.assertEqual(set(rows), set(members))
        for arc, data in members.items():
            self.assertEqual(rows[arc], (hashlib.sha256(data).hexdigest(), len(data)))

    def test_peer_list_redaction_stops_at_end_of_line(self):
        log = (
            "[12:00:01] [NOLA] netpeer=203.0.113.5:7777,198.51.100.9:7777\n"
            "[12:00:02] [NOLA] connected ok\n"
            "[12:00:03] [NOLA] eospeers=EOS_A;EOS_B\n"
            "[12:00:04] [NOLA] steampeers=76561198012345678\n"
            "[12:00:05] [NOLA] done\n"
        )
        out = bs.redact_text(log)
        self.assertEqual(
            out,
            "[12:00:01] [NOLA] netpeer=<REDACTED>,<REDACTED>\n"
            "[12:00:02] [NOLA] connected ok\n"
            "[12:00:03] [NOLA] eospeers=<REDACTED>;<REDACTED>\n"
            "[12:00:04] [NOLA] steampeers=<REDACTED>\n"
            "[12:00:05] [NOLA] done\n",
        )
        flags = (
            "netpeer=203.0.113.5:7777\n"
            "# comment line after peer\n"
            "netpeer=\n"
            "# comment after empty peer\n"
            "nloglvl=2\n"
        )
        self.assertEqual(
            bs.redact_text(flags),
            "netpeer=<REDACTED>\n"
            "# comment line after peer\n"
            "netpeer=\n"
            "# comment after empty peer\n"
            "nloglvl=2\n",
        )

    def test_duplicate_saved_and_bridge_dir_counts_each_session_and_log_once(self):
        with tempfile.TemporaryDirectory() as tmp:
            shared = os.path.join(tmp, "shared")
            os.makedirs(shared)
            for idx in range(1, 4):
                sdir = os.path.join(
                    shared, "nola_debug", "sessions", f"20261211_12000{idx}_host"
                )
                os.makedirs(sdir)
                frd = os.path.join(sdir, f"fr_{idx}.frd")
                with open(frd, "wb") as f:
                    f.write(f"FRD{idx}".encode("ascii"))
                ts = 1_700_000_000 + idx * 10
                os.utime(frd, (ts, ts))
                os.utime(sdir, (ts, ts))
                logp = os.path.join(shared, f"nola_{idx}.log")
                with open(logp, "w", encoding="utf-8") as f:
                    f.write(f"line {idx}\n")
                os.utime(logp, (ts, ts))
            out = os.path.join(tmp, "bundle.zip")
            bs.collect_bundle(
                out,
                ue4ss_dir=os.path.join(tmp, "no-ue4ss"),
                saved_dir=shared,
                bridge_dir=shared,
                logs=3,
            )
            with zipfile.ZipFile(out) as z:
                names = set(z.namelist())
        for idx in range(1, 4):
            self.assertIn(
                f"nola_debug/sessions/20261211_12000{idx}_host/fr_{idx}.frd", names
            )
            self.assertIn(f"saved/nola_{idx}.log", names)


class TestSymbolizeParse(unittest.TestCase):
    def test_parse_rva_token_accepts_module_and_hex_forms(self):
        self.assertEqual(sz.parse_rva_token("NolaNative.dll+0x1a2b"), 0x1A2B)
        self.assertEqual(sz.parse_rva_token("main.dll+0x1a2b"), 0x1A2B)
        self.assertEqual(sz.parse_rva_token("0x1a2b"), 0x1A2B)
        self.assertEqual(sz.parse_rva_token("0x180001a2b", base=0x180000000), 0x1A2B)
        self.assertIsNone(sz.parse_rva_token("UE4SS.dll+0x1a2b"))
        self.assertIsNone(sz.parse_rva_token("not-an-address"))

    def test_extract_seh_fault_addrs_reads_fault_lines_only(self):
        log = (
            '[12:00:01] [WARN] seh.fault seq=7 site="s2m_damage" code=0xc0000005 '
            "where=hook rip=0x180001a2b caller=0x18000beef addr=0x0 total=9\n"
            "[12:00:02] [INFO] nothing to see\n"
        )
        recs = sz.extract_seh_fault_addrs(log)
        self.assertEqual(
            recs,
            [
                {
                    "seq": 7,
                    "site": "s2m_damage",
                    "code": 0xC0000005,
                    "where": "hook",
                    "rip": 0x180001A2B,
                    "caller": 0x18000BEEF,
                    "rip_rva": None,
                    "caller_rva": None,
                    "addr": 0,
                }
            ],
        )

    def test_extract_reads_rva_fields_and_seh_bases(self):
        log = (
            "[12:00:00] [NOLA] seh.bases exe=0x140000000 nola=0x180000000\n"
            '[12:00:01] [WARN] seh.fault seq=3 site="x" code=0xc0000005 where=hook '
            "rip_rva=0x1a2b caller_rva=0x2c3d addr=0x0\n"
        )
        self.assertEqual(
            sz.extract_seh_bases(log), {"exe": 0x140000000, "nola": 0x180000000}
        )
        rec = sz.extract_seh_fault_addrs(log)[0]
        self.assertEqual((rec["rip_rva"], rec["caller_rva"]), (0x1A2B, 0x2C3D))
        self.assertIsNone(rec["rip"])


class TestSymbolizeBackend(unittest.TestCase):
    """llvm needs the matching PE image; auto routes a bare PDB to dbghelp and falls back on failure."""

    @staticmethod
    def _route(choice, dll, llvm_error=None):
        dbg_calls = []

        def fake_dbg(pdb, rvas):
            dbg_calls.append((pdb, list(rvas)))
            return [("dbg_fn", "x.cpp:1")] * len(rvas)

        def fake_llvm(exe, image, rvas):
            if llvm_error is not None:
                raise llvm_error
            return [("llvm_fn", "y.cpp:2")] * len(rvas)

        with (
            mock.patch.object(sz, "_on_windows", return_value=True),
            mock.patch.object(
                sz, "find_llvm_symbolizer", return_value="llvm-symbolizer.exe"
            ),
            mock.patch.object(sz, "resolve_llvm", side_effect=fake_llvm) as llvm,
            mock.patch.object(sz, "resolve_dbghelp", side_effect=fake_dbg),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            kind, res = sz.resolve_rvas(choice, "NolaNative.pdb", dll, [0x1000])
        return kind, res, llvm, dbg_calls

    def test_pdb_without_matching_dll_goes_straight_to_dbghelp(self):
        kind, res, llvm, dbg_calls = self._route("auto", None)
        self.assertEqual(kind, "dbghelp")
        llvm.assert_not_called()
        self.assertEqual(dbg_calls, [("NolaNative.pdb", [0x1000])])
        self.assertEqual(res, [("dbg_fn", "x.cpp:1")])

    def test_matching_dll_is_passed_to_llvm_as_the_image(self):
        kind, res, llvm, dbg_calls = self._route("auto", "NolaNative.dll")
        self.assertEqual(kind, "llvm")
        self.assertEqual(llvm.call_args[0][1], "NolaNative.dll")
        self.assertEqual(dbg_calls, [])
        self.assertEqual(res, [("llvm_fn", "y.cpp:2")])

    def test_auto_falls_back_to_dbghelp_when_llvm_raises(self):
        kind, res, _llvm, dbg_calls = self._route(
            "auto", "NolaNative.dll", llvm_error=RuntimeError("bad image")
        )
        self.assertEqual(kind, "dbghelp")
        self.assertEqual(len(dbg_calls), 1)
        self.assertEqual(res, [("dbg_fn", "x.cpp:1")])

    def test_explicit_llvm_failure_still_exits_one(self):
        with self.assertRaises(SystemExit) as cm:
            self._route("llvm", "NolaNative.dll", llvm_error=RuntimeError("bad image"))
        self.assertEqual(cm.exception.code, 1)

    def test_llvm_choice_without_a_dll_is_refused(self):
        with self.assertRaises(SystemExit) as cm:
            self._route("llvm", None)
        self.assertEqual(cm.exception.code, sz.EXIT_NO_BACKEND)

    def test_llvm_argv_passes_relative_address_and_the_dll(self):
        done = subprocess.CompletedProcess(
            args=[], returncode=0, stdout="??\n??:0\n\n", stderr=""
        )
        with mock.patch.object(sz.subprocess, "run", return_value=done) as run:
            sz.resolve_llvm("llvm-symbolizer.exe", "NolaNative.dll", [0x25C6F0])
        argv = run.call_args[0][0]
        self.assertIn("--relative-address", argv)
        self.assertIn("--output-style=LLVM", argv)
        self.assertNotIn("--output-style=GNU", argv)
        self.assertIn("--obj=NolaNative.dll", argv)

    def test_llvm_resolves_several_addresses_from_blank_line_groups(self):
        # LLVM style ends every address with a blank line; GNU style does not, so grouping relies on it.
        done = subprocess.CompletedProcess(
            args=[],
            returncode=0,
            stdout="fn_a\na.cpp:1:2\n\n??\n??:0\n\nfn_c\nc.cpp:5:6\n\n",
            stderr="",
        )
        with mock.patch.object(sz.subprocess, "run", return_value=done) as run:
            results = sz.resolve_llvm(
                "llvm-symbolizer.exe", "NolaNative.dll", [0x1000, 0x2000, 0x3000]
            )
        argv = run.call_args[0][0]
        self.assertIn("--output-style=LLVM", argv)
        self.assertNotIn("--output-style=GNU", argv)
        self.assertEqual(run.call_args[1]["input"], "0x1000\n0x2000\n0x3000\n")
        self.assertEqual(
            results, [("fn_a", "a.cpp:1:2"), ("??", "??:0"), ("fn_c", "c.cpp:5:6")]
        )


class TestSymbolizeSehRouting(unittest.TestCase):
    def test_exe_fault_rip_is_skipped_and_caller_is_resolved(self):
        log = (
            '[12:00:01] [WARN] seh.fault seq=5 site="x" code=0xc0000005 where=exe '
            "rip=0x140001234 rip_rva=0x1234 caller=0x180005678 caller_rva=0x5678 "
            "addr=0x0 total=5\n"
        )
        seen = {}

        def fake_resolve(choice, pdb, dll, rvas):
            seen["rvas"] = list(rvas)
            return "llvm", [("fn", "f.cpp:1")] * len(rvas)

        with tempfile.TemporaryDirectory() as tmp:
            pdb = os.path.join(tmp, "NolaNative.pdb")
            log_path = os.path.join(tmp, "nola.log")
            with open(pdb, "wb"):
                pass
            with open(log_path, "w", encoding="utf-8") as f:
                f.write(log)
            out = io.StringIO()
            with (
                mock.patch.object(sz, "resolve_rvas", side_effect=fake_resolve),
                contextlib.redirect_stdout(out),
            ):
                self.assertEqual(sz.main(["--pdb", pdb, "--log", log_path]), 0)
        self.assertEqual(seen["rvas"], [0x5678])
        printed = out.getvalue()
        self.assertIn(
            "seq=5 rip_rva=0x1234 where=exe (skipped: outside NolaNative)", printed
        )
        self.assertIn("seq=5 caller_rva=0x5678 (caller)  rva=0x5678", printed)

    def test_nola_rip_and_nonzero_caller_are_targets(self):
        targets, notes = sz.seh_targets(
            "seh.fault seq=6 where=nola rip_rva=0x1a2b caller_rva=0x2c3d addr=0x0\n"
            "seh.fault seq=7 where=other rip_rva=0x0 caller_rva=0x0 addr=0x0\n",
            None,
        )
        self.assertEqual([rva for _, rva in targets], [0x1A2B, 0x2C3D])
        self.assertEqual(len(notes), 2)

    def test_dbghelp_module_size_is_capped_to_a_dword(self):
        self.assertEqual(sz._module_span([0x1000]), 0x2000)
        self.assertEqual(sz._module_span([1 << 40]), 0x7FFFFFFF)


class TestStageDistPdbArchive(unittest.TestCase):
    def test_rsds_info_and_pdb_path_patch(self):
        dll = _pe_with_rsds(GUID_RAW, 3, "C:\\build\\NolaNative.pdb")
        self.assertEqual(
            sd.pe_rsds_info(dll), (GUID_HEX, 3, "C:\\build\\NolaNative.pdb")
        )
        patched, n = sd.pe_pdb_patch(dll)
        self.assertEqual(n, 1)
        self.assertEqual(sd.pe_rsds_info(patched), (GUID_HEX, 3, "NolaNative.pdb"))

    def test_archive_writes_pdb_and_manifest_outside_stalker2(self):
        with tempfile.TemporaryDirectory() as tmp:
            dll = _pe_with_rsds(GUID_RAW, 3, "NolaNative.pdb")
            pdb_src = os.path.join(tmp, "NolaNative.pdb")
            with open(pdb_src, "wb") as f:
                f.write(_msf_pdb(GUID_RAW, 3))
            archive = os.path.join(tmp, "out", "symbols")
            dst = sd.archive_pdb(pdb_src, dll, archive)
            name = f"NolaNative-{GUID_HEX}-3.pdb"
            self.assertEqual(os.path.basename(dst), name)
            with open(os.path.join(archive, "manifest.txt"), encoding="ascii") as f:
                manifest = dict(line.split("=", 1) for line in f.read().splitlines())
            self.assertEqual(manifest["dll_sha256"], hashlib.sha256(dll).hexdigest())
            self.assertEqual(manifest["pdb_sha256"], sd.sha256_file(dst))
            self.assertEqual(manifest["rsds_guid"], GUID_HEX)
            self.assertEqual(manifest["rsds_age"], "3")
            self.assertEqual(manifest["pdb_file"], name)
            self.assertEqual(manifest["self_build_id"], f"{sd.xxh64(dll):016X}")
            stalker2 = os.path.join(tmp, "out", "Stalker2")
            self.assertNotEqual(os.path.commonpath([archive, stalker2]), stalker2)

    def test_archive_keeps_existing_manifest_entries(self):
        with tempfile.TemporaryDirectory() as tmp:
            dll = _pe_with_rsds(GUID_RAW, 3, "NolaNative.pdb")
            pdb_src = os.path.join(tmp, "NolaNative.pdb")
            with open(pdb_src, "wb") as f:
                f.write(_msf_pdb(GUID_RAW, 3))
            archive = os.path.join(tmp, "symbols")
            os.makedirs(archive)
            with open(
                os.path.join(archive, "manifest.txt"), "w", encoding="ascii"
            ) as f:
                f.write("note=kept\ndll_sha256=stale\n")
            sd.archive_pdb(pdb_src, dll, archive)
            with open(os.path.join(archive, "manifest.txt"), encoding="ascii") as f:
                manifest = dict(line.split("=", 1) for line in f.read().splitlines())
        self.assertEqual(manifest["note"], "kept")
        self.assertEqual(manifest["dll_sha256"], hashlib.sha256(dll).hexdigest())
        self.assertIn("self_build_id", manifest)

    def test_archive_refuses_stale_pdb_with_mismatched_age(self):
        with tempfile.TemporaryDirectory() as tmp:
            dll = _pe_with_rsds(GUID_RAW, 3, "NolaNative.pdb")
            pdb_src = os.path.join(tmp, "NolaNative.pdb")
            with open(pdb_src, "wb") as f:
                f.write(_msf_pdb(GUID_RAW, 4))
            archive = os.path.join(tmp, "symbols")
            with self.assertRaises(SystemExit):
                sd.archive_pdb(pdb_src, dll, archive)
            self.assertFalse(os.path.exists(archive))

    def test_xxh64_matches_reference_digests(self):
        self.assertEqual(sd.xxh64(b""), 0xEF46DB3751D8E999)
        self.assertEqual(sd.xxh64(b"abc"), 0x44BC2CF5AD770999)
        self.assertEqual(sd.xxh64(bytes(range(256)) * 3), 0x8E03C838C596036F)
        self.assertEqual(sd.xxh64(b"NolaNative-dll-" * 40), 0xB5472325FC75DA32)

    def test_cross_drive_paths_fall_back_instead_of_raising(self):
        with mock.patch.object(
            sd.os.path, "commonpath", side_effect=ValueError("drives")
        ):
            self.assertFalse(sd._is_inside("D:\\symbols", "C:\\out\\Stalker2"))
        with mock.patch.object(sd.os.path, "relpath", side_effect=ValueError("drives")):
            self.assertEqual(
                sd._display_path("D:\\symbols\\x.pdb", "C:\\out"),
                str(sd.Path("D:\\symbols\\x.pdb").resolve()),
            )


class TestRunClangTidy(unittest.TestCase):
    def test_rewrite_strips_incompatible_flags_and_replaces_cmake_pch(self):
        repo = rct.REPO
        cmd = (
            r"cl.exe /nologo /TP /EHsc /WX /Ob3 /Gw /MP /FS /w14477 /Zc:lambda "
            r"/Zc:preprocessor /external:anglebrackets -external:IC:\ext\inc "
            r"/arch:AVX2 -std:c++latest /Ycfoo.hxx /Yufoo.hxx /Fpfoo.pch "
            r"/FIC:/build/NolaNative.dir/cmake_pch.hxx /Foout.obj /Fdout.pdb -c x.cpp"
        )
        out = rct._rewrite_for_clang_tidy(cmd, repo)
        for dropped in (
            "/WX",
            "/Ob3",
            "/Gw",
            "/MP",
            "/FS",
            "/w14477",
            "/Zc:lambda",
            "/Zc:preprocessor",
            "/external:anglebrackets",
            "/EHsc",
        ):
            self.assertNotIn(dropped, out)
        self.assertFalse(
            any(t.startswith(("/Yc", "/Yu", "/Fp", "/Fo", "/Fd")) for t in out)
        )
        self.assertIn("/EHa", out)
        self.assertIn(r"-external:IC:\ext\inc", out)
        self.assertIn("/arch:AVX2", out)
        self.assertIn("-std:c++latest", out)
        self.assertIn("/FI" + str(repo / "src" / "nola_pch.h"), out)

    def test_load_local_entries_filters_to_repo_src_cpp_with_cl_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = [
                {
                    "directory": tmp,
                    "command": "cl.exe /nologo -c a.cpp",
                    "file": str(rct.SRC_DIR / "s2m_pid.cpp"),
                },
                {
                    "directory": tmp,
                    "command": "rc.exe /fo x.res s2x_data.rc",
                    "file": str(rct.SRC_DIR / "s2x_data.rc"),
                },
                {
                    "directory": tmp,
                    "command": "cl.exe /nologo -c cmake_pch.cxx",
                    "file": str(rct.REPO / "cppbuild" / "OutFast" / "cmake_pch.cxx"),
                },
                {
                    "directory": tmp,
                    "command": "cl.exe /nologo -c dep.cpp",
                    "file": str(
                        rct.REPO
                        / "cppbuild"
                        / "OutFast"
                        / "_deps"
                        / "fmt"
                        / "src"
                        / "format.cpp"
                    ),
                },
            ]
            with open(
                os.path.join(tmp, "compile_commands.json"), "w", encoding="utf-8"
            ) as f:
                rct.json.dump(db, f)
            got = rct.load_local_repo_entries(rct.pathlib.Path(tmp))
        self.assertEqual(len(got), 1)
        self.assertTrue(got[0]["file"].endswith("s2m_pid.cpp"))

    def test_find_clang_tidy_rejects_mismatched_version(self):
        with (
            mock.patch.object(rct, "parse_clang_tidy_version", return_value=(22, 1, 3)),
            self.assertRaises(RuntimeError),
        ):
            rct.find_clang_tidy("clang-tidy.exe")
        with mock.patch.object(
            rct, "parse_clang_tidy_version", return_value=(22, 1, 8)
        ):
            exe, ver = rct.find_clang_tidy("clang-tidy.exe")
        self.assertEqual((exe, ver), ("clang-tidy.exe", (22, 1, 8)))

    def test_find_clang_tidy_skips_older_path_hit_for_venv_wheel_or_later_path(self):
        exe_name = "clang-tidy.exe" if os.name == "nt" else "clang-tidy"

        def _mk_exe(directory):
            os.makedirs(directory, exist_ok=True)
            p = rct.pathlib.Path(directory) / exe_name
            p.write_bytes(b"")
            os.chmod(p, 0o755)
            return p

        with tempfile.TemporaryDirectory() as tmp:
            vs_dir = os.path.join(tmp, "vs_llvm")
            venv_dir = os.path.join(tmp, "venv_scripts")
            later_dir = os.path.join(tmp, "later_llvm")
            wheel_dir = os.path.join(tmp, "wheel_bin")
            empty_py_dir = os.path.join(tmp, "bare_py")
            os.makedirs(empty_py_dir, exist_ok=True)

            vs_exe = _mk_exe(vs_dir)
            venv_exe = _mk_exe(venv_dir)
            later_exe = _mk_exe(later_dir)
            wheel_exe = _mk_exe(wheel_dir)

            versions = {
                rct._norm_key(vs_exe): (19, 1, 5),
                rct._norm_key(venv_exe): (22, 1, 8),
                rct._norm_key(later_exe): (22, 1, 8),
                rct._norm_key(wheel_exe): (22, 1, 8),
            }

            def fake_ver(cand):
                return versions.get(rct._norm_key(cand))

            # 1. Older VS LLVM first on PATH, pinned binary next to sys.executable.
            with (
                mock.patch.dict(os.environ, {"PATH": vs_dir}),
                mock.patch.object(
                    rct.sys, "executable", os.path.join(venv_dir, "python.exe")
                ),
                mock.patch.object(rct, "LOCAL_LLVM_CANDIDATES", ()),
                mock.patch.object(
                    rct, "parse_clang_tidy_version", side_effect=fake_ver
                ),
                mock.patch("importlib.import_module", side_effect=ImportError),
            ):
                exe, ver = rct.find_clang_tidy()
            self.assertEqual(rct._norm_key(exe), rct._norm_key(venv_exe))
            self.assertEqual(ver, (22, 1, 8))

            # 2. Older VS LLVM first on PATH, pinned binary in a later PATH entry.
            with (
                mock.patch.dict(
                    os.environ, {"PATH": os.pathsep.join([vs_dir, later_dir])}
                ),
                mock.patch.object(
                    rct.sys, "executable", os.path.join(empty_py_dir, "python.exe")
                ),
                mock.patch.object(rct, "LOCAL_LLVM_CANDIDATES", ()),
                mock.patch.object(
                    rct, "parse_clang_tidy_version", side_effect=fake_ver
                ),
                mock.patch("importlib.import_module", side_effect=ImportError),
            ):
                exe, ver = rct.find_clang_tidy()
            self.assertEqual(rct._norm_key(exe), rct._norm_key(later_exe))
            self.assertEqual(ver, (22, 1, 8))

            # 3. Older VS LLVM first on PATH, pinned binary exposed by clang_tidy wheel.
            fake_pkg = mock.Mock()
            fake_pkg.get_executable.return_value = str(wheel_exe)
            with (
                mock.patch.dict(os.environ, {"PATH": vs_dir}),
                mock.patch.object(
                    rct.sys, "executable", os.path.join(empty_py_dir, "python.exe")
                ),
                mock.patch.object(rct, "LOCAL_LLVM_CANDIDATES", ()),
                mock.patch.object(
                    rct, "parse_clang_tidy_version", side_effect=fake_ver
                ),
                mock.patch("importlib.import_module", return_value=fake_pkg),
            ):
                exe, ver = rct.find_clang_tidy()
            self.assertEqual(rct._norm_key(exe), rct._norm_key(wheel_exe))
            self.assertEqual(ver, (22, 1, 8))

            # 4. All candidates mismatched -> still raises RuntimeError listing versions.
            versions[rct._norm_key(later_exe)] = (20, 1, 8)
            with (
                mock.patch.dict(
                    os.environ, {"PATH": os.pathsep.join([vs_dir, later_dir])}
                ),
                mock.patch.object(
                    rct.sys, "executable", os.path.join(empty_py_dir, "python.exe")
                ),
                mock.patch.object(rct, "LOCAL_LLVM_CANDIDATES", ()),
                mock.patch.object(
                    rct, "parse_clang_tidy_version", side_effect=fake_ver
                ),
                mock.patch("importlib.import_module", side_effect=ImportError),
                self.assertRaises(RuntimeError) as cm,
            ):
                rct.find_clang_tidy()
            self.assertIn("19.1.5", str(cm.exception))
            self.assertIn("20.1.8", str(cm.exception))

    def test_header_filter_regex_matches_repo_src_and_include_only(self):
        rx = rct.re.compile(rct._header_filter_regex(rct.REPO), rct.re.IGNORECASE)
        self.assertIsNotNone(rx.search(str(rct.SRC_DIR / "s2x.h")))
        self.assertIsNotNone(rx.search(str(rct.INC_DIR / "nola_mod_api.h")))
        self.assertIsNone(
            rx.search(
                str(
                    rct.REPO
                    / "cppbuild"
                    / "OutFast"
                    / "_deps"
                    / "fmt-src"
                    / "include"
                    / "fmt.h"
                )
            )
        )
        self.assertIsNone(rx.search(r"C:\ext\RE-UE4SS\UE4SS\include\Unreal.hpp"))

    def test_select_changed_tus_maps_headers_and_core_fallback(self):
        db_files = [rct.SRC_DIR / "s2m_pid.cpp", rct.SRC_DIR / "s2r_bin.cpp"]
        driver = rct.pathlib.Path(tempfile.gettempdir()) / "_nola_logic_driver.cpp"
        logics = [rct.SRC_DIR / "s2m_pcompass_logic.h"]
        sel, saw = rct.select_changed_tus(
            [rct.SRC_DIR / "s2m_pid.h"], db_files, driver, logics
        )
        self.assertTrue(saw)
        self.assertEqual(sel, [rct.SRC_DIR / "s2m_pid.cpp"])
        sel_logic, saw_logic = rct.select_changed_tus(
            [rct.SRC_DIR / "s2m_pcompass_logic.h"], db_files + [driver], driver, logics
        )
        self.assertTrue(saw_logic)
        self.assertIn(driver, sel_logic)
        sel_core, saw_core = rct.select_changed_tus(
            [rct.SRC_DIR / "s2x.h"], db_files, driver, logics
        )
        self.assertTrue(saw_core)
        self.assertEqual(sel_core, db_files)

    def test_discover_offline_tus_includes_console_pure_and_logic_headers(self):
        cpps, logics = rct.discover_offline_tus()
        by_name = {p.name: pure for p, pure in cpps}
        self.assertGreaterEqual(len(cpps), 57)
        self.assertGreaterEqual(len(logics), 30)
        for name in ("s2m_throw.cpp", "s2m_wshot.cpp", "s2m_console.cpp"):
            self.assertTrue(
                by_name.get(name), f"{name} must be compiled with S2M_CONSOLE_PURE"
            )
        self.assertIn("s2m_damage.cpp", by_name)
        for ext_name in (
            "s2m_audio.cpp",
            "s2m_save_x0.cpp",
            "s2m_world_x0.cpp",
            "dllmain.cpp",
        ):
            self.assertNotIn(ext_name, by_name)

    def test_git_changed_files_uses_three_dot_merge_base_not_two_dot(self):
        seen_cmds = []

        def fake_run(cmd, **_kw):
            seen_cmds.append(cmd)
            return subprocess.CompletedProcess(
                args=cmd, returncode=0, stdout="", stderr=""
            )

        with mock.patch.object(rct.subprocess, "run", side_effect=fake_run):
            rct.git_changed_files("origin/dev")
        self.assertIn(["git", "diff", "--name-only", "origin/dev...HEAD"], seen_cmds)
        self.assertNotIn(["git", "diff", "--name-only", "origin/dev"], seen_cmds)
        self.assertIn(["git", "diff", "--name-only", "HEAD"], seen_cmds)


def make_pak_fixture(path, entries=1, total=423, version=11, encrypted=False):
    """Write a minimal UE pak: padding, an index (mount point + entry count), then the footer."""
    mount = b"../../../\x00"
    index = struct.pack("<i", len(mount)) + mount + struct.pack("<I", entries)
    footer_len = 221
    pad = total - len(index) - footer_len
    assert pad >= 0
    idx_off = pad
    footer = (
        b"\x00" * 16
        + bytes([1 if encrypted else 0])
        + b"\xe1\x12\x6f\x5a"
        + struct.pack("<Iqq", version, idx_off, len(index))
        + b"\x00" * 20
        + b"\x00" * 160
    )
    assert len(footer) == footer_len
    with open(path, "wb") as fh:
        fh.write(b"\x00" * pad + index + footer)
    assert os.path.getsize(path) == total


class TestTinyPaks(unittest.TestCase):
    def test_small_pak_with_entries_is_recognised(self):
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "BetterLadder_P.pak")
            make_pak_fixture(p, entries=1, total=423)
            self.assertEqual(os.path.getsize(p), 423)
            self.assertTrue(mo.pak_has_entries(p))

    def test_stubs_and_non_paks_are_not_populated(self):
        with tempfile.TemporaryDirectory() as td:
            empty = os.path.join(td, "empty_P.pak")
            make_pak_fixture(empty, entries=0, total=423)
            garbage = os.path.join(td, "garbage_P.pak")
            with open(garbage, "wb") as fh:
                fh.write(b"y" * 5000)
            zero = os.path.join(td, "zero_P.pak")
            open(zero, "wb").close()
            truncated = os.path.join(td, "trunc_P.pak")
            make_pak_fixture(truncated, entries=3, total=423)
            with open(truncated, "r+b") as fh:
                fh.truncate(150)
            for p in (empty, garbage, zero, truncated, os.path.join(td, "missing.pak")):
                self.assertFalse(mo.pak_has_entries(p), p)

    def test_older_footer_layouts_and_encrypted_index(self):
        with tempfile.TemporaryDirectory() as td:
            enc = os.path.join(td, "enc_P.pak")
            make_pak_fixture(enc, entries=0, total=423, encrypted=True)
            self.assertTrue(mo.pak_has_entries(enc))
            bad_ver = os.path.join(td, "ver_P.pak")
            make_pak_fixture(bad_ver, entries=2, total=423, version=900)
            self.assertFalse(mo.pak_has_entries(bad_ver))

    def _fake_repak(self, calls):
        def run(cmd, **_kw):
            calls.append(cmd[1:3])
            return subprocess.CompletedProcess(cmd, 0, "Stalker2/Content/x.txt\n", "")

        return run

    def test_in_pak_meta_listing_reaches_a_423_byte_pak_but_not_a_stub(self):
        with tempfile.TemporaryDirectory() as td:
            small = os.path.join(td, "BetterLadder_P.pak")
            make_pak_fixture(small, entries=1, total=423)
            stub = os.path.join(td, "stub_P.pak")
            make_pak_fixture(stub, entries=0, total=423)
            calls = []
            with mock.patch.object(mo.subprocess, "run", self._fake_repak(calls)):
                mo.discover_inpak_mod_meta(td, repak="repak")
            listed = [c[1] for c in calls if c[0] == "list"]
            self.assertEqual(listed, [small])

    def test_delta_input_scan_and_digest_reach_a_423_byte_pak(self):
        with tempfile.TemporaryDirectory() as td:
            small = os.path.join(td, "polt_P.pak")
            make_pak_fixture(small, entries=1, total=423)
            stub = os.path.join(td, "stub_P.pak")
            make_pak_fixture(stub, entries=0, total=423)
            calls = []
            with mock.patch.object(sm.subprocess, "run", self._fake_repak(calls)):
                sm.inspect_paks_for_delta_inputs(td, repak="repak")
            self.assertEqual([c[1] for c in calls if c[0] == "list"], [small])
            seen = []
            sm.quest_input_sha16(
                td,
                td,
                lambda full: seen.append(full) or [],
                lambda *_a: b"",
                skip_tiny=True,
            )
            self.assertEqual(seen, [small])


class TestModPakCache(unittest.TestCase):
    CFG = "Stalker2/Content/GameLite/GameData/ItemPrototypes/X.cfg"

    def _fake_unpack(self, calls):
        def run(cmd, **_kw):
            if cmd[1] == "unpack":
                calls.append(os.path.basename(cmd[-1]))
                out = os.path.join(cmd[cmd.index("-o") + 1], *self.CFG.split("/"))
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with open(cmd[-1], "rb") as src, open(out, "w") as fh:
                    fh.write(
                        f"Item : struct.begin\n   Size = {len(src.read())}\nstruct.end\n"
                    )
            return subprocess.CompletedProcess(cmd, 0, "", "")

        return run

    def test_unchanged_paks_come_from_the_cache_and_changed_ones_are_unpacked(self):
        with tempfile.TemporaryDirectory() as td:
            mods = os.path.join(td, "mods")
            cache = os.path.join(td, "cache")
            os.makedirs(mods)
            make_pak_fixture(os.path.join(mods, "a_P.pak"), total=423)
            make_pak_fixture(os.path.join(mods, "b_P.pak"), total=500)
            calls = []

            def collect():
                calls.clear()
                with tempfile.TemporaryDirectory() as work:
                    return mo.collect_mod_cfgs(mods, "repak", work, cache_dir=cache)

            with mock.patch.object(mo.subprocess, "run", self._fake_unpack(calls)):
                _, first = collect()
                self.assertEqual(sorted(calls), ["a_P.pak", "b_P.pak"])
                _, again = collect()
                self.assertEqual(calls, [])
                self.assertEqual(again, first)

                make_pak_fixture(os.path.join(mods, "b_P.pak"), total=600)
                _, changed = collect()
                self.assertEqual(calls, ["b_P.pak"])
                self.assertIn("Size = 600", changed[1][3])
                self.assertEqual(len(os.listdir(cache)), 2)

                os.remove(os.path.join(mods, "a_P.pak"))
                collect()
                self.assertEqual(len(os.listdir(cache)), 1)


class TestGeneratorJobs(unittest.TestCase):
    def test_explicit_value_beats_env_and_default(self):
        with mock.patch.dict(os.environ, {"NOLA_GEN_JOBS": "3"}):
            self.assertEqual(rg.generator_jobs(2), 2)
            self.assertEqual(rg.generator_jobs(0), 1)
            self.assertEqual(rg.generator_jobs(), 3)

    def test_default_and_bad_env_fall_back_to_cpu_cap(self):
        want = min(8, os.cpu_count() or 4)
        with mock.patch.dict(os.environ, {"NOLA_GEN_JOBS": ""}):
            self.assertEqual(rg.generator_jobs(), want)
        with (
            mock.patch.dict(os.environ, {"NOLA_GEN_JOBS": "lots"}),
            contextlib.redirect_stderr(io.StringIO()) as err,
        ):
            self.assertEqual(rg.generator_jobs(), want)
        self.assertIn("NOLA_GEN_JOBS", err.getvalue())

    def test_wave_pool_follows_the_cap(self):
        sizes = []
        real = rg.concurrent.futures.ThreadPoolExecutor

        def spy(max_workers=None, **kw):
            sizes.append(max_workers)
            return real(max_workers=max_workers, **kw)

        cmds = [(f"g{i}", ["x"]) for i in range(6)]
        ok = subprocess.CompletedProcess(["x"], 0, "", "")
        with (
            mock.patch.dict(os.environ, {"NOLA_GEN_JOBS": "2"}),
            mock.patch.object(rg.concurrent.futures, "ThreadPoolExecutor", spy),
            mock.patch.object(rg, "_run_generator_captured", return_value=ok),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            self.assertEqual(rg.run_generator_wave(cmds), [])
            self.assertEqual(rg.run_generator_wave(cmds, 5), [])
            self.assertEqual(rg.run_generator_wave(cmds[:1], 5), [])
        self.assertEqual(sizes, [2, 5, 1])


_WT_PS1 = os.path.join(TOOLS, "wt.ps1")
_WT_HARNESS = r"""
$ErrorActionPreference = 'Stop'
$ast = [System.Management.Automation.Language.Parser]::ParseFile($env:WT_PS1, [ref]$null, [ref]$null)
foreach ($name in 'Sync-SccacheBaseDirs', 'Initialize-LocalNinjaDeps') {
    $fn = $ast.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $name }, $true)
    . ([scriptblock]::Create($fn.Extent.Text))
}
$script:stops = 0
$stop = { param($exe) $script:stops++ }
$state = Join-Path $env:WT_TMP 'sccache'
$bdFile = Join-Path $state 'basedirs.txt'
$out = [ordered]@{}

# Stale shared base dirs on disk, variable inherited: one restart, then none.
New-Item -ItemType Directory -Force $state | Out-Null
Set-Content $bdFile 'C:\a;C:\b'
$env:SCCACHE_BASEDIRS = 'C:\a;C:\b'
Sync-SccacheBaseDirs 'sccache.exe' $state $stop
$out.first_stops = $script:stops
$out.var_cleared = ($null -eq $env:SCCACHE_BASEDIRS)
Sync-SccacheBaseDirs 'sccache.exe' $state $stop
Sync-SccacheBaseDirs 'sccache.exe' $state $stop
$out.after_three = $script:stops

# A 0-byte state file must neither throw nor restart.
$script:stops = 0
Set-Content $bdFile $null
$out.zero_bytes = (Get-Item $bdFile).Length
Sync-SccacheBaseDirs 'sccache.exe' $state $stop
$out.zero_stops = $script:stops

# Missing state file: no restart.
Remove-Item $bdFile
Sync-SccacheBaseDirs 'sccache.exe' $state $stop
$out.missing_stops = $script:stops

# Deps log: a pre-existing one is dropped once; the sentinel keeps the next one.
$bd = Join-Path $env:WT_TMP 'OutFastA'
New-Item -ItemType Directory -Force $bd | Out-Null
Set-Content (Join-Path $bd '.ninja_deps') 'old'
Initialize-LocalNinjaDeps $bd
$out.old_deps_removed = -not (Test-Path (Join-Path $bd '.ninja_deps'))
Set-Content (Join-Path $bd '.ninja_deps') 'fresh'
Initialize-LocalNinjaDeps $bd
$out.fresh_deps_kept = (Test-Path (Join-Path $bd '.ninja_deps'))

# First build in a new tree: no directory yet; sentinel is created, then build two keeps the log.
$nd = Join-Path $env:WT_TMP 'OutFastB'
Initialize-LocalNinjaDeps $nd
$out.sentinel_on_first = (Test-Path (Join-Path $nd '.deps_local'))
Set-Content (Join-Path $nd '.ninja_deps') 'valid'
Initialize-LocalNinjaDeps $nd
$out.second_build_kept = (Test-Path (Join-Path $nd '.ninja_deps'))
$out | ConvertTo-Json -Compress
"""


@unittest.skipUnless(shutil.which("powershell"), "needs Windows PowerShell")
class TestWorktreeBuildScript(unittest.TestCase):
    def test_sccache_state_and_deps_helpers(self):
        import json

        with tempfile.TemporaryDirectory() as td:
            env = dict(os.environ, WT_PS1=_WT_PS1, WT_TMP=td)
            r = subprocess.run(
                [
                    "powershell",
                    "-NoProfile",
                    "-NonInteractive",
                    "-Command",
                    _WT_HARNESS,
                ],
                capture_output=True,
                text=True,
                env=env,
                check=False,
            )
        self.assertEqual(r.returncode, 0, r.stderr)
        got = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(got["first_stops"], 1)
        self.assertTrue(got["var_cleared"])
        self.assertEqual(got["after_three"], 1)
        self.assertEqual(got["zero_bytes"], 0)
        self.assertEqual(got["zero_stops"], 0)
        self.assertEqual(got["missing_stops"], 0)
        self.assertTrue(got["old_deps_removed"])
        self.assertTrue(got["fresh_deps_kept"])
        self.assertTrue(got["sentinel_on_first"])
        self.assertTrue(got["second_build_kept"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
