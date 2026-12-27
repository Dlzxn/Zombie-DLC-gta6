"""All 9 mandatory Stage 0 acceptance tests + 2-card test-sandbox walkthrough.

Runs against real temporary bare Git remotes, real Git worktrees, real 2-process
concurrency via subprocess.Popen, and a local stateful MockTrackerBackend.
Never modifies or publishes to the real remote repository.
"""

from __future__ import annotations

import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = REPO_ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from mod_infra.checks import check_tracked_files_hygiene, run_bootstrap  # noqa: E402
from mod_infra.coordination import (  # noqa: E402
    CoordinationError,
    CoordinationStore,
    block_task,
    checkpoint_task,
    claim_task,
    handoff_task,
    reconcile_state,
    resume_task,
)
from mod_infra.git_ops import head_sha, run_git, tree_sha  # noqa: E402
from mod_infra.github_backend import MockTrackerBackend  # noqa: E402
from mod_infra.integrate_release import (  # noqa: E402
    GateError,
    integrate_pr,
    prepare_review,
    run_release,
    run_rollback,
)
from mod_infra.summary import compute_version_stats, update_summary_issue  # noqa: E402
from mod_infra.tracker_sync import sync_tracker  # noqa: E402


def _rmtree_robust(path: Path) -> None:
    def _onerror(func, p, exc_info):
        try:
            os.chmod(p, stat.S_IWRITE)
            func(p)
        except OSError:
            pass

    if path.exists():
        shutil.rmtree(path, onerror=_onerror)


def _setup_sandbox_repo(tmp: Path) -> tuple[Path, Path, Path, MockTrackerBackend]:
    """Create a bare remote + working clone with main, develop, coordination, and mock tracker."""
    bare = tmp / "remote.git"
    bare.mkdir(parents=True)
    run_git(["init", "--bare", "--initial-branch=main"], cwd=bare)

    work = tmp / "clone1"
    run_git(["clone", str(bare), str(work)], cwd=tmp)
    run_git(["config", "--local", "user.name", "Test Agent"], cwd=work)
    run_git(["config", "--local", "user.email", "test@example.local"], cwd=work)

    # Copy minimal infrastructure files so `check` passes inside sandbox too
    for rel in (
        "AGENTS.md",
        "GEMINI.md",
        "pyproject.toml",
        ".gitignore",
        ".gitattributes",
        "tools/tracker_schema.json",
        ".github/ISSUE_TEMPLATE/task.yml",
        ".github/PULL_REQUEST_TEMPLATE.md",
        ".github/workflows/ci.yml",
        "docs/QUOTA_LOG_TEMPLATE.md",
    ):
        src = REPO_ROOT / rel
        if src.is_file():
            dst = work / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)

    (work / "README.md").write_text("# Sandbox Repo\n", encoding="utf-8")
    run_git(["add", "-A"], cwd=work)
    run_git(["commit", "-m", "Initial sandbox commit"], cwd=work)
    run_git(["push", "-u", "origin", "main"], cwd=work)
    run_git(["checkout", "-b", "develop"], cwd=work)
    run_git(["push", "-u", "origin", "develop"], cwd=work)

    mock_path = tmp / "mock_tracker.json"
    backend = MockTrackerBackend(mock_path)
    sync_tracker(backend, work / "tools" / "tracker_schema.json", create_seed_issues=False)

    store = CoordinationStore(work, remote="origin")
    store.ensure_initialized()
    return bare, work, mock_path, backend


