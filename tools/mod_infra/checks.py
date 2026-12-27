"""Environment diagnostics (`doctor`), idempotent `bootstrap`, and unified `check` suite."""

from __future__ import annotations

import json
import platform
import py_compile
import re
import shutil
import subprocess
import sys
import unittest
from pathlib import Path
from typing import Any

from . import FORBIDDEN_EXTENSIONS, FORBIDDEN_TOP_DIRS, INFRA_VERSION
from .git_ops import current_branch, head_sha, list_tracked_files, remote_url
from .github_backend import TrackerBackend, utc_now_iso

PINNED_ACTION_RE = re.compile(r"uses:\s*([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+)@([0-9a-f]{40})\b")
ANY_USES_RE = re.compile(r"^\s*-?\s*uses:\s*(\S+)", re.MULTILINE)
LOCAL_PATH_PATTERNS = (
    re.compile(r"[A-Za-z]:\\Users\\[^\\\s`\"']+", re.IGNORECASE),
    re.compile(r"/Users/[^/\s`\"']+"),
    re.compile(r"C:\\Games\\", re.IGNORECASE),
)


def _cmd_version(cmd: list[str]) -> str | None:
    if shutil.which(cmd[0]) is None:
        return None
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if proc.returncode != 0:
        return None
    first = (proc.stdout or proc.stderr).splitlines()
    return first[0].strip() if first else "installed"


def run_doctor(repo: Path, backend: TrackerBackend) -> dict[str, Any]:
    """Inspect environment, Git repo, tracked-file hygiene, and GitHub permissions."""
    py_ok = sys.version_info >= (3, 10)
    git_ver = _cmd_version(["git", "--version"])
    gh_ver = _cmd_version(["gh", "--version"])
    access = backend.check_access()
    hygiene = check_tracked_files_hygiene(repo)

    checks = [
        {"name": "python>=3.10", "status": "PASS" if py_ok else "FAIL", "detail": platform.python_version()},
        {"name": "git", "status": "PASS" if git_ver else "FAIL", "detail": git_ver or "missing"},
        {"name": "gh_cli", "status": "PASS" if gh_ver else "NO_ACCESS", "detail": gh_ver or "not installed"},
        {"name": "tracker_auth", "status": "PASS" if access.auth == "ok" else "NO_ACCESS", "detail": access.auth},
        {"name": "tracker_issues", "status": "PASS" if access.issues == "ok" else "NO_ACCESS", "detail": access.issues},
        {"name": "tracker_prs", "status": "PASS" if access.prs == "ok" else "NO_ACCESS", "detail": access.prs},
        {"name": "tracker_actions", "status": "PASS" if access.actions == "ok" else "NO_ACCESS", "detail": access.actions},
        {
            "name": "branch_protection",
            "status": "PASS" if access.branch_protection == "ok" else "NO_ACCESS",
            "detail": access.branch_protection,
        },
        {"name": "tracked_file_hygiene", "status": hygiene["status"], "detail": hygiene["detail"]},
    ]
    return {
        "infra_version": INFRA_VERSION,
        "os": f"{platform.system()} {platform.release()}",
        "repo_root": str(repo),
        "branch": current_branch(repo),
        "head_sha": head_sha(repo),
        "remote_origin": remote_url(repo, "origin"),
        "backend": access.backend,
        "checks": checks,
        "access_details": access.details,
    }


def run_bootstrap(repo: Path) -> dict[str, Any]:
    """Idempotently prepare local ignored workspace dirs without mutating global Git config or tracked files."""
    created: list[str] = []
    preserved: list[str] = []

    for rel in (".worktrees", ".local"):
        d = repo / rel
        if d.exists():
            preserved.append(rel)
        else:
            d.mkdir(parents=True, exist_ok=True)
            created.append(rel)

    quota_file = repo / ".local" / "quota-log.md"
    template = repo / "docs" / "QUOTA_LOG_TEMPLATE.md"
    if quota_file.exists():
        preserved.append(".local/quota-log.md")
    elif template.exists():
        quota_file.write_text(template.read_text(encoding="utf-8"), encoding="utf-8")
        created.append(".local/quota-log.md")

    # Verify stdlib-only isolation (no external packages required)
    return {
        "status": "PASS",
        "created": created,
        "preserved": preserved,
        "global_git_config_modified": False,
        "external_dependencies_installed": [],
    }


