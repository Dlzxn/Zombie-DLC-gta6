#!/usr/bin/env python3
"""Repeatable Windows x64 build script for ZombieMode v0.0.2-vise (VISE .asi plugin, C++ tests, Inno Setup installer)."""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
NATIVE_DIR = REPO_ROOT / "native" / "zombiemode"
INSTALLER_ISS = REPO_ROOT / "installer" / "ZombieMode.iss"
OUT_DIR = REPO_ROOT / "build" / "v0.0.2-candidate"


def find_vcvars64() -> Path:
    vswhere = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe")
    candidates: list[Path] = []
    if vswhere.is_file():
        res = subprocess.run(
            [str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
            capture_output=True,
            text=True,
        )
        if res.returncode == 0 and res.stdout.strip():
            base = Path(res.stdout.strip())
            candidates.append(base / "VC" / "Auxiliary" / "Build" / "vcvars64.bat")
    candidates.append(Path(r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"))
    candidates.append(Path(r"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"))
    for c in candidates:
        if c.is_file():
            return c
    raise FileNotFoundError("Visual Studio 2022 vcvars64.bat not found")


def find_iscc() -> Path | None:
    found = shutil.which("ISCC")
    if found:
        return Path(found)
    local = Path(os.environ.get("LOCALAPPDATA", "")) / "Programs" / "Inno Setup 6" / "ISCC.exe"
    for p in (
        local,
        Path(r"C:\Program Files (x86)\Inno Setup 6\ISCC.exe"),
        Path(r"C:\Program Files\Inno Setup 6\ISCC.exe"),
    ):
        if p.is_file():
            return p
    return None


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def run_with_vcvars(vcvars: Path, cmd_line: str, cwd: Path) -> None:
    full_cmd = f'call "{vcvars}" >nul && {cmd_line}'
    proc = subprocess.run(full_cmd, cwd=str(cwd), shell=True, text=True, capture_output=True)
    if proc.returncode != 0:
        print(proc.stdout)
        print(proc.stderr, file=sys.stderr)
        raise RuntimeError(f"Build command failed ({proc.returncode}): {cmd_line}")
    if proc.stdout.strip():
        print(proc.stdout.strip())


def main() -> int:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    obj_dir = OUT_DIR / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    vcvars = find_vcvars64()
    inc = NATIVE_DIR / "include"
    vise_inc = NATIVE_DIR / "vise_adapter"

    # 1. Build VISE plugin (ZombieMode.asi) — ADR-001 primary artifact
    src_asi = [
        NATIVE_DIR / "src" / "zm_save_engine.cpp",
        NATIVE_DIR / "src" / "zm_menu_fsm.cpp",
        NATIVE_DIR / "src" / "zm_zombie_engine.cpp",
        NATIVE_DIR / "src" / "zm_inventory_engine.cpp",
        NATIVE_DIR / "src" / "zm_safehouse_engine.cpp",
        NATIVE_DIR / "vise_adapter" / "zm_boot_cinema.cpp",
        NATIVE_DIR / "vise_adapter" / "zm_vise_adapter.cpp",
        NATIVE_DIR / "vise_adapter" / "zm_zombie_runtime.cpp",
        NATIVE_DIR / "vise_adapter" / "zm_survival_world.cpp",
        NATIVE_DIR / "vise_adapter" / "zm_safehouse_bridge.cpp",
        NATIVE_DIR / "vise_adapter" / "vise_plugin_main.cpp",
    ]
    asi_out = OUT_DIR / "ZombieMode.asi"
    res_out = obj_dir / "zm_version.res"
    rc_src = NATIVE_DIR / "vise_adapter" / "zm_version.rc"
    print("1) Compiling ZombieMode.asi (VISE ABI 1.6+ plugin, x64, static CRT /MT, UTF-8 + VERSIONINFO)...")
    run_with_vcvars(vcvars, f'rc.exe /nologo /fo "{res_out}" "{rc_src}"', REPO_ROOT)
    cl_asi = (
        f'cl.exe /nologo /std:c++17 /utf-8 /O2 /MT /EHsc /W4 /LD '
        f'/I"{inc}" /I"{vise_inc}" '
        + " ".join(f'"{s}"' for s in src_asi)
        + f' "{res_out}" /Fo"{obj_dir}\\\\" /Fe"{asi_out}" /link xinput.lib user32.lib gdi32.lib d2d1.lib dwrite.lib windowscodecs.lib ole32.lib'
    )
    run_with_vcvars(vcvars, cl_asi, REPO_ROOT)

    # 1b. Build native isolated mode/profile launcher (ZombieMode-Launcher.exe)
    src_launcher = [
        NATIVE_DIR / "src" / "zm_save_engine.cpp",
        NATIVE_DIR / "launcher" / "zm_launcher_main.cpp",
    ]
    launcher_out = OUT_DIR / "ZombieMode-Launcher.exe"
    print("1b) Compiling ZombieMode-Launcher.exe (isolated profile/mode GUI launcher, x64, /MT, UTF-8)...")
    cl_launcher = (
        f'cl.exe /nologo /std:c++17 /utf-8 /O2 /MT /EHsc /W4 '
        f'/I"{inc}" '
        + " ".join(f'"{s}"' for s in src_launcher)
        + f' /Fo"{obj_dir}\\\\" /Fe"{launcher_out}" /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib'
    )
    run_with_vcvars(vcvars, cl_launcher, REPO_ROOT)
    lproc = subprocess.run([str(launcher_out), "--self-test"], capture_output=True, text=True, timeout=15)
    if lproc.returncode != 0:
        raise RuntimeError(f"ZombieMode-Launcher.exe --self-test failed ({lproc.returncode})")

    # 2. Build & run decoupled C++ core unit tests (zm_tests.exe)
    src_tests = [
        NATIVE_DIR / "src" / "zm_save_engine.cpp",
        NATIVE_DIR / "src" / "zm_menu_fsm.cpp",
        NATIVE_DIR / "src" / "zm_zombie_engine.cpp",
        NATIVE_DIR / "src" / "zm_inventory_engine.cpp",
        NATIVE_DIR / "tests" / "zm_tests.cpp",
    ]
    tests_out = OUT_DIR / "zm_tests.exe"
    print("2) Compiling and running C++ ADR-001 core unit tests (zm_tests.exe)...")
    cl_tests = (
        f'cl.exe /nologo /std:c++17 /utf-8 /O2 /MT /EHsc /W4 '
        f'/I"{inc}" '
        + " ".join(f'"{s}"' for s in src_tests)
        + f' /Fo"{obj_dir}\\\\" /Fe"{tests_out}"'
    )
    run_with_vcvars(vcvars, cl_tests, REPO_ROOT)
    tproc = subprocess.run([str(tests_out)], capture_output=True, text=True)
    print(tproc.stdout.strip())
    if tproc.returncode != 0:
        print(tproc.stderr, file=sys.stderr)
        return 1

    # 2b. Build & run TASK-01 Safehouse Fortification C++ unit tests (8 tests!)
    src_sh_tests = [
        NATIVE_DIR / "src" / "zm_safehouse_engine.cpp",
        NATIVE_DIR / "tests" / "zm_safehouse_tests.cpp",
    ]
    sh_tests_out = OUT_DIR / "zm_safehouse_tests.exe"
    print("2b) Compiling and running TASK-01 Safehouse Fortification unit tests (zm_safehouse_tests.exe)...")
    cl_sh_tests = (
        f'cl.exe /nologo /std:c++17 /utf-8 /O2 /MT /EHsc /W4 '
        f'/I"{inc}" '
        + " ".join(f'"{s}"' for s in src_sh_tests)
        + f' /Fo"{obj_dir}\\\\" /Fe"{sh_tests_out}"'
    )
    run_with_vcvars(vcvars, cl_sh_tests, REPO_ROOT)
    stproc = subprocess.run([str(sh_tests_out)], capture_output=True, text=True)
    print(stproc.stdout.strip())
    if stproc.returncode != 0:
        print(stproc.stderr, file=sys.stderr)
        return 1

    # 3. Verify ASI exports & OS-only DLL dependencies via dumpbin
    print("3) Verifying ZombieMode.asi exports & dependencies (dumpbin)...")
    run_with_vcvars(vcvars, f'dumpbin /exports "{asi_out}"', REPO_ROOT)
    run_with_vcvars(vcvars, f'dumpbin /dependents "{asi_out}"', REPO_ROOT)

    shutil.copy2(REPO_ROOT / "installer" / "ZombieMode-README.txt", OUT_DIR / "ZombieMode-README.txt")

    # Copy GTA VI mode selector & loading slideshow artworks next to build outputs
    art_src_dir = REPO_ROOT / "assets" / "art"
    art_out_dir = OUT_DIR / "ZombieModeArt"
    art_out_dir.mkdir(parents=True, exist_ok=True)
    if art_src_dir.is_dir():
        for img in sorted(list(art_src_dir.glob("*.jpg")) + list(art_src_dir.glob("*.png"))):
            shutil.copy2(img, art_out_dir / img.name)

    # 4. Build VISE-aware Windows installer (ZombieMode-Setup.exe)
    setup_exe = OUT_DIR / "ZombieMode-Setup.exe"
    iscc = find_iscc()
    if iscc is not None:
        print(f"4) Compiling VISE-aware Windows installer via Inno Setup 6 ({iscc})...")
        iproc = subprocess.run([str(iscc), str(INSTALLER_ISS)], cwd=str(REPO_ROOT), capture_output=True, text=True)
        if iproc.returncode != 0:
            print(iproc.stdout)
            print(iproc.stderr, file=sys.stderr)
            return 1
        print(f"Installer built: {setup_exe}")
    else:
        print("4) Inno Setup 6 (ISCC.exe) not found; skipped installer build.")

    manifest = {
        "version": "0.0.2-vise",
        "target_game": "GTA VI 1.0.2.1",
        "target_runner": "VODKA 0.9.1",
        "required_framework": "VISE v1.1.0+ (ABI 1.6+)",
        "artifacts": {
            "ZombieMode.asi": {"bytes": asi_out.stat().st_size, "sha256": sha256_file(asi_out)},
            "ZombieMode-Launcher.exe": {"bytes": launcher_out.stat().st_size, "sha256": sha256_file(launcher_out)},
            "ZombieMode-README.txt": {
                "bytes": (OUT_DIR / "ZombieMode-README.txt").stat().st_size,
                "sha256": sha256_file(OUT_DIR / "ZombieMode-README.txt"),
            },
        },
    }
    if setup_exe.is_file():
        manifest["artifacts"]["ZombieMode-Setup.exe"] = {
            "bytes": setup_exe.stat().st_size,
            "sha256": sha256_file(setup_exe),
        }
    (OUT_DIR / "SHA256SUMS.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
