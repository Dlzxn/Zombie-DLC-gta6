"""Unified cross-platform CLI for Zombie-DLC-gta6 Stage 0 infrastructure."""

from __future__ import annotations

import argparse
import json
import os
import sys
import uuid
from pathlib import Path
from typing import Any

from . import COORDINATION_BRANCH, DEFAULT_LEASE_MINUTES, DEFAULT_MAX_WIP
from .checks import run_bootstrap, run_check, run_doctor
from .coordination import (
    CoordinationError,
    CoordinationStore,
    _issue_status,
    _parse_dependencies,
    block_task,
    checkpoint_task,
    claim_task,
    handoff_task,
    reconcile_state,
    resume_task,
)
from .git_ops import GitError, find_repo_root
from .github_backend import GhCliBackend, MockTrackerBackend, TrackerBackend, TrackerError
from .integrate_release import GateError, integrate_pr, prepare_review, run_release, run_rollback
from .summary import compute_version_stats, update_summary_issue
from .tracker_sync import sync_tracker


def _make_backend(repo: Path, args: argparse.Namespace) -> TrackerBackend:
    mock_path = getattr(args, "mock_tracker", None) or os.environ.get("MOD_MOCK_TRACKER")
    if mock_path:
        return MockTrackerBackend(Path(mock_path))
    return GhCliBackend(repo)


def _make_store(repo: Path, args: argparse.Namespace) -> CoordinationStore:
    remote = getattr(args, "remote", "origin")
    max_wip = getattr(args, "max_wip", DEFAULT_MAX_WIP)
    return CoordinationStore(repo, remote=remote, branch=COORDINATION_BRANCH, max_wip=max_wip)


def _print_output(data: Any, as_json: bool) -> None:
    if as_json:
        print(json.dumps(data, indent=2, ensure_ascii=False))
        return
    print(json.dumps(data, indent=2, ensure_ascii=False))


def _cmd_status(repo: Path, backend: TrackerBackend, store: CoordinationStore, args: argparse.Namespace) -> dict[str, Any]:
    issues = backend.list_issues(state="all")
    leases: dict[str, Any] = {}
    try:
        _, reg, _ = store.read_registry()
        leases = reg.get("leases", {})
    except Exception as exc:
        leases = {"_warning": str(exc)}
    stats = compute_version_stats(
        issues,
        milestone=args.milestone,
        leases=leases if "_warning" not in leases else {},
    )
    return {"milestone": args.milestone, "stats": stats, "active_leases": leases}