class Stage0AcceptanceTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp_obj = Path(tempfile.mkdtemp(prefix="zd_stage0_"))

    def tearDown(self) -> None:
        _rmtree_robust(self._tmp_obj)

    # ------------------------------------------------------------------
    # Scenario 1: Clean-clone bootstrap & tracker-sync twice (idempotency)
    # ------------------------------------------------------------------
    def test_01_clean_clone_bootstrap_twice_idempotent(self) -> None:
        bare, work, mock_path, backend = _setup_sandbox_repo(self._tmp_obj)
        clean = self._tmp_obj / "clean_copy"
        run_git(["clone", str(bare), str(clean)], cwd=self._tmp_obj)
        run_git(["checkout", "develop"], cwd=clean)

        before_status = run_git(["status", "--porcelain"], cwd=clean).stdout
        b1 = run_bootstrap(clean)
        b2 = run_bootstrap(clean)
        after_status = run_git(["status", "--porcelain"], cwd=clean).stdout

        self.assertEqual(b1["status"], "PASS")
        self.assertEqual(b2["status"], "PASS")
        self.assertEqual(b2["created"], [])  # second run creates nothing new
        self.assertEqual(before_status, after_status)  # no untracked/modified repo files
        self.assertFalse(b1["global_git_config_modified"])
        self.assertEqual(b1["external_dependencies_installed"], [])
        self.assertEqual(check_tracked_files_hygiene(clean)["status"], "PASS")

        # Tracker sync twice -> zero duplicate issues/milestones/labels
        s1 = sync_tracker(backend, clean / "tools" / "tracker_schema.json", create_seed_issues=True)
        count_after_first = len(backend.list_issues(state="all"))
        # Edit one existing issue to confirm preservation
        first_seed = s1["seed_created"][0]
        backend.update_issue(first_seed, body=backend.get_issue(first_seed)["body"] + "\nCustom note")
        s2 = sync_tracker(backend, clean / "tools" / "tracker_schema.json", create_seed_issues=True)
        count_after_second = len(backend.list_issues(state="all"))

        self.assertEqual(count_after_first, count_after_second)
        self.assertEqual(s2["seed_created"], [])
        self.assertIn("Custom note", backend.get_issue(first_seed)["body"])

    # ------------------------------------------------------------------
    # Scenario 2: Two real processes race to claim the same issue
    # ------------------------------------------------------------------
    def test_02_two_process_concurrent_claim_race(self) -> None:
        bare, work1, mock_path, backend = _setup_sandbox_repo(self._tmp_obj)
        work2 = self._tmp_obj / "clone2"
        run_git(["clone", str(bare), str(work2)], cwd=self._tmp_obj)
        run_git(["config", "--local", "user.name", "Agent Two"], cwd=work2)
        run_git(["config", "--local", "user.email", "agent2@example.local"], cwd=work2)
        run_git(["checkout", "develop"], cwd=work2)

        iss = backend.create_issue(
            title="Race condition task",
            body="### Зависимости\nНет",
            labels=["ready", "P1"],
            milestone="v0.0.1",
        )
        gate = self._tmp_obj / "go.gate"

        worker_code = (
            "import sys, time\n"
            "from pathlib import Path\n"
            "gate = Path(sys.argv[1])\n"
            "while not gate.exists(): time.sleep(0.005)\n"
            "sys.path.insert(0, sys.argv[2])\n"
            "from mod_infra.cli import main\n"
            "raise SystemExit(main(sys.argv[3:]))\n"
        )
        cmd1 = [
            sys.executable, "-c", worker_code, str(gate), str(TOOLS_DIR),
            "--repo", str(work1), "--mock-tracker", str(mock_path), "--json",
            "claim", "--issue", str(iss["number"]), "--scopes", "docs", "--session", "proc-A",
        ]
        cmd2 = [
            sys.executable, "-c", worker_code, str(gate), str(TOOLS_DIR),
            "--repo", str(work2), "--mock-tracker", str(mock_path), "--json",
            "claim", "--issue", str(iss["number"]), "--scopes", "docs", "--session", "proc-B",
        ]
        p1 = subprocess.Popen(cmd1, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8")
        p2 = subprocess.Popen(cmd2, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8")
        time.sleep(0.15)
        gate.write_text("GO", encoding="utf-8")
        out1, err1 = p1.communicate(timeout=30)
        out2, err2 = p2.communicate(timeout=30)

        codes = sorted([p1.returncode, p2.returncode])
        self.assertEqual(codes, [0, 1], f"Expected 1 winner & 1 loser; got {(p1.returncode, p2.returncode)}\n1:{out1}{err1}\n2:{out2}{err2}")

        store = CoordinationStore(work1, remote="origin")
        _, reg, _ = store.read_registry()
        self.assertEqual(len(reg["leases"]), 1)

        # Verify loser created NO worktree directory
        wt1 = list((work1 / ".worktrees").glob("issue-*")) if (work1 / ".worktrees").exists() else []
        wt2 = list((work2 / ".worktrees").glob("issue-*")) if (work2 / ".worktrees").exists() else []
        self.assertEqual(len(wt1) + len(wt2), 1)

    # ------------------------------------------------------------------
    # Scenario 3: Shared scope conflict blocked; independent scopes parallel
    # ------------------------------------------------------------------
    def test_03_scope_conflict_and_independent_parallel_worktrees(self) -> None:
        _, work, _, backend = _setup_sandbox_repo(self._tmp_obj)
        store = CoordinationStore(work, remote="origin")

        i1 = backend.create_issue("Shared tools task", "### Зависимости\nНет", ["ready", "P1"], "v0.0.1")
        i2 = backend.create_issue("Second task", "### Зависимости\nНет", ["ready", "P1"], "v0.0.1")

        c1 = claim_task(store, backend, issue_number=i1["number"], session_id="s-1", scopes=["tools"])
        self.assertEqual(c1["status"], "claimed")

        # Conflicting shared scope must fail BEFORE creating worktree
        with self.assertRaises(CoordinationError) as ctx:
            claim_task(store, backend, issue_number=i2["number"], session_id="s-2", scopes=["tools"])
        self.assertIn("Scope conflict", str(ctx.exception))
        self.assertEqual(len(list((work / ".worktrees").glob("issue-*"))), 1)

        # Independent scope succeeds in a separate worktree
        c2 = claim_task(store, backend, issue_number=i2["number"], session_id="s-2", scopes=["docs"])
        self.assertEqual(c2["status"], "claimed")
        self.assertNotEqual(c1["worktree"], c2["worktree"])
        self.assertNotEqual(c1["branch"], c2["branch"])
        self.assertTrue(Path(c1["worktree"]).is_dir())
        self.assertTrue(Path(c2["worktree"]).is_dir())

    # ------------------------------------------------------------------
    # Scenario 4: Interrupt after commit -> handoff -> resume; old lease blocked
    # ------------------------------------------------------------------
    def test_04_handoff_resume_and_stale_lease_rejection(self) -> None:
        _, work, _, backend = _setup_sandbox_repo(self._tmp_obj)
        store = CoordinationStore(work, remote="origin")
        iss = backend.create_issue("Handoff task", "### Зависимости\nНет", ["ready", "P1"], "v0.0.1")

        c1 = claim_task(store, backend, issue_number=iss["number"], session_id="ide-1", scopes=["docs"])
        wt1 = Path(c1["worktree"])
        (wt1 / "docs").mkdir(exist_ok=True)
        (wt1 / "docs" / "note.md").write_text("WIP progress\n", encoding="utf-8")
        run_git(["add", "docs/note.md"], cwd=wt1)
        run_git(["commit", "-m", f"WIP note (Refs #{iss['number']})"], cwd=wt1)
        wip_sha = head_sha(wt1, "HEAD")

        ho = handoff_task(
            store,
            backend,
            issue_number=iss["number"],
            session_id="ide-1",
            lease_id=c1["lease_id"],
            worktree=wt1,
            done="Добавлен черновик docs/note.md",
            remaining="Дописать финальный раздел",
            next_step="Завершить docs/note.md и открыть PR",
        )
        self.assertTrue(ho["pushed"])
        self.assertEqual(ho["head_sha"], wip_sha)

        res = resume_task(store, backend, issue_number=iss["number"], new_session_id="ide-2")
        self.assertEqual(res["confirmed_sha"], wip_sha)
        self.assertEqual(res["handoff"]["next_step"], "Завершить docs/note.md и открыть PR")
        self.assertNotEqual(res["branch"], c1["branch"])
        self.assertNotEqual(res["lease_id"], c1["lease_id"])

        # Stale lease cannot checkpoint
        with self.assertRaises(CoordinationError):
            checkpoint_task(
                store,
                issue_number=iss["number"],
                session_id="ide-1",
                lease_id=c1["lease_id"],
                worktree=wt1,
            )

        # Stale lease cannot integrate even if it points at an open PR
        pr_num = ho["pr_number"]
        backend.update_pr(pr_num, draft=False, head_sha=wip_sha)
        backend.set_pr_check(pr_num, wip_sha, "pass", "ok")
        with self.assertRaises(GateError):
            integrate_pr(store, backend, pr_number=pr_num, expected_lease_id=c1["lease_id"])

    # ------------------------------------------------------------------
    # Scenario 5: Network loss between coordination push and Issue update -> reconcile
    # ------------------------------------------------------------------
    def test_05_partial_claim_network_drop_and_reconcile(self) -> None:
        _, work, _, backend = _setup_sandbox_repo(self._tmp_obj)
        store = CoordinationStore(work, remote="origin")
        iss = backend.create_issue("Network drop task", "### Зависимости\nНет", ["ready", "P1"], "v0.0.1")

        backend.set_fault("fail_next_issue_update", True)
        partial = claim_task(store, backend, issue_number=iss["number"], session_id="sess-net", scopes=["docs"])
        self.assertEqual(partial["status"], "partial_failure")
        self.assertIsNone(partial["worktree"])
        self.assertIn("ready", backend.get_issue(iss["number"])["labels"])

        # Second session must NOT get a double claim while lease exists in coordination
        with self.assertRaises(CoordinationError):
            claim_task(store, backend, issue_number=iss["number"], session_id="sess-other", scopes=["docs"])

        # Reconcile repairs Issue status to match existing lease without duplicating
        rec = reconcile_state(store, backend)
        self.assertEqual(rec["active_leases"], 1)
        self.assertIn("in-progress", backend.get_issue(iss["number"])["labels"])
        _, reg, _ = store.read_registry()
        self.assertEqual(reg["leases"][str(iss["number"])]["lease_id"], partial["lease_id"])

    # ------------------------------------------------------------------
    # Scenario 6: Red PR rejected -> fixed -> develop advances (stale green rejected) -> rebased passes
    # ------------------------------------------------------------------
    def test_06_red_pr_stale_base_and_updated_pr_integration(self) -> None:
        _, work, _, backend = _setup_sandbox_repo(self._tmp_obj)
        store = CoordinationStore(work, remote="origin")
        iss = backend.create_issue("CI gate task", "### Зависимости\nНет", ["ready", "P0"], "v0.0.1")

        c = claim_task(store, backend, issue_number=iss["number"], session_id="s-ci", scopes=["docs"])
        wt = Path(c["worktree"])
        (wt / "docs").mkdir(exist_ok=True)
        (wt / "docs" / "ci_test.md").write_text("bad version\n", encoding="utf-8")
        run_git(["add", "docs/ci_test.md"], cwd=wt)
        run_git(["commit", "-m", f"Add ci_test (Refs #{iss['number']})"], cwd=wt)

        rev = prepare_review(
            store, backend, issue_number=iss["number"], session_id="s-ci",
            lease_id=c["lease_id"], worktree=wt, run_local_checks=False,
        )
        pr_num = rev["pr_number"]
        sha_bad = rev["head_sha"]

        # 1. Red CI blocks integration
        backend.set_pr_check(pr_num, sha_bad, "fail", "Intentional failing test")
        with self.assertRaises(GateError) as ctx1:
            integrate_pr(store, backend, pr_number=pr_num)
        self.assertIn("CI check is not passing", str(ctx1.exception))

        # 2. Fix commit passes CI
        (wt / "docs" / "ci_test.md").write_text("fixed version\n", encoding="utf-8")
        run_git(["add", "docs/ci_test.md"], cwd=wt)
        run_git(["commit", "-m", f"Fix ci_test (Refs #{iss['number']})"], cwd=wt)
        rev2 = prepare_review(
            store, backend, issue_number=iss["number"], session_id="s-ci",
            lease_id=c["lease_id"], worktree=wt, run_local_checks=False,
        )
        sha_fixed = rev2["head_sha"]
        backend.set_pr_check(pr_num, sha_fixed, "pass", "Green on old base")

        # 3. Advance develop before integration -> stale green check MUST be rejected
        run_git(["checkout", "develop"], cwd=work)
        (work / "BASE_MOVE.md").write_text("Base moved\n", encoding="utf-8")
        run_git(["add", "BASE_MOVE.md"], cwd=work)
        run_git(["commit", "-m", "Other integrated change (Refs #999)"], cwd=work)
        run_git(["push", "origin", "develop"], cwd=work)

        with self.assertRaises(GateError) as ctx2:
            integrate_pr(store, backend, pr_number=pr_num)
        self.assertIn("has advanced", str(ctx2.exception))

        # 4. Update PR branch with latest develop and re-run CI -> integration succeeds
        run_git(["fetch", "origin", "develop"], cwd=wt)
        run_git(["merge", "--no-edit", "origin/develop"], cwd=wt)
        rev3 = prepare_review(
            store, backend, issue_number=iss["number"], session_id="s-ci",
            lease_id=c["lease_id"], worktree=wt, run_local_checks=False,
        )
        backend.set_pr_check(pr_num, rev3["head_sha"], "pass", "Green on updated base")

        integ = integrate_pr(store, backend, pr_number=pr_num)
        self.assertEqual(integ["status"], "integrated")
        self.assertIn("integrated", backend.get_issue(iss["number"])["labels"])

    # ------------------------------------------------------------------
    # Scenario 7: Blocking task forbids release candidate; resolving allows exact scope
    # ------------------------------------------------------------------
    def test_07_release_blocker_then_clean_candidate(self) -> None:
        _, work, _, backend = _setup_sandbox_repo(self._tmp_obj)
        store = CoordinationStore(work, remote="origin")

        i1 = backend.create_issue("Feature A", "### Зависимости\nНет", ["ready", "P0"], "v0.0.1")
        i2 = backend.create_issue("Blocker B", "### Зависимости\nНет", ["ready", "P0"], "v0.0.1")

        # Integrate i1
        c1 = claim_task(store, backend, issue_number=i1["number"], session_id="s1", scopes=["docs"])
        wt1 = Path(c1["worktree"])
        (wt1 / "docs").mkdir(exist_ok=True)
        (wt1 / "docs" / "a.md").write_text("A\n", encoding="utf-8")
        run_git(["add", "docs/a.md"], cwd=wt1)
        run_git(["commit", "-m", f"Add A (Refs #{i1['number']})"], cwd=wt1)
        r1 = prepare_review(store, backend, issue_number=i1["number"], session_id="s1", lease_id=c1["lease_id"], worktree=wt1, run_local_checks=False)
        backend.set_pr_check(r1["pr_number"], r1["head_sha"], "pass")
        integrate_pr(store, backend, pr_number=r1["pr_number"])

        # Block i2 -> dry-run MUST forbid release
        block_task(store, backend, issue_number=i2["number"], reason="Waiting for fix", owner="owner", next_action="Provide fix")
        dry1 = run_release(store, backend, version="v0.0.1", dry_run=True)
        self.assertFalse(dry1["allowed"])
        self.assertTrue(any(f"#{i2['number']}" in b for b in dry1["blockers"]))

        # Unblock i2, claim & integrate it -> dry-run allows strictly [i1, i2]
        backend.update_issue(i2["number"], labels=["ready", "P0"])
        c2 = claim_task(store, backend, issue_number=i2["number"], session_id="s2", scopes=["docs"])
        wt2 = Path(c2["worktree"])
        (wt2 / "docs" / "b.md").write_text("B\n", encoding="utf-8")
        run_git(["add", "docs/b.md"], cwd=wt2)
        run_git(["commit", "-m", f"Add B (Refs #{i2['number']})"], cwd=wt2)
        r2 = prepare_review(store, backend, issue_number=i2["number"], session_id="s2", lease_id=c2["lease_id"], worktree=wt2, run_local_checks=False)
        backend.set_pr_check(r2["pr_number"], r2["head_sha"], "pass")
        integrate_pr(store, backend, pr_number=r2["pr_number"])

        dry2 = run_release(store, backend, version="v0.0.1", dry_run=True)
        self.assertTrue(dry2["allowed"], f"Unexpected blockers: {dry2['blockers']}")
        self.assertEqual(sorted(dry2["included_issues"]), sorted([i1["number"], i2["number"]]))

    # ------------------------------------------------------------------
    # Scenario 8: Full release rehearsal, idempotent re-run, and PR rollback on temp remote
    # ------------------------------------------------------------------
    def test_08_release_rehearsal_idempotent_and_rollback(self) -> None:
        bare, work, _, backend = _setup_sandbox_repo(self._tmp_obj)
        store = CoordinationStore(work, remote="origin")
        pre_release_main_tree = tree_sha(work, "main")

        iss = backend.create_issue("Release item", "### Зависимости\nНет", ["ready", "P0"], "v0.0.1")
        c = claim_task(store, backend, issue_number=iss["number"], session_id="s-rel", scopes=["docs"])
        wt = Path(c["worktree"])
        (wt / "docs").mkdir(exist_ok=True)
        (wt / "docs" / "rel.md").write_text("Release content\n", encoding="utf-8")
        run_git(["add", "docs/rel.md"], cwd=wt)
        run_git(["commit", "-m", f"Add release content (Refs #{iss['number']})"], cwd=wt)
        r = prepare_review(store, backend, issue_number=iss["number"], session_id="s-rel", lease_id=c["lease_id"], worktree=wt, run_local_checks=False)
        backend.set_pr_check(r["pr_number"], r["head_sha"], "pass")
        integ = integrate_pr(store, backend, pr_number=r["pr_number"])

        # Execute release on temporary bare remote
        rel1 = run_release(store, backend, version="v0.0.1", dry_run=False, owner_approved_sha=integ["merged_sha"])
        self.assertTrue(rel1["tag_created"])
        self.assertTrue(rel1["release_created"])
        self.assertEqual(backend.get_issue(iss["number"])["state"], "closed")
        self.assertIn("released", backend.get_issue(iss["number"])["labels"])

        # Idempotent re-run: still 1 tag, 1 release, tag untouched
        rel2 = run_release(store, backend, version="v0.0.1", dry_run=False, owner_approved_sha=head_sha(work, "refs/remotes/origin/develop"))
        self.assertFalse(rel2["tag_created"])
        self.assertFalse(rel2["release_created"])
        self.assertTrue(rel2.get("idempotent_rerun"))
        self.assertEqual(len(backend.list_releases()), 1)
        tags_out = run_git(["tag", "-l"], cwd=bare).stdout.splitlines()
        self.assertEqual(tags_out, ["v0.0.1"])

        # Rollback via revert PR -> restores original tree, preserves tag & history, back-merges to develop
        rb = run_rollback(store, backend, version="v0.0.1")
        self.assertEqual(rb["status"], "rolled_back")
        self.assertTrue(rb["tag_preserved"])
        self.assertEqual(tree_sha(bare, "main"), pre_release_main_tree)
        self.assertEqual(tree_sha(bare, "develop"), pre_release_main_tree)
        self.assertEqual(run_git(["tag", "-l"], cwd=bare).stdout.splitlines(), ["v0.0.1"])

    # ------------------------------------------------------------------
    # Scenario 9: Summary accuracy after close & reopen, excluding summary/test
    # ------------------------------------------------------------------
    def test_09_summary_accuracy_after_close_reopen_and_exclusions(self) -> None:
        _, work, _, backend = _setup_sandbox_repo(self._tmp_obj)
        store = CoordinationStore(work, remote="origin")

        i1 = backend.create_issue("T1", "", ["released", "P0"], "v0.0.1")
        backend.update_issue(i1["number"], state="closed")
        i2 = backend.create_issue("T2", "", ["integrated", "P1"], "v0.0.1")
        i3 = backend.create_issue("T3", "", ["review", "P1"], "v0.0.1")
        i4 = backend.create_issue("T4", "", ["blocked", "P0"], "v0.0.1")
        i5 = backend.create_issue("T5", "", ["ready", "P2"], "v0.0.1")
        # Training & summary issues must be excluded from stats
        backend.create_issue("Training test card", "", ["ready", "test"], "v0.0.1")

        # Close and reopen i2 -> must NOT double-count!
        backend.update_issue(i2["number"], state="closed")
        backend.update_issue(i2["number"], state="open")

        res = update_summary_issue(backend, store, milestone="v0.0.1")
        c = res["stats"]["counts"]
        self.assertEqual(c["total"], 5)
        self.assertEqual(c["integrated_total"], 2)  # i1 (released) + i2 (integrated)
        self.assertEqual(c["released"], 1)          # only i1
        self.assertEqual(c["integrated_unreleased"], 1)
        self.assertEqual(c["review"], 1)
        self.assertEqual(c["blocked"], 1)
        self.assertEqual(c["ready"], 1)

        # Updating summary twice edits the SAME pinned issue (never creates duplicates)
        res2 = update_summary_issue(backend, store, milestone="v0.0.1")
        self.assertEqual(res["summary_issue_number"], res2["summary_issue_number"])

    # ------------------------------------------------------------------
    # Bonus walkthrough: 2 training cards (`test` label, `test-sandbox` milestone)
    # ------------------------------------------------------------------
    def test_10_two_training_cards_sandbox_walkthrough(self) -> None:
        _, work, _, backend = _setup_sandbox_repo(self._tmp_obj)
        store = CoordinationStore(work, remote="origin")

        # Real milestone issue stays untouched
        backend.create_issue("Real v0.0.1 card", "### Зависимости\nНет", ["ready", "P0"], "v0.0.1")

        t1 = backend.create_issue("[TEST-1] Training card 1", "### Зависимости\nНет", ["ready", "test"], "test-sandbox")
        t2 = backend.create_issue("[TEST-2] Training card 2", "### Зависимости\nНет", ["ready", "test"], "test-sandbox")

        # Two parallel sessions claim independent scopes on training cards
        c1 = claim_task(store, backend, issue_number=t1["number"], session_id="train-1", scopes=["docs"])
        c2 = claim_task(store, backend, issue_number=t2["number"], session_id="train-2", scopes=["sandbox_b"])

        wt1, wt2 = Path(c1["worktree"]), Path(c2["worktree"])
        (wt1 / "docs").mkdir(exist_ok=True)
        (wt1 / "docs" / "train1.md").write_text("train 1\n", encoding="utf-8")
        run_git(["add", "docs/train1.md"], cwd=wt1)
        run_git(["commit", "-m", f"Train 1 (Refs #{t1['number']})"], cwd=wt1)
        r1 = prepare_review(store, backend, issue_number=t1["number"], session_id="train-1", lease_id=c1["lease_id"], worktree=wt1, run_local_checks=False)
        backend.set_pr_check(r1["pr_number"], r1["head_sha"], "pass")
        integrate_pr(store, backend, pr_number=r1["pr_number"], milestone="v0.0.1")

        # Second training card merges latest develop, passes CI, integrates cleanly
        (wt2 / "sandbox_b").mkdir(exist_ok=True)
        (wt2 / "sandbox_b" / "train2.md").write_text("train 2\n", encoding="utf-8")
        run_git(["add", "sandbox_b/train2.md"], cwd=wt2)
        run_git(["commit", "-m", f"Train 2 (Refs #{t2['number']})"], cwd=wt2)
        run_git(["fetch", "origin", "develop"], cwd=wt2)
        run_git(["merge", "--no-edit", "origin/develop"], cwd=wt2)
        r2 = prepare_review(store, backend, issue_number=t2["number"], session_id="train-2", lease_id=c2["lease_id"], worktree=wt2, run_local_checks=False)
        backend.set_pr_check(r2["pr_number"], r2["head_sha"], "pass")
        integrate_pr(store, backend, pr_number=r2["pr_number"], milestone="v0.0.1")

        # Confirm v0.0.1 stats are completely unaffected by `test` cards
        stats = compute_version_stats(backend.list_issues(state="all"), milestone="v0.0.1")
        self.assertEqual(stats["counts"]["total"], 1)
        self.assertEqual(stats["counts"]["ready"], 1)


if __name__ == "__main__":
    unittest.main()
