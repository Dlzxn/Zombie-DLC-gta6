"""Automated verification for v0.0.2 ADR-001 VISE plugin, C++ tests, Test 08, and Test 13."""

from __future__ import annotations

import json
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
ASI_PATH = BUNDLE_DIR / "ZombieMode.asi"
SETUP_EXE = BUNDLE_DIR / "ZombieMode-Setup.exe"
CPP_TESTS_EXE = BUNDLE_DIR / "zm_tests.exe"


class V002Adr001Tests(unittest.TestCase):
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
                self.assertTrue(any(tid in t for t in v002_titles), f"Missing {tid}")
            self.assertGreaterEqual(len(s1["seed_created"]), 12)

    def test_v002_adr001_sources_and_decoupling(self) -> None:
        for rel in (
            "AGENTS.md",
            "docs/Zombie-Mode-v0.0.2.md",
            "native/zombiemode/include/zm_save_engine.hpp",
            "native/zombiemode/include/zm_game_adapter.hpp",
            "native/zombiemode/include/zm_menu_fsm.hpp",
            "native/zombiemode/src/zm_save_engine.cpp",
            "native/zombiemode/src/zm_menu_fsm.cpp",
            "native/zombiemode/vise_adapter/vise_abi_v1.h",
            "native/zombiemode/vise_adapter/zm_vise_adapter.hpp",
            "native/zombiemode/vise_adapter/zm_vise_adapter.cpp",
            "native/zombiemode/vise_adapter/vise_plugin_main.cpp",
            "native/zombiemode/launcher/zm_launcher_main.cpp",
            "installer/ZombieMode.iss",
            "installer/vise_helper.ps1",
            "tools/build_v002.py",
        ):
            self.assertTrue((REPO_ROOT / rel).is_file(), f"Missing file: {rel}")

        # ADR-001 invariant: core headers/sources MUST NOT include VISE ABI headers!
        for core_rel in (
            "native/zombiemode/include/zm_save_engine.hpp",
            "native/zombiemode/include/zm_game_adapter.hpp",
            "native/zombiemode/include/zm_menu_fsm.hpp",
            "native/zombiemode/src/zm_save_engine.cpp",
            "native/zombiemode/src/zm_menu_fsm.cpp",
        ):
            txt = (REPO_ROOT / core_rel).read_text(encoding="utf-8")
            self.assertNotIn("vise_abi_v1.h", txt, f"Core file {core_rel} violates ADR-001 coupling rule")
            self.assertNotIn("vise.h", txt, f"Core file {core_rel} violates ADR-001 coupling rule")

    @unittest.skipUnless(platform.system() == "Windows" and CPP_TESTS_EXE.is_file(), "Windows built C++ tests not present")
    def test_v002_cpp_scenarios_04_05_07_09_10_11_12_14_15(self) -> None:
        proc = subprocess.run([str(CPP_TESTS_EXE)], capture_output=True, text=True, timeout=30)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("ALL C++ ADR-001 / SAVEENGINE / FSM TESTS PASSED", proc.stdout)

    @unittest.skipUnless(platform.system() == "Windows" and ASI_PATH.is_file(), "Windows built ZombieMode.asi not present")
    def test_v002_asi_loads_and_exposes_vise_plugin_exports(self) -> None:
        code = (
            "import ctypes, sys\n"
            "asi = ctypes.CDLL(sys.argv[1])\n"
            "asi.ZM_GetBuildInfo.restype = ctypes.c_char_p\n"
            "asi.ZM_GetViseAdapterAbi.restype = ctypes.c_int\n"
            "assert hasattr(asi, 'vise_plugin_init')\n"
            "assert hasattr(asi, 'vise_plugin_shutdown')\n"
            "assert hasattr(asi, 'vise_plugin_start_early')\n"
            "print(asi.ZM_GetBuildInfo().decode('utf-8'))\n"
            "print('ABI=' + str(asi.ZM_GetViseAdapterAbi()))\n"
        )
        proc = subprocess.run([sys.executable, "-c", code, str(ASI_PATH)], capture_output=True, text=True, timeout=20)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("v0.0.2-vise", proc.stdout)
        self.assertIn("ABI=106", proc.stdout)

    @unittest.skipUnless(platform.system() == "Windows" and SETUP_EXE.is_file(), "Windows built ZombieMode-Setup.exe not present")
    def test_08_and_13_installer_vise_checks_probe_migration_and_uninstall(self) -> None:
        local_app = Path(os.environ["LOCALAPPDATA"])
        unins_exe = local_app / "ZombieMode" / "Uninstall" / "unins000.exe"
        test_save_dir = local_app / "ZombieMode" / "Saves" / "_test_inst08_13" / "slot1"
        test_save_file = test_save_dir / "world.zmsave"

        with tempfile.TemporaryDirectory(prefix="zm_inst08_13_") as td:
            # Cyrillic + spaces path
            dummy_vodka = Path(td) / "Тест VODKA 0.9.1"
            dummy_vodka.mkdir(parents=True)
            vodka_exe = dummy_vodka / "vodka.exe"
            launcher_exe = dummy_vodka / "vodka-launcher.exe"
            wrong_exe = dummy_vodka / "random.exe"
            vodka_exe.write_bytes(b"DUMMY_VODKA")
            launcher_exe.write_bytes(b"DUMMY_LAUNCHER")
            wrong_exe.write_bytes(b"WRONG")

            mods_dir = dummy_vodka / "mods"
            plugins_dir = dummy_vodka / "plugins"
            mods_dir.mkdir()
            plugins_dir.mkdir()
            legacy_probe = mods_dir / "ZombieMode.dll"
            legacy_probe.write_bytes(b"OLD_PROBE_DLL")
            other_native = mods_dir / "OtherMod.dll"
            other_native.write_bytes(b"OTHER_NATIVE")
            other_asi = plugins_dir / "vise-menu.asi"
            other_asi.write_bytes(b"OTHER_VISE_PLUGIN")

            try:
                # Test 08a: Wrong file rejected
                r_wrong = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={wrong_exe}"],
                    capture_output=True, text=True, timeout=30,
                )
                self.assertNotEqual(r_wrong.returncode, 0)

                # Test 13a: Missing VISE MUST block install cleanly
                r_novise = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True, text=True, timeout=30,
                )
                self.assertNotEqual(r_novise.returncode, 0, "Installer must refuse when VISE is absent")
                self.assertFalse((plugins_dir / "ZombieMode.asi").exists())

                # Test 13a2: Tampered/wrong ZIP passed via /VISEZIP MUST be rejected by pinned SHA-256!
                bad_zip = Path(td) / "tampered-vise.zip"
                bad_zip.write_bytes(b"PK\x03\x04NOT_THE_OFFICIAL_VISE_BUNDLE")
                r_badzip = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}", f"/VISEZIP={bad_zip}"],
                    capture_output=True, text=True, timeout=45,
                )
                self.assertNotEqual(r_badzip.returncode, 0, "Installer MUST reject ZIP with mismatched SHA-256")
                self.assertFalse((dummy_vodka / "vise_core.dll").exists())
                self.assertFalse((plugins_dir / "ZombieMode.asi").exists())

                # Test 13b1: Two DLLs WITHOUT vise-bundle.json MUST NOT pass as OK!
                (dummy_vodka / "vise_core.dll").write_bytes(b"VISE_CORE")
                (dummy_vodka / "xinput1_4.dll").write_bytes(b"VISE_PROXY")
                r_nomanifest = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True, text=True, timeout=30,
                )
                self.assertNotEqual(r_nomanifest.returncode, 0, "Two DLLs without vise-bundle.json MUST be rejected")

                # Test 13b2: Incomplete VISE (missing profiles\1.0.2.1.json) MUST be rejected
                (dummy_vodka / "vise-bundle.json").write_text(
                    json.dumps({
                        "schema": "vise.bundle_manifest.v1",
                        "version": "1.1.0",
                        "platform": "windows-x64",
                        "target_build": "1.0.2.1",
                        "abi": "1.1",
                        "entry_proxy": "xinput1_4.dll",
                        "core_library": "vise_core.dll",
                    }),
                    encoding="utf-8",
                )
                r_incomplete = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True, text=True, timeout=30,
                )
                self.assertNotEqual(r_incomplete.returncode, 0, "Incomplete VISE missing profiles\\1.0.2.1.json MUST fail")

                # Add required profile file
                (dummy_vodka / "profiles").mkdir(exist_ok=True)
                (dummy_vodka / "profiles" / "1.0.2.1.json").write_text('{"build":"1.0.2.1"}', encoding="utf-8")

                # Test 13b3: Corrupted/unreadable JSON manifest MUST be rejected
                (dummy_vodka / "vise-bundle.json").write_text("{corrupt json", encoding="utf-8")
                r_corrupt = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True, text=True, timeout=30,
                )
                self.assertNotEqual(r_corrupt.returncode, 0, "Corrupted vise-bundle.json MUST be rejected")

                # Test 13b4: Incompatible VISE version / target_build MUST block install cleanly
                (dummy_vodka / "vise-bundle.json").write_text(
                    json.dumps({
                        "schema": "vise.bundle_manifest.v1",
                        "version": "1.0.0",
                        "platform": "windows-x64",
                        "target_build": "1.0.2.1",
                        "abi": "1.1",
                        "entry_proxy": "xinput1_4.dll",
                        "core_library": "vise_core.dll",
                    }),
                    encoding="utf-8",
                )
                r_badvise = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True, text=True, timeout=30,
                )
                self.assertNotEqual(r_badvise.returncode, 0, "Installer must reject VISE < 1.1.0")

                # Full compatible VISE v1.1.0 manifest (matches real vise-bundle.json schema)
                (dummy_vodka / "vise-bundle.json").write_text(
                    json.dumps({
                        "schema": "vise.bundle_manifest.v1",
                        "version": "1.1.0",
                        "platform": "windows-x64",
                        "target_build": "1.0.2.1",
                        "abi": "1.1",
                        "entry_proxy": "xinput1_4.dll",
                        "core_library": "vise_core.dll",
                    }),
                    encoding="utf-8",
                )

                # Test 08b & 13c: Install via vodka-launcher.exe over legacy probe DLL ->
                # plugins\ZombieMode.asi installed, mods\ZombieMode.dll safely disabled (no double load!), other mods untouched!
                r_ok1 = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={launcher_exe}"],
                    capture_output=True, text=True, timeout=60,
                )
                self.assertEqual(r_ok1.returncode, 0, r_ok1.stdout + r_ok1.stderr)
                self.assertTrue((plugins_dir / "ZombieMode.asi").is_file())
                self.assertTrue((local_app / "ZombieMode" / "Launcher" / "ZombieMode-Launcher.exe").is_file())
                self.assertFalse(legacy_probe.exists(), "Legacy mods\\ZombieMode.dll must be disabled to prevent double loading")
                self.assertTrue((mods_dir / "ZombieMode.dll.probe-disabled").is_file())
                self.assertEqual(other_native.read_bytes(), b"OTHER_NATIVE")
                self.assertEqual(other_asi.read_bytes(), b"OTHER_VISE_PLUGIN")
                self.assertEqual(vodka_exe.read_bytes(), b"DUMMY_VODKA")

                # Upgrade / re-install on existing VISE
                r_ok2 = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True, text=True, timeout=60,
                )
                self.assertEqual(r_ok2.returncode, 0)
                self.assertTrue((plugins_dir / "ZombieMode.asi").is_file())

                # Uninstall -> ZombieMode.asi removed, VISE + other plugins + ZombieMode saves PRESERVED!
                test_save_dir.mkdir(parents=True, exist_ok=True)
                test_save_file.write_text("KEEP_SAVES_OK", encoding="utf-8")
                self.assertTrue(unins_exe.is_file())
                r_un = subprocess.run([str(unins_exe), "/VERYSILENT", "/NORESTART"], capture_output=True, text=True, timeout=60)
                self.assertEqual(r_un.returncode, 0)
                self.assertFalse((plugins_dir / "ZombieMode.asi").exists())
                self.assertTrue((dummy_vodka / "vise_core.dll").is_file(), "Uninstall MUST keep VISE working for other mods")
                self.assertEqual(other_asi.read_bytes(), b"OTHER_VISE_PLUGIN")
                self.assertTrue(test_save_file.is_file(), "Uninstall MUST preserve ZombieMode saves")

                # Re-install -> plugin back, saves still intact
                r_ok3 = subprocess.run(
                    [str(SETUP_EXE), "/VERYSILENT", "/NORESTART", f"/VODKAEXE={vodka_exe}"],
                    capture_output=True, text=True, timeout=60,
                )
                self.assertEqual(r_ok3.returncode, 0)
                self.assertEqual(test_save_file.read_text(encoding="utf-8"), "KEEP_SAVES_OK")
            finally:
                if unins_exe.is_file():
                    subprocess.run([str(unins_exe), "/VERYSILENT", "/NORESTART"], capture_output=True, timeout=60)
                if (local_app / "ZombieMode" / "Saves" / "_test_inst08_13").exists():
                    shutil.rmtree(local_app / "ZombieMode" / "Saves" / "_test_inst08_13", ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
