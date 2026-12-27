"""Stage 0 development infrastructure & multi-agent coordination toolkit.

Uses only the Python 3.10+ standard library, Git, and GitHub CLI (`gh`).
"""

from __future__ import annotations

INFRA_VERSION = "0.0.1"
COORDINATION_BRANCH = "coordination"
DEFAULT_LEASE_MINUTES = 90
DEFAULT_MAX_WIP = 2

STATUS_LABELS = (
    "backlog",
    "ready",
    "in-progress",
    "review",
    "blocked",
    "integrated",
    "released",
)

PRIORITY_LABELS = ("P0", "P1", "P2")

SHARED_SCOPES = frozenset({"ci", "tools", "contracts", "build", "deps"})

EXCLUDED_FROM_STATS_LABELS = frozenset({"summary", "test"})

FORBIDDEN_EXTENSIONS = frozenset(
    {
        ".rpf",
        ".ttpf",
        ".xvd",
        ".exe",
        ".dll",
        ".asi",
        ".dxil",
        ".sav",
        ".pem",
        ".key",
        ".p12",
        ".log",
        ".dmp",
    }
)

FORBIDDEN_TOP_DIRS = frozenset(
    {
        "Game",
        "Larp",
        "VODKA",
        "saves",
        "cache",
        ".local",
        ".worktrees",
        "local_quota",
    }
)