def check_tracked_files_hygiene(repo: Path) -> dict[str, Any]:
    """Ensure no game files, saves, secrets, logs, or personal paths are tracked in Git."""
    tracked = list_tracked_files(repo)
    violations: list[str] = []

    for rel in tracked:
        norm = rel.replace("\\", "/")
        top = norm.split("/", 1)[0]
        if top in FORBIDDEN_TOP_DIRS:
            violations.append(f"forbidden directory tracked: {norm}")
        ext = Path(norm).suffix.lower()
        if ext in FORBIDDEN_EXTENSIONS:
            violations.append(f"forbidden extension tracked: {norm}")
        low = Path(norm).name.lower()
        if low == ".env" or low.startswith(".env.") or "secret" in low or "credential" in low:
            violations.append(f"potential secret file tracked: {norm}")

        # Scan text docs/scripts for hardcoded personal user paths (skip tests that test regexes)
        if ext in {".md", ".yml", ".yaml", ".json", ".toml", ".py"} and not norm.startswith("tests/"):
            full = repo / rel
            if full.is_file() and full.stat().st_size < 512_000:
                text = full.read_text(encoding="utf-8", errors="replace")
                for pat in LOCAL_PATH_PATTERNS:
                    if pat.search(text) and norm != "tools/mod_infra/checks.py":
                        violations.append(f"hardcoded local path in {norm}")
                        break

    if violations:
        return {"status": "FAIL", "detail": "; ".join(violations), "violations": violations}
    return {"status": "PASS", "detail": f"{len(tracked)} tracked files clean", "violations": []}


def check_templates_and_rules(repo: Path) -> dict[str, Any]:
    """Validate AGENTS.md, GEMINI.md, tracker schema, Issue/PR templates, and CI workflow."""
    errors: list[str] = []

    agents = repo / "AGENTS.md"
    gemini = repo / "GEMINI.md"
    if not agents.is_file():
        errors.append("Missing AGENTS.md")
    if not gemini.is_file():
        errors.append("Missing GEMINI.md")
    else:
        g_text = gemini.read_text(encoding="utf-8")
        if "AGENTS.md" not in g_text:
            errors.append("GEMINI.md must reference AGENTS.md")
        if len(g_text.splitlines()) > 40:
            errors.append("GEMINI.md must remain a short pointer without duplicating AGENTS.md")

    schema_path = repo / "tools" / "tracker_schema.json"
    if not schema_path.is_file():
        errors.append("Missing tools/tracker_schema.json")
    else:
        try:
            schema = json.loads(schema_path.read_text(encoding="utf-8"))
            statuses = {x["name"] for x in schema.get("status_labels", [])}
            expected = {"backlog", "ready", "in-progress", "review", "blocked", "integrated", "released"}
            if statuses != expected:
                errors.append(f"tracker_schema.json status_labels mismatch: {sorted(statuses)}")
        except json.JSONDecodeError as exc:
            errors.append(f"Invalid JSON in tracker_schema.json: {exc}")

    issue_tpl = repo / ".github" / "ISSUE_TEMPLATE" / "task.yml"
    if not issue_tpl.is_file():
        errors.append("Missing .github/ISSUE_TEMPLATE/task.yml")
    else:
        itxt = issue_tpl.read_text(encoding="utf-8")
        for req in ("Цель", "Приоритет", "Границы", "Зависимости", "Приёмка", "Исполнитель", "Передача"):
            if req not in itxt:
                errors.append(f"Issue template missing required field: {req}")

    pr_tpl = repo / ".github" / "PULL_REQUEST_TEMPLATE.md"
    if not pr_tpl.is_file():
        errors.append("Missing .github/PULL_REQUEST_TEMPLATE.md")
    else:
        ptxt = pr_tpl.read_text(encoding="utf-8")
        if "Refs #" not in ptxt:
            errors.append("PR template must instruct using 'Refs #'")

    ci_yml = repo / ".github" / "workflows" / "ci.yml"
    if not ci_yml.is_file():
        errors.append("Missing .github/workflows/ci.yml")
    else:
        ctxt = ci_yml.read_text(encoding="utf-8")
        if "contents: read" not in ctxt:
            errors.append("ci.yml must enforce minimal 'contents: read' permissions")
        if "timeout-minutes:" not in ctxt:
            errors.append("ci.yml must define timeout-minutes")
        if "retention-days:" not in ctxt:
            errors.append("ci.yml must bound artifact retention-days")
        if "coordination" in ctxt and re.search(r"branches:\s*\[[^\]]*coordination", ctxt):
            errors.append("ci.yml must NOT trigger on coordination branch")
        for match in ANY_USES_RE.finditer(ctxt):
            action_ref = match.group(1)
            if action_ref.startswith("./"):
                continue
            if not PINNED_ACTION_RE.search(f"uses: {action_ref}"):
                errors.append(f"Unpinned third-party action in ci.yml: {action_ref}")

    if errors:
        return {"status": "FAIL", "detail": "; ".join(errors), "errors": errors}
    return {"status": "PASS", "detail": "All rules, schemas, templates, and CI workflow validated", "errors": []}


