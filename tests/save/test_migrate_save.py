import datetime
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools"))

import migrate_save  # noqa: E402


def write_bytes(path: Path, data: bytes, mtime: float | None = None) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    if mtime is not None:
        os.utime(path, (mtime, mtime))


class TestMigrateSave(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _make_saved_tree(self, name: str = "Saved", plat: str = "STEAM") -> Path:
        saved = self.root / "Stalker2" / name
        sg = saved / plat / "SaveGames"
        write_bytes(sg / "Data" / "camp0.sav", b"DATA_CAMP0", mtime=1700000100.0)
        write_bytes(sg / "Thumbnails" / "thumb0.png", b"THUMB0", mtime=1700000200.0)
        write_bytes(sg / "TempCampaigns" / "temp0.sav", b"TEMP0", mtime=1700000300.0)
        write_bytes(sg / "ExtraTop.cfg", b"EXTRA", mtime=1700000400.0)
        write_bytes(sg / "Data" / "stale.tmp", b"SKIP_TMP")
        write_bytes(sg / "root_junk.TMP", b"SKIP_TMP_ROOT")
        write_bytes(sg / "Host" / "ignored.sav", b"SKIP_HOST_DIR")
        write_bytes(sg / "Client" / "ignored.sav", b"SKIP_CLIENT_DIR")
        write_bytes(sg / "NolaMeta" / "ignored.sav", b"SKIP_META_DIR")
        write_bytes(sg / "CampaignsSave.sav", b"SOLO_IDX", mtime=1700000500.0)
        return saved

    def test_basic_migration_order_timestamps_and_skips(self) -> None:
        saved = self._make_saved_tree("Saved", "STEAM")
        client_file = saved / "STEAM" / "SaveGamesNOLA" / "Client" / "CampaignsSave.sav"
        meta_file = (
            saved / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta" / "vault_main.sav"
        )
        write_bytes(client_file, b"CLIENT_KEEP")
        write_bytes(meta_file, b"META_KEEP")

        order: list[str] = []
        orig_copy = migrate_save.copy_file_atomic

        def spy_copy(src: Path, dst: Path, overwrite: bool = True) -> bool:
            order.append(
                dst.relative_to(saved / "STEAM" / "SaveGamesNOLA" / "Host").as_posix()
            )
            return orig_copy(src, dst, overwrite=overwrite)

        with mock.patch.object(migrate_save, "copy_file_atomic", side_effect=spy_copy):
            res = migrate_save.migrate_platform(
                saved / "STEAM", "SaveGamesNOLA", log=lambda _: None
            )

        self.assertEqual(res["copied"], 5)
        # Subdirs first, top-level files second, CampaignsSave.sav last
        self.assertEqual(order[-1], "CampaignsSave.sav")
        self.assertEqual(order[-2], "ExtraTop.cfg")
        self.assertEqual(
            set(order[:3]),
            {
                "Data/camp0.sav",
                "TempCampaigns/temp0.sav",
                "Thumbnails/thumb0.png",
            },
        )

        host = saved / "STEAM" / "SaveGamesNOLA" / "Host"
        self.assertEqual((host / "Data" / "camp0.sav").read_bytes(), b"DATA_CAMP0")
        self.assertEqual((host / "Thumbnails" / "thumb0.png").read_bytes(), b"THUMB0")
        self.assertEqual((host / "TempCampaigns" / "temp0.sav").read_bytes(), b"TEMP0")
        self.assertEqual((host / "ExtraTop.cfg").read_bytes(), b"EXTRA")
        self.assertEqual((host / "CampaignsSave.sav").read_bytes(), b"SOLO_IDX")
        self.assertAlmostEqual(
            (host / "CampaignsSave.sav").stat().st_mtime, 1700000500.0, places=2
        )

        # Skipped *.tmp and Host/Client/NolaMeta inside SaveGames
        self.assertFalse((host / "Data" / "stale.tmp").exists())
        self.assertFalse((host / "root_junk.TMP").exists())
        self.assertFalse((host / "Host").exists())
        self.assertFalse((host / "Client").exists())
        self.assertFalse((host / "NolaMeta" / "ignored.sav").exists())

        # Untouched SaveGames, Client, and Host\NolaMeta
        self.assertEqual(
            (saved / "STEAM" / "SaveGames" / "CampaignsSave.sav").read_bytes(),
            b"SOLO_IDX",
        )
        self.assertEqual(client_file.read_bytes(), b"CLIENT_KEEP")
        self.assertEqual(meta_file.read_bytes(), b"META_KEEP")

    def test_refuses_existing_host_without_overwrite(self) -> None:
        saved = self._make_saved_tree()
        host_idx = saved / "STEAM" / "SaveGamesNOLA" / "Host" / "CampaignsSave.sav"
        write_bytes(host_idx, b"EXISTING_HOST")

        with self.assertRaises(migrate_save.MigrationError):
            migrate_save.migrate_platform(
                saved / "STEAM", "SaveGamesNOLA", overwrite=False, log=lambda _: None
            )

        self.assertEqual(host_idx.read_bytes(), b"EXISTING_HOST")

    def test_overwrite_with_backup_outside_coopsavedir_preserves_nolameta(self) -> None:
        saved = self._make_saved_tree()
        host = saved / "STEAM" / "SaveGamesNOLA" / "Host"
        write_bytes(host / "CampaignsSave.sav", b"OLD_HOST_IDX")
        write_bytes(host / "Data" / "old.sav", b"OLD_DATA")
        write_bytes(host / "Thumbnails" / "old.png", b"OLD_THUMB")
        write_bytes(host / "TempCampaigns" / "old.tmp.sav", b"OLD_TEMP")
        meta = host / "NolaMeta" / "vault_stash.sav"
        write_bytes(meta, b"META_MUST_STAY")
        client = saved / "STEAM" / "SaveGamesNOLA" / "Client" / "CampaignsSave.sav"
        write_bytes(client, b"CLIENT_MUST_STAY")

        fixed_now = datetime.datetime(2026, 12, 9, 22, 15, 30)
        res = migrate_save.migrate_platform(
            saved / "STEAM",
            "SaveGamesNOLA",
            overwrite=True,
            backup=True,
            now=fixed_now,
            log=lambda _: None,
        )

        backup_dir = res["backup_dir"]
        self.assertIsNotNone(backup_dir)
        assert isinstance(backup_dir, Path)
        # Backup must be outside <coopsavedir> root (SaveGamesNOLA)
        self.assertEqual(backup_dir.parent, saved / "STEAM")
        self.assertNotIn("SaveGamesNOLA" + os.sep, str(backup_dir) + os.sep)
        self.assertEqual(backup_dir.name, "SaveGamesNOLA_backup_20261209_221530")
        self.assertEqual(
            (backup_dir / "CampaignsSave.sav").read_bytes(), b"OLD_HOST_IDX"
        )
        self.assertEqual((backup_dir / "Data" / "old.sav").read_bytes(), b"OLD_DATA")
        self.assertEqual(
            (backup_dir / "Thumbnails" / "old.png").read_bytes(), b"OLD_THUMB"
        )
        self.assertEqual(
            (backup_dir / "TempCampaigns" / "old.tmp.sav").read_bytes(), b"OLD_TEMP"
        )
        self.assertFalse((backup_dir / "NolaMeta").exists())

        # Host updated, NolaMeta + Client preserved
        self.assertEqual((host / "CampaignsSave.sav").read_bytes(), b"SOLO_IDX")
        self.assertEqual(meta.read_bytes(), b"META_MUST_STAY")
        self.assertEqual(client.read_bytes(), b"CLIENT_MUST_STAY")

    def test_dry_run_makes_no_changes(self) -> None:
        saved = self._make_saved_tree()
        host = saved / "STEAM" / "SaveGamesNOLA" / "Host"
        write_bytes(host / "CampaignsSave.sav", b"OLD_IDX")

        res = migrate_save.migrate_platform(
            saved / "STEAM",
            "SaveGamesNOLA",
            dry_run=True,
            overwrite=True,
            backup=True,
            log=lambda _: None,
        )
        self.assertTrue(res["dry_run"])
        self.assertEqual(res["copied"], 0)
        self.assertEqual(res["planned"], 5)
        self.assertEqual((host / "CampaignsSave.sav").read_bytes(), b"OLD_IDX")
        self.assertFalse((saved / "STEAM" / "SaveGamesNOLA" / "Host" / "Data").exists())
        backups = [p for p in (saved / "STEAM").iterdir() if "backup" in p.name]
        self.assertEqual(backups, [])

    def test_reads_coopsavedir_from_flags_and_cli_override(self) -> None:
        saved = self._make_saved_tree("Saved_dev", "NULL")
        write_bytes(
            saved / "NOLA" / "flags.txt",
            b"\xef\xbb\xbf# comment\ncoopsavedir=CustomCoop # trailing\n",
        )
        self.assertEqual(migrate_save.read_coopsavedir_from_flags(saved), "CustomCoop")

        with mock.patch.object(
            migrate_save, "find_running_stalker2_processes", return_value=[]
        ):
            rc = migrate_save.main(["--saved-dir", str(saved), "--platform", "NULL"])
        self.assertEqual(rc, 0)
        self.assertEqual(
            (saved / "NULL" / "CustomCoop" / "Host" / "CampaignsSave.sav").read_bytes(),
            b"SOLO_IDX",
        )

        with mock.patch.object(
            migrate_save, "find_running_stalker2_processes", return_value=[]
        ):
            rc2 = migrate_save.main(
                [
                    "--saved-dir",
                    str(saved),
                    "--platform",
                    "NULL",
                    "--coopsavedir",
                    "CliCoop",
                ]
            )
        self.assertEqual(rc2, 0)
        self.assertEqual(
            (saved / "NULL" / "CliCoop" / "Host" / "CampaignsSave.sav").read_bytes(),
            b"SOLO_IDX",
        )

    def test_refuses_while_stalker2_running_unless_force(self) -> None:
        saved = self._make_saved_tree("Saved", "STEAM")
        with mock.patch.object(
            migrate_save,
            "find_running_stalker2_processes",
            return_value=["Stalker2-Win64-Shipping.exe"],
        ):
            rc = migrate_save.main(["--saved-dir", str(saved), "--platform", "STEAM"])
            self.assertEqual(rc, 1)
            self.assertFalse(
                (
                    saved / "STEAM" / "SaveGamesNOLA" / "Host" / "CampaignsSave.sav"
                ).exists()
            )

            rc_force = migrate_save.main(
                ["--saved-dir", str(saved), "--platform", "STEAM", "--force"]
            )
            self.assertEqual(rc_force, 0)
            self.assertTrue(
                (
                    saved / "STEAM" / "SaveGamesNOLA" / "Host" / "CampaignsSave.sav"
                ).is_file()
            )

    def test_suffix_and_all_platforms_discovery(self) -> None:
        saved = self._make_saved_tree("Saved_qa", "STEAM")
        write_bytes(saved / "NULL" / "SaveGames" / "Data" / "n0.sav", b"NULL_DATA")
        write_bytes(saved / "NULL" / "SaveGames" / "CampaignsSave.sav", b"NULL_IDX")

        with (
            mock.patch.dict(os.environ, {"LOCALAPPDATA": str(self.root)}),
            mock.patch.object(
                migrate_save, "find_running_stalker2_processes", return_value=[]
            ),
        ):
            rc = migrate_save.main(["--suffix", "qa", "--platform", "all"])
        self.assertEqual(rc, 0)
        self.assertEqual(
            (
                saved / "STEAM" / "SaveGamesNOLA" / "Host" / "CampaignsSave.sav"
            ).read_bytes(),
            b"SOLO_IDX",
        )
        self.assertEqual(
            (
                saved / "NULL" / "SaveGamesNOLA" / "Host" / "CampaignsSave.sav"
            ).read_bytes(),
            b"NULL_IDX",
        )

    def test_suffix_falls_back_to_base_flags_and_blocks_partial_host(self) -> None:
        base_saved = self._make_saved_tree("Saved", "STEAM")
        write_bytes(base_saved / "NOLA" / "flags.txt", b"coopsavedir=BaseCoop\n")
        qa_saved = self._make_saved_tree("Saved_qa2", "STEAM")
        self.assertEqual(migrate_save.read_coopsavedir_from_flags(qa_saved), "BaseCoop")

        # Partial Host\Data without CampaignsSave.sav refuses unless --overwrite.
        write_bytes(
            qa_saved / "STEAM" / "SaveGamesNOLA" / "Host" / "Data" / "partial.sav",
            b"PARTIAL",
        )
        with self.assertRaises(migrate_save.MigrationError):
            migrate_save.migrate_platform(
                qa_saved / "STEAM", "SaveGamesNOLA", overwrite=False
            )


if __name__ == "__main__":
    unittest.main()