def _cmd_next(repo: Path, backend: TrackerBackend, store: CoordinationStore, args: argparse.Namespace) -> dict[str, Any]:
    issues = backend.list_issues(state="all")
    by_num = {i["number"]: i for i in issues}
    leases: dict[str, Any] = {}
    try:
        _, reg, _ = store.read_registry()
        leases = reg.get("leases", {})
    except Exception:
        leases = {}

    prio_rank = {"P0": 0, "P1": 1, "P2": 2}
    candidates: list[tuple[int, int, dict[str, Any]]] = []
    for iss in issues:
        if args.milestone and iss.get("milestone") != args.milestone:
            continue
        if _issue_status(iss) != "ready":
            continue
        if str(iss["number"]) in leases:
            continue
        deps = _parse_dependencies(iss)
        if any(
            d in by_num and _issue_status(by_num[d]) not in ("integrated", "released")
            for d in deps
        ):
            continue
        rank = min((prio_rank[p] for p in prio_rank if p in iss.get("labels", [])), default=3)
        candidates.append((rank, iss["number"], iss))

    candidates.sort(key=lambda x: (x[0], x[1]))
    if not candidates:
        return {"next": None, "message": "No claimable ready tasks with satisfied dependencies."}
    _, _, best = candidates[0]
    return {"next": {"number": best["number"], "title": best["title"], "labels": best["labels"], "milestone": best["milestone"]}}


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="python tools/project.py",
        description="Zombie-DLC-gta6 Stage 0 multi-agent infrastructure CLI",
    )
    p.add_argument("--repo", default=None, help="Path to git repository (defaults to current repo)")
    p.add_argument("--remote", default="origin", help="Git remote name (default: origin)")
    p.add_argument("--mock-tracker", default=None, help="Path to JSON mock tracker file (offline/CI testing)")
    p.add_argument("--json", action="store_true", help="Output structured JSON")

    sub = p.add_subparsers(dest="command", required=True)

    sub.add_parser("doctor", help="Check tools, Git state, tracked-file hygiene, and GitHub permissions")
    sub.add_parser("bootstrap", help="Idempotently initialize local ignored folders and quota template")

    sp_ts = sub.add_parser("tracker-sync", help="Idempotently sync labels, milestones, seed issues, and summary")
    sp_ts.add_argument("--no-seed", action="store_true", help="Do not create INF-01..INF-06 seed issues")

    sp_st = sub.add_parser("status", help="Show version status, active leases, and blockers")
    sp_st.add_argument("--milestone", default="v0.0.1")

    sp_nx = sub.add_parser("next", help="Recommend the highest-priority claimable ready task")
    sp_nx.add_argument("--milestone", default="v0.0.1")

    sp_cl = sub.add_parser("claim", help="Atomically claim a ready issue and create isolated branch + worktree")
    sp_cl.add_argument("--issue", type=int, required=True)
    sp_cl.add_argument("--scopes", required=True, help="Comma-separated scopes (e.g. tools,contracts)")
    sp_cl.add_argument("--session", default=None, help="Unique session ID (auto-generated if omitted)")
    sp_cl.add_argument("--base", default="develop")
    sp_cl.add_argument("--lease-minutes", type=int, default=DEFAULT_LEASE_MINUTES)
    sp_cl.add_argument("--max-wip", type=int, default=DEFAULT_MAX_WIP)
    sp_cl.add_argument("--worktrees-dir", default=None)

    sp_cp = sub.add_parser("checkpoint", help="Verify lease/scopes, push commits, and renew lease")
    sp_cp.add_argument("--issue", type=int, required=True)
    sp_cp.add_argument("--session", required=True)
    sp_cp.add_argument("--lease", required=True)
    sp_cp.add_argument("--worktree", required=True)
    sp_cp.add_argument("--no-push", action="store_true")

    sp_ho = sub.add_parser("handoff", help="Push working commits, update draft PR, and post concise handoff")
    sp_ho.add_argument("--issue", type=int, required=True)
    sp_ho.add_argument("--session", required=True)
    sp_ho.add_argument("--lease", required=True)
    sp_ho.add_argument("--worktree", required=True)
    sp_ho.add_argument("--done", required=True)
    sp_ho.add_argument("--remaining", required=True)
    sp_ho.add_argument("--next-step", required=True)
    sp_ho.add_argument("--blockers", default="Блокировок нет")
    sp_ho.add_argument("--no-push", action="store_true")

    sp_rs = sub.add_parser("resume", help="Take over handed-off or expired task on a new branch from confirmed SHA")
    sp_rs.add_argument("--issue", type=int, required=True)
    sp_rs.add_argument("--session", default=None)
    sp_rs.add_argument("--worktrees-dir", default=None)

    sp_bl = sub.add_parser("block", help="Mark task blocked with owner, next action, and optional released scopes")
    sp_bl.add_argument("--issue", type=int, required=True)
    sp_bl.add_argument("--reason", required=True)
    sp_bl.add_argument("--owner", required=True)
    sp_bl.add_argument("--next-action", required=True)
    sp_bl.add_argument("--release-scopes", default="")

    sub.add_parser("reconcile", help="Detect and repair coordination/tracker drift without deleting branches or files")

    sp_chk = sub.add_parser("check", help="Run unified local/CI verification checks")
    sp_chk.add_argument("--report-dir", default=None)
    sp_chk.add_argument("--no-tests", action="store_true")

    sp_rev = sub.add_parser("review", help="Run checks, push branch, open/update PR with Refs #N")
    sp_rev.add_argument("--issue", type=int, required=True)
    sp_rev.add_argument("--session", required=True)
    sp_rev.add_argument("--lease", required=True)
    sp_rev.add_argument("--worktree", required=True)
    sp_rev.add_argument("--risks", default="Минимальные; откат через revert PR.")
    sp_rev.add_argument("--needs-playtest", action="store_true")
    sp_rev.add_argument("--skip-local-checks", action="store_true")

    sp_int = sub.add_parser("integrate", help="Verify lease, SHA, base freshness, conflicts, CI, then squash-merge")
    sp_int.add_argument("--pr", type=int, required=True)
    sp_int.add_argument("--base", default="develop")
    sp_int.add_argument("--lease", default=None)
    sp_int.add_argument("--milestone", default="v0.0.1")

    sp_rel = sub.add_parser("release", help="Assemble release candidate and check blockers (dry-run by default)")
    sp_rel.add_argument("--version", required=True)
    sp_rel.add_argument("--dry-run", action="store_true", default=False)
    sp_rel.add_argument("--execute", action="store_true", default=False)
    sp_rel.add_argument("--approved-sha", default=None)
    sp_rel.add_argument("--report-dir", default=None)

    sp_rb = sub.add_parser("rollback", help="Revert a release via PR without deleting history or tags")
    sp_rb.add_argument("--version", required=True)

    sp_sum = sub.add_parser("summary", help="Recompute and update the single pinned summary Issue")
    sp_sum.add_argument("--milestone", default="v0.0.1")

    return p


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        repo = Path(args.repo).resolve() if args.repo else find_repo_root()
        backend = _make_backend(repo, args)
        store = _make_store(repo, args)

        cmd = args.command
        if cmd == "doctor":
            out = run_doctor(repo, backend)
        elif cmd == "bootstrap":
            out = run_bootstrap(repo)
        elif cmd == "tracker-sync":
            store.ensure_initialized()
            out = sync_tracker(
                backend,
                repo / "tools" / "tracker_schema.json",
                create_seed_issues=not args.no_seed,
            )
            update_summary_issue(backend, store, milestone="v0.0.1")
        elif cmd == "status":
            out = _cmd_status(repo, backend, store, args)
        elif cmd == "next":
            out = _cmd_next(repo, backend, store, args)
        elif cmd == "claim":
            session = args.session or os.environ.get("MOD_SESSION_ID") or f"sess-{uuid.uuid4().hex[:8]}"
            scopes = [s.strip() for s in args.scopes.split(",") if s.strip()]
            wt_dir = Path(args.worktrees_dir) if args.worktrees_dir else None
            out = claim_task(
                store,
                backend,
                issue_number=args.issue,
                session_id=session,
                scopes=scopes,
                base_branch=args.base,
                lease_minutes=args.lease_minutes,
                worktrees_dir=wt_dir,
            )
        elif cmd == "checkpoint":
            out = checkpoint_task(
                store,
                issue_number=args.issue,
                session_id=args.session,
                lease_id=args.lease,
                worktree=Path(args.worktree),
                push=not args.no_push,
            )
        elif cmd == "handoff":
            out = handoff_task(
                store,
                backend,
                issue_number=args.issue,
                session_id=args.session,
                lease_id=args.lease,
                worktree=Path(args.worktree),
                done=args.done,
                remaining=args.remaining,
                next_step=args.next_step,
                blockers=args.blockers,
                push=not args.no_push,
            )
        elif cmd == "resume":
            session = args.session or os.environ.get("MOD_SESSION_ID") or f"sess-{uuid.uuid4().hex[:8]}"
            wt_dir = Path(args.worktrees_dir) if args.worktrees_dir else None
            out = resume_task(
                store,
                backend,
                issue_number=args.issue,
                new_session_id=session,
                worktrees_dir=wt_dir,
            )
        elif cmd == "block":
            rel = [s.strip() for s in args.release_scopes.split(",") if s.strip()]
            out = block_task(
                store,
                backend,
                issue_number=args.issue,
                reason=args.reason,
                owner=args.owner,
                next_action=args.next_action,
                release_scopes=rel,
            )
        elif cmd == "reconcile":
            out = reconcile_state(store, backend)
        elif cmd == "check":
            rdir = Path(args.report_dir) if args.report_dir else None
            out = run_check(repo, report_dir=rdir, run_tests=not args.no_tests)
            _print_output(out, args.json)
            return 0 if out["overall"] == "PASS" else 1
        elif cmd == "review":
            out = prepare_review(
                store,
                backend,
                issue_number=args.issue,
                session_id=args.session,
                lease_id=args.lease,
                worktree=Path(args.worktree),
                risks=args.risks,
                needs_playtest=args.needs_playtest,
                run_local_checks=not args.skip_local_checks,
            )
        elif cmd == "integrate":
            out = integrate_pr(
                store,
                backend,
                pr_number=args.pr,
                base_branch=args.base,
                expected_lease_id=args.lease,
                milestone=args.milestone,
            )
        elif cmd == "release":
            # Safe by default: dry_run unless --execute explicitly passed without --dry-run
            is_dry = True if (args.dry_run or not args.execute) else False
            rdir = Path(args.report_dir) if args.report_dir else None
            out = run_release(
                store,
                backend,
                version=args.version,
                dry_run=is_dry,
                owner_approved_sha=args.approved_sha,
                report_dir=rdir,
            )
        elif cmd == "rollback":
            out = run_rollback(store, backend, version=args.version)
        elif cmd == "summary":
            out = update_summary_issue(backend, store, milestone=args.milestone)
        else:
            parser.error(f"Unknown command: {cmd}")
            return 2

        _print_output(out, args.json)
        return 0
    except (CoordinationError, GateError, TrackerError, GitError) as exc:
        err_payload = {"status": "error", "error_type": type(exc).__name__, "message": str(exc)}
        print(json.dumps(err_payload, indent=2, ensure_ascii=False), file=sys.stderr)
        return 1
