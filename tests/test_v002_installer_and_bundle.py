"""Automated verification for v0.0.2 tracker schema, native DLL probe, and Test 08 installer flow."""

from __future__ import annotations

import os
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = REPO_ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from mod_infra.github_backend import MockTrackerBackend  # noqa: E402
from mod_infra.tracker_sync import sync_tracker  # noqa: E402

BUNDLE_DIR = REPO_ROOT / "build" / "v0.0.2-candidate"
DLL_PATH = BUNDLE_DIR / "ZombieMode.dll"
SETUP_EXE = BUNDLE_DIR / "ZombieMode-Setup.exe"
CPP_TESTS_EXE = BUNDLE_DIR / "zm_tests.exe"


class V002FoundationTests(unittest.TestCase):
    def test_v002_tracker_schema_and_idempotent_sync(self) -> None:
        with tempfile.TemporaryDirectory(prefix="zm_v002_schema_") as td:
            backend = MockTrackerBackend(Path(td) / "mock.json")
            schema = REPO_ROOT / "tools" / "tracker_schema.json"
            s1 = sync_tracker(backend, schema, create_seed_issues=True)
            s2 = sync_tracker(backend, schema, create_seed_issues=True)

            self.assertEqual(s2["seed_created"], [])
            milestones = {m["title"] for m in backend.list_milestones()}
            self.assertIn("v0.0.2", milestones)

            v002_titles = [
                i["title"] for i in backend.list_issues(state="all") if i.get("milestone") == "v0.0.2"
            ]
            for tid in ("ZM-01", "ZM-02", "ZM-03", "ZM-04", "ZM-05", "ZM-06"):
                self.assertTrue(any(tid in t for t in v002_titles), f"Missing {tid} in v0.0.2 milestone")
            self.assertGreaterEqual(len(s1["seed_created"]), 12)

    def test_v002_sources_and_installer_script_present(self) -> None:
        for rel in (
            "native/zombiemode/include/zm_save_engine.hpp",
            "native/zombiemode/src/zm_save_engine.cpp",
            "native/zombiemode/include/zm_menu_fsm.hpp",
            "native/zombiemode/src/zm_menu_fsm.cpp",
            "native/zombiemode/include/zm_runtime_probe.hpp",
            "native/zombiemode/src/zm_runtime_probe.cpp",
            "native/zombiemode/src/dllmain.cpp",
            "native/zombiemode/tests/zm_tests.cpp",
            "installer/ZombieMode.iss",
            "installer/ZombieMode-README.txt",
            "tools/build_v002.py",
        ):
            self.assertTrue((REPO_ROOT / rel).is_file(), f"Missing expected v0.0.2 file: {rel}")

        iss = (REPO_ROOT / "installer" / "ZombieMode.iss").read_text(encoding="utf-8")
        self.assertIn("vodka-launcher.exe", iss)
        self.assertIn("CreateInputFilePage", iss)
        self.assertNotIn("Saves", iss.split("[UninstallDelete]")[1].split("[Code]")[0].replace("; Remove ONLY our own files; NEVER delete %LOCALAPPDATA%\\ZombieMode\\Saves or other mods!", ""))

    @unittest.skipUnless(platform.system() == "Windows" and CPP_TESTS_EXE.is_file(), "Windows built C++ tests not present")
    def test_v002_cpp_save_engine_and_fsm_suite(self) -> None:
        proc = subprocess.run([str(CPP_TESTS_EXE)], capture_output=True, text=True, timeout=30)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("ALL C++ ZM-02/FSM TESTS PASSED", proc.stdout)

    @unittest.skipUnless(platform.system() == "Windows" and DLL_PATH.is_file(), "Windows built ZombieMode.dll not present")
    def test_v002_dll_loads_and_reports_fail_closed(self) -> None:
        with tempfile.TemporaryDirectory(prefix="zm_dll_probe_") as td:
            env = os.environ.copy()
            env["LOCALAPPDATA"] = td
            code = (
                "import ctypes, sys\n"
                "dll = ctypes.CDLL(sys.argv[1])\n"
                "dll.ZM_GetBuildInfo.restype = ctypes.c_char_p\n"
                "dll.ZM_GetFailClosedStatus.restype = ctypes.c_int\n"
                "print(dll.ZM_GetBuildInfo().decode('utf-8'))\n"
                "print('FAIL_CLOSED=' + str(dll.ZM_GetFailClosedStatus()))\n"
            )
            proc = subprocess.run([sys.executable, "-c", code, str(DLL_PATH)], env=env, capture_output=True, text=True, timeout=20)
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            self.assertIn("v0.0.2-probe", proc.stdout)
            self.assertIn("FAIL_CLOSED=1", proc.stdout)

    @unittest.skipUnless(platform.system() == "Windows" and SETUP_EXE.is_file(), "Windows built ZombieMode-Setup.exe not present")
    def test_08_installer_invalid_install_upgrade_uninstall_preserve_saves(self) -> None:
        local_app = Path(os.environ["LOCALAPPDATA"])
        unins_exe = local_app / "ZombieMode" / "Uninstall" / "unins000.exe"
        test_save_dir = local_app / "ZombieMode" / "Saves" / "_test_installer_08" / "slot1"
        test_save_file = test_save_dir / "world.zmsave"

        with tempfile.TemporaryDirectory(prefix="zm_inst08_") as td:
            # Test path with BOTH spaces and Cyrillic characters!
            dummy_vodka = Path(td) / "Тест VODKA 0.9.1"
            dummy_vodka.mkdir(parents=True)
            vodka_exe = dummy_vodka / "vodka.exe"
            launcher_exe = dummy_vodka / "vodka-launcher.exe"
            wrong_exe = dummy_vodka / "random.exe"
            vodka_exe.write_bytes(b"DUMMY_VODKA_BINARY")
            launcher_exe.write_bytes(b"DUMMY_LAUNCHER_BINARY")
            wrong_exe.write_bytes(b"NOT_VODKA")

            # Existing third-party mod must NEVER be touched or deleted
            mods_dir = dummy_vodka / "mods"
            mods_dir.mkdir()
            other_mod = mods_dir / "OtherMod.dll"
            other_mod.write_bytes(b"OTHER_MOD_CONTENT")

            try:
                # 1. Invalid file selection must fail cleanly and change NOTHING
                bad = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={wrong_exe}"],
                    capture_output=True,
                    text=True,
                    timeout=30,
                )
                self.assertNotEqual(bad.returncode, 0, "Installer must reject non-vodka executable")
                self.assertFalse((mods_dir / "ZombieMode.dll").exists())

                # 2. Valid install via vodka-launcher.exe (resolves adjacent vodka.exe)
                ok1 = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={launcher_exe}"],
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
                self.assertEqual(ok1.returncode, 0, ok1.stdout + ok1.stderr)
                self.assertTrue((mods_dir / "ZombieMode.dll").is_file())
                self.assertTrue((mods_dir / "ZombieMode-README.txt").is_file())
                self.assertFalse((mods_dir / "mods").exists(), "Must never create mods\\mods")
                self.assertEqual(vodka_exe.read_bytes(), b"DUMMY_VODKA_BINARY")
                self.assertEqual(other_mod.read_bytes(), b"OTHER_MOD_CONTENT")

                # 3. Re-install / upgrade over existing installation
                ok2 = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
                self.assertEqual(ok2.returncode, 0, ok2.stdout + ok2.stderr)
                self.assertTrue((mods_dir / "ZombieMode.dll").is_file())

                # 4. Create synthetic mod save, then uninstall -> DLL gone, other mod + saves PRESERVED
                test_save_dir.mkdir(parents=True, exist_ok=True)
                test_save_file.write_text("KEEP_MY_PROGRESS", encoding="utf-8")
                self.assertTrue(unins_exe.is_file(), f"Expected uninstaller at {unins_exe}")

                un = subprocess.run([str(unins_exe), "/VERYSILENT", "/NORESTART"], capture_output=True, text=True, timeout=60)
                self.assertEqual(un.returncode, 0, un.stdout + un.stderr)
                self.assertFalse((mods_dir / "ZombieMode.dll").exists())
                self.assertEqual(other_mod.read_bytes(), b"OTHER_MOD_CONTENT")
                self.assertEqual(vodka_exe.read_bytes(), b"DUMMY_VODKA_BINARY")
                self.assertTrue(test_save_file.is_file(), "Uninstall MUST preserve ZombieMode saves!")
                self.assertEqual(test_save_file.read_text(encoding="utf-8"), "KEEP_MY_PROGRESS")

                # 5. Re-install -> DLL restored and previous saves still intact
                ok3 = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
                self.assertEqual(ok3.returncode, 0, ok3.stdout + ok3.stderr)
                self.assertTrue((mods_dir / "ZombieMode.dll").is_file())
                self.assertEqual(test_save_file.read_text(encoding="utf-8"), "KEEP_MY_PROGRESS")
            finally:
                if unins_exe.is_file():
                    subprocess.run([str(unins_exe), "/VERYSILENT", "/NORESTART"], capture_output=True, timeout=60)
                if (local_app / "ZombieMode" / "Saves" / "_test_installer_08").exists():
                    shutil.rmtree(local_app / "ZombieMode" / "Saves" / "_test_installer_08", ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