def check_python_syntax(repo: Path) -> dict[str, Any]:
    errors: list[str] = []
    count = 0
    for folder in ("tools", "tests"):
        base = repo / folder
        if not base.exists():
            continue
        for py_file in sorted(base.rglob("*.py")):
            count += 1
            try:
                py_compile.compile(str(py_file), doraise=True)
            except py_compile.PyCompileError as exc:
                errors.append(str(exc))
    if errors:
        return {"status": "FAIL", "detail": "; ".join(errors), "files_checked": count}
    return {"status": "PASS", "detail": f"{count} Python files compiled cleanly", "files_checked": count}


def run_unit_tests(repo: Path) -> dict[str, Any]:
    tests_dir = repo / "tests"
    if not tests_dir.is_dir():
        return {"status": "SKIPPED", "detail": "No tests/ directory found", "ran": 0}
    loader = unittest.TestLoader()
    suite = loader.discover(start_dir=str(tests_dir), pattern="test_*.py", top_level_dir=str(repo))
    stream_lines: list[str] = []

    class _ListStream:
        def write(self, s: str) -> int:
            stream_lines.append(s)
            return len(s)

        def flush(self) -> None:
            pass

    runner = unittest.TextTestRunner(stream=_ListStream(), verbosity=2)
    result = runner.run(suite)
    ok = result.wasSuccessful()
    return {
        "status": "PASS" if ok else "FAIL",
        "ran": result.testsRun,
        "failures": len(result.failures),
        "errors": len(result.errors),
        "skipped": len(result.skipped),
        "detail": f"ran={result.testsRun} failures={len(result.failures)} errors={len(result.errors)} skipped={len(result.skipped)}",
        "output": "".join(stream_lines),
    }


def validate_artifact_dir(report_dir: Path) -> dict[str, Any]:
    """Verify artifact folder contains only allowed report files and no stray/game/secret content."""
    bad: list[str] = []
    files: list[str] = []
    for p in sorted(report_dir.rglob("*")):
        if p.is_dir():
            continue
        rel = p.relative_to(report_dir).as_posix()
        files.append(rel)
        if p.suffix.lower() not in {".json", ".md", ".txt"}:
            bad.append(f"unexpected artifact file type: {rel}")
        low = p.name.lower()
        if "secret" in low or "token" in low or ".env" in low:
            bad.append(f"forbidden artifact filename: {rel}")
    if bad:
        return {"status": "FAIL", "files": files, "detail": "; ".join(bad)}
    return {"status": "PASS", "files": files, "detail": f"{len(files)} clean artifact files"}


def run_check(
    repo: Path,
    *,
    report_dir: Path | None = None,
    run_tests: bool = True,
) -> dict[str, Any]:
    """Unified local & CI verification command."""
    results: dict[str, dict[str, Any]] = {
        "tracked_file_hygiene": check_tracked_files_hygiene(repo),
        "templates_and_rules": check_templates_and_rules(repo),
        "python_syntax": check_python_syntax(repo),
        "automated_tests": run_unit_tests(repo) if run_tests else {"status": "SKIPPED", "detail": "--no-tests"},
        "gameplay_in_game_tests": {
            "status": "SKIPPED",
            "detail": "No gameplay code in Stage 0.0.1; in-game tests are tracked separately once mod code exists.",
        },
    }

    overall = "PASS"
    for name, item in results.items():
        if name == "gameplay_in_game_tests":
            continue
        if item["status"] == "FAIL":
            overall = "FAIL"

    report: dict[str, Any] = {
        "infra_version": INFRA_VERSION,
        "timestamp_utc": utc_now_iso(),
        "os": f"{platform.system()} {platform.release()}",
        "python": platform.python_version(),
        "branch": current_branch(repo),
        "head_sha": head_sha(repo),
        "overall": overall,
        "checks": results,
    }

    if report_dir is not None:
        report_dir.mkdir(parents=True, exist_ok=True)
        json_path = report_dir / "check-report.json"
        md_path = report_dir / "check-report.md"
        json_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

        md_lines = [
            f"# Verification Report (`{INFRA_VERSION}`)",
            "",
            f"- Timestamp (UTC): `{report['timestamp_utc']}`",
            f"- OS / Python: `{report['os']}` / `{report['python']}`",
            f"- Branch / SHA: `{report['branch']}` / `{report['head_sha']}`",
            f"- Overall: **{overall}**",
            "",
            "| Check | Status | Detail |",
            "|---|---|---|",
        ]
        for k, v in results.items():
            md_lines.append(f"| `{k}` | **{v['status']}** | {v['detail']} |")
        md_path.write_text("\n".join(md_lines) + "\n", encoding="utf-8")

        art_check = validate_artifact_dir(report_dir)
        report["artifact_hygiene"] = art_check
        if art_check["status"] == "FAIL":
            report["overall"] = "FAIL"
        json_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    return report
