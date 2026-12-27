#!/usr/bin/env python3
"""Unified entry point for Zombie-DLC-gta6 infrastructure commands.

Works identically on Windows, macOS, and Linux with Python 3.10+ stdlib only.
Example:
    python tools/project.py doctor
"""

from __future__ import annotations

import sys
from pathlib import Path

# Ensure `tools/` is importable regardless of current working directory
_TOOLS_DIR = Path(__file__).resolve().parent
if str(_TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(_TOOLS_DIR))

from mod_infra.cli import main  # noqa: E402

if __name__ == "__main__":
    raise SystemExit(main())
