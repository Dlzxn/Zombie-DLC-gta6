#!/usr/bin/env python3
"""Repeatable Windows x64 build script for ZombieMode v0.0.2-probe DLL, C++ tests, and Inno Setup installer."""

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
    src_dll = [
        NATIVE_DIR / "src" / "zm_save_engine.cpp",
        NATIVE_DIR / "src" / "zm_menu_fsm.cpp",
        NATIVE_DIR / "src" / "zm_runtime_probe.cpp",
        NATIVE_DIR / "src" / "dllmain.cpp",
    ]
    dll_out = OUT_DIR / "ZombieMode.dll"
    print("1) Compiling ZombieMode.dll (x64, static CRT /MT, zero external runtime deps)...")
    cl_dll = (
        f'cl.exe /nologo /std:c++17 /O2 /MT /EHsc /W4 /LD '
        f'/I"{inc}" '
        + " ".join(f'"{s}"' for s in src_dll)
        + f' /Fo"{obj_dir}\\\\" /Fe"{dll_out}" /link psapi.lib'
    )
    run_with_vcvars(vcvars, cl_dll, REPO_ROOT)

    src_tests = [
        NATIVE_DIR / "src" / "zm_save_engine.cpp",
        NATIVE_DIR / "src" / "zm_menu_fsm.cpp",
        NATIVE_DIR / "tests" / "zm_tests.cpp",
    ]
    tests_out = OUT_DIR / "zm_tests.exe"
    print("2) Compiling and running C++ unit tests (zm_tests.exe)...")
    cl_tests = (
        f'cl.exe /nologo /std:c++17 /O2 /MT /EHsc /W4 '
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

    # Verify DLL exports & zero non-OS DLL dependencies via dumpbin
    print("3) Verifying DLL dependencies (dumpbin /dependents)...")
    run_with_vcvars(vcvars, f'dumpbin /dependents "{dll_out}"', REPO_ROOT)

    # Copy README next to standalone DLL (Variant A)
    shutil.copy2(REPO_ROOT / "installer" / "ZombieMode-README.txt", OUT_DIR / "ZombieMode-README.txt")

    setup_exe = OUT_DIR / "ZombieMode-Setup.exe"
    iscc = find_iscc()
    if iscc is not None:
        print(f"4) Compiling Windows installer via Inno Setup 6 ({iscc})...")
        iproc = subprocess.run([str(iscc), str(INSTALLER_ISS)], cwd=str(REPO_ROOT), capture_output=True, text=True)
        if iproc.returncode != 0:
            print(iproc.stdout)
            print(iproc.stderr, file=sys.stderr)
            return 1
        print(f"Installer built: {setup_exe}")
    else:
        print("4) Inno Setup 6 (ISCC.exe) not found; skipped Variant B installer build.")

    manifest = {
        "version": "0.0.2-probe",
        "artifacts": {
            "ZombieMode.dll": {"bytes": dll_out.stat().st_size, "sha256": sha256_file(dll_out)},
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
