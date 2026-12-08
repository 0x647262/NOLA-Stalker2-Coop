"""Unit tests for tools/mod_overlay.py AST merger, subtable layout, and UE5 pak precedence."""
import collections
import os
import sys
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(REPO, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import mod_overlay as mo
import s2cfg


class TestModOverlayAST(unittest.TestCase):
    def test_inline_comments_preserve_ue_paths(self):
        self.assertEqual(
            mo.strip_inline_comment("Icon = Texture2D'/Game/UI/Icon.Icon' // trailing comment"),
            "Icon = Texture2D'/Game/UI/Icon.Icon'",
        )
        self.assertEqual(
            mo.strip_inline_comment('Url = "https://example.com/a//b" // real comment'),
            'Url = "https://example.com/a//b"',
        )
        self.assertEqual(mo.strip_inline_comment("   // full comment"), "")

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
        gvar_zero = mo.parse_cfg_text("[0] : struct.begin\n   GVarOnly = 1\nstruct.end\n")[0][1]
        item_zero = mo.parse_cfg_text("[0] : struct.begin\n   Type = EItemType::Consumable\nstruct.end\n")[0][1]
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
            mo.classify_subtable("Stalker2/Content/GameLite/GameData/WeaponData/WeaponGeneralSetupPrototypes/Mod.cfg"),
            "WeaponData/WeaponGeneralSetupPrototypes",
        )
        self.assertEqual(
            mo.classify_subtable("Stalker2/Content/GameLite/GameData/WeaponData/CharacterWeaponSettingsPrototypes.cfg_patch_1"),
            "WeaponData/CharacterWeaponSettingsPrototypes",
        )
        self.assertEqual(
            mo.classify_subtable("Stalker2/Content/GameLite/GameData/ItemPrototypes/QuestItemPrototypes.cfg"),
            "ItemPrototypes/QuestItemPrototypes",
        )
        self.assertEqual(
            mo.classify_subtable("Stalker2/Mods/Backpacks/Content/GameLite/ModGameData/Backpacks/ItemPrototypes/BP.cfg"),
            "ItemPrototypes",
        )

        with tempfile.TemporaryDirectory() as td:
            # Simulate split GameData with ItemPrototypes/QuestItemPrototypes.cfg and WeaponData/*
            os.makedirs(os.path.join(td, "ItemPrototypes"), exist_ok=True)
            os.makedirs(os.path.join(td, "WeaponData", "WeaponGeneralSetupPrototypes"), exist_ok=True)
            with open(os.path.join(td, "ItemPrototypes", "QuestItemPrototypes.cfg"), "w", encoding="utf-8") as fh:
                fh.write("QItem1 : struct.begin\n   IsQuestItem = true\nstruct.end\n")
            with open(os.path.join(td, "ItemPrototypes", "Consumable.cfg"), "w", encoding="utf-8") as fh:
                fh.write("Medkit : struct.begin\n   Type = EItemType::Consumable\nstruct.end\n")

            _, item_node = mo.parse_cfg_text("Medkit : struct.begin\n   Type = EItemType::Consumable\nstruct.end\n")[0]
            _, wgs_node = mo.parse_cfg_text("Wgs1 : struct.begin\n   MaxAmmo = 30\nstruct.end\n")[0]
            _, cws_node = mo.parse_cfg_text("Cws1 : struct.begin\n   BaseDamage = 25\nstruct.end\n")[0]

            mo.write_subtable(td, "ItemPrototypes", collections.OrderedDict([("Medkit", item_node)]))
            mo.write_subtable(td, "WeaponData/WeaponGeneralSetupPrototypes", collections.OrderedDict([("Wgs1", wgs_node)]))
            mo.write_subtable(td, "WeaponData/CharacterWeaponSettingsPrototypes", collections.OrderedDict([("Cws1", cws_node)]))

            # QuestItemPrototypes.cfg MUST still exist separately and NOT be merged into ItemPrototypes.cfg
            self.assertTrue(os.path.isfile(os.path.join(td, "ItemPrototypes", "QuestItemPrototypes.cfg")))
            self.assertFalse(os.path.isfile(os.path.join(td, "ItemPrototypes", "Consumable.cfg")))
            with open(os.path.join(td, "ItemPrototypes.cfg"), encoding="utf-8") as fh:
                ip_txt = fh.read()
            self.assertIn("Medkit", ip_txt)
            self.assertNotIn("QItem1", ip_txt)
            # Both WeaponData subtables MUST exist distinctly under WeaponData/
            self.assertTrue(os.path.isfile(os.path.join(td, "WeaponData", "WeaponGeneralSetupPrototypes.cfg")))
            self.assertTrue(os.path.isfile(os.path.join(td, "WeaponData", "CharacterWeaponSettingsPrototypes.cfg")))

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
            ["0_plain.pak", "m_base_OC.pak", "z_base_NC.pak", "a_mod_P.pak", "b_mod_P.pak"],
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
