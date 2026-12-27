"""Review preparation, gated PR integration, release dry-run/rehearsal, and PR-based rollback."""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

from . import EXCLUDED_FROM_STATS_LABELS, STATUS_LABELS
from .checks import run_check
from .coordination import CoordinationError, CoordinationStore, _issue_status, _set_status_label
from .git_ops import (
    check_merge_conflicts,
    fetch_ref,
    head_sha,
    is_ancestor,
    ref_exists,
    run_git,
    tree_sha,
)
from .github_backend import TrackerBackend, utc_now_iso
from .summary import update_summary_issue


class GateError(RuntimeError):
    """Raised when an integration or release gate rejects an operation."""


def prepare_review(
    store: CoordinationStore,
    backend: TrackerBackend,
    *,
    issue_number: int,
    session_id: str,
    lease_id: str,
    worktree: Path,
    risks: str = "Минимальные; стандартный revert PR.",
    needs_playtest: bool = False,
    run_local_checks: bool = True,
) -> dict[str, Any]:
    """Run local checks, push branch, open/update PR with `Refs #<N>`, and move Issue to `review`."""
    tip, reg, hist = store.read_registry()
    lease = reg.get("leases", {}).get(str(issue_number))
    if not lease or lease["lease_id"] != lease_id or lease["session_id"] != session_id:
        raise GateError(f"Invalid or stale lease ({session_id}, {lease_id}) for issue #{issue_number}.")
    if lease_id in reg.get("revoked_leases", []):
        raise GateError(f"Lease {lease_id} was revoked and cannot open/update PR.")

    wt = worktree.resolve()
    check_summary = "SKIPPED"
    if run_local_checks:
        chk = run_check(wt, run_tests=False)
        check_summary = chk["overall"]
        if chk["overall"] != "PASS":
            raise GateError(f"Local check failed: {chk['checks']}")

    branch = lease["branch"]
    run_git(["push", "-u", store.remote, branch], cwd=wt)
    cur_sha = head_sha(wt, "HEAD")

    issue = backend.get_issue(issue_number)
    pr_body = (
        f"## Цель и связь с задачей\n\n"
        f"Refs #{issue_number}\n\n"
        f"- Lease ID: `{lease_id}`\n"
        f"- Session ID: `{session_id}`\n"
        f"- Scopes: `{', '.join(lease['scopes'])}`\n"
        f"- Head SHA: `{cur_sha}`\n"
        f"- Local check: `{check_summary}`\n"
        f"- Needs playtest: `{'yes' if needs_playtest else 'no'}`\n\n"
        f"## Риски и откат\n{risks}\n\n"
        f"> При работе под одним GitHub-аккаунтом рецензия агента не является независимым одобрением GitHub.\n"
    )
    if re.search(r"\b(closes|fixes|resolves)\s+#\d+", pr_body, re.IGNORECASE):
        raise GateError("PR body must use 'Refs #N', never Closes/Fixes before release.")

    pr_num = lease.get("pr_number")
    if pr_num:
        pr = backend.update_pr(int(pr_num), body=pr_body, draft=False, head_sha=cur_sha)
    else:
        pr = backend.create_pr(
            title=issue["title"],
            body=pr_body,
            head=branch,
            base=lease["base_branch"],
            draft=False,
            head_sha=cur_sha,
        )

    lease["pr_number"] = pr["number"]
    lease["head_sha"] = cur_sha
    lease["status"] = "review"
    lease["updated_at"] = utc_now_iso()
    ok, err = store.try_push_registry(
        tip,
        reg,
        hist,
        event={"event": "review", "issue": issue_number, "pr": pr["number"], "head_sha": cur_sha},
        message=f"coord: mark #{issue_number} in review (PR #{pr['number']})",
    )
    if not ok:
        raise CoordinationError(f"Failed to update coordination for review: {err}")

    labels = _set_status_label(issue["labels"], "review")
    if needs_playtest and "needs-playtest" not in labels:
        labels.append("needs-playtest")
    backend.update_issue(issue_number, labels=labels)
    backend.add_comment(
        issue_number,
        f"PR #{pr['number']} ready for review (`{branch}` @ `{cur_sha[:12]}`). Local checks: `{check_summary}`.",
    )
    return {"status": "review", "issue": issue_number, "pr_number": pr["number"], "head_sha": cur_sha}


def _extract_issue_ref(pr_body: str) -> int | None:
    m = re.search(r"Refs\s+#(\d+)", pr_body or "", re.IGNORECASE)
    return int(m.group(1)) if m else None


def _extract_lease_id(pr_body: str) -> str | None:
    m = re.search(r"Lease ID:\s*`?([A-Za-z0-9_-]+)`?", pr_body or "")
    return m.group(1) if m else None


def integrate_pr(
    store: CoordinationStore,
    backend: TrackerBackend,
    *,
    pr_number: int,
    base_branch: str = "develop",
    expected_lease_id: str | None = None,
    milestone: str = "v0.0.1",
) -> dict[str, Any]:
    """Validate lease, exact SHA, base freshness, conflicts, and CI before squash-merging into develop."""
    pr = backend.get_pr(pr_number)
    if pr.get("state") != "open":
        raise GateError(f"PR #{pr_number} is not open (state={pr.get('state')}).")
    if pr.get("draft"):
        raise GateError(f"PR #{pr_number} is still a draft.")

    issue_num = _extract_issue_ref(pr.get("body", ""))
    if issue_num is None:
        raise GateError(f"PR #{pr_number} must link an Issue via 'Refs #<N>'.")

    tip, reg, hist = store.read_registry()
    lease = reg.get("leases", {}).get(str(issue_num))
    pr_lease = expected_lease_id or _extract_lease_id(pr.get("body", ""))
    if not lease:
        raise GateError(f"No active lease in coordination for issue #{issue_num}.")
    if pr_lease and lease["lease_id"] != pr_lease:
        raise GateError(
            f"Stale lease rejected: PR references '{pr_lease}', but active lease is '{lease['lease_id']}'."
        )
    if lease["lease_id"] in reg.get("revoked_leases", []):
        raise GateError(f"Lease '{lease['lease_id']}' is revoked.")

    # Fetch remote base & PR head branches
    head_branch = pr["head"]
    fetch_ref(store.repo, store.remote, f"refs/heads/{base_branch}:refs/remotes/{store.remote}/{base_branch}")
    fetch_ref(store.repo, store.remote, f"refs/heads/{head_branch}:refs/remotes/{store.remote}/{head_branch}")
    base_ref = f"refs/remotes/{store.remote}/{base_branch}"
    head_ref = f"refs/remotes/{store.remote}/{head_branch}"
    if not ref_exists(store.repo, base_ref) or not ref_exists(store.repo, head_ref):
        raise GateError(f"Remote branches missing: {base_branch} or {head_branch}.")

    actual_head_sha = head_sha(store.repo, head_ref)
    if pr.get("head_sha") and pr["head_sha"] != actual_head_sha:
        raise GateError(
            f"PR head SHA mismatch: PR tracks {pr['head_sha']}, remote branch has {actual_head_sha}."
        )

    # Reject stale green check if base branch advanced!
    if not is_ancestor(store.repo, base_ref, head_ref):
        raise GateError(
            f"Base branch '{base_branch}' has advanced since '{head_branch}' was branched/updated. "
            "Rebase or merge latest develop and re-run CI before integrating."
        )

    # Conflict check
    has_conflicts, conf_detail = check_merge_conflicts(store.repo, base_ref, head_ref)
    if has_conflicts:
        raise GateError(f"Merge conflicts detected against '{base_branch}': {conf_detail}")

    # CI check for exact HEAD SHA
    ci = backend.get_pr_check(pr_number, actual_head_sha)
    if ci["status"] != "pass":
        raise GateError(
            f"CI check is not passing for exact SHA {actual_head_sha[:12]}: status={ci['status']} ({ci.get('summary')})."
        )

    # Check server branch protection & warn if local gate can be bypassed
    bp = backend.get_branch_protection(base_branch)
    bp_warning = None
    if not bp.get("protected"):
        bp_warning = (
            f"Server branch protection on '{base_branch}' is not active ({bp.get('status')}); "
            "this check is enforced locally by `integrate` and can be bypassed by direct git push."
        )

    # Perform deterministic squash merge into base_branch via temporary worktree
    squash_wt = store.repo / ".worktrees" / f"_integrate_pr_{pr_number}"
    if squash_wt.exists():
        run_git(["worktree", "remove", "--force", str(squash_wt)], cwd=store.repo, check=False)
    run_git(["worktree", "add", "--detach", str(squash_wt), base_ref], cwd=store.repo)
    try:
        run_git(["merge", "--squash", head_ref], cwd=squash_wt)
        commit_msg = f"{pr['title']} (PR #{pr_number}, Refs #{issue_num})"
        run_git(["commit", "-m", commit_msg], cwd=squash_wt)
        merged_sha = head_sha(squash_wt, "HEAD")
        push_res = run_git(["push", store.remote, f"{merged_sha}:refs/heads/{base_branch}"], cwd=squash_wt, check=False)
        if push_res.code != 0:
            raise GateError(f"Failed to push squash merge to '{base_branch}': {push_res.stderr}")
    finally:
        run_git(["worktree", "remove", "--force", str(squash_wt)], cwd=store.repo, check=False)

    # Update tracker & release coordination lease
    backend.update_pr(pr_number, state="merged", head_sha=actual_head_sha)
    issue = backend.get_issue(issue_num)
    new_labels = _set_status_label(issue["labels"], "integrated")
    backend.update_issue(issue_num, labels=new_labels)
    backend.add_comment(
        issue_num,
        f"Integrated PR #{pr_number} into `{base_branch}` via squash commit `{merged_sha[:12]}` (Refs #{issue_num}).",
    )

    del reg["leases"][str(issue_num)]
    store.try_push_registry(
        tip,
        reg,
        hist,
        event={"event": "integrate", "issue": issue_num, "pr": pr_number, "merged_sha": merged_sha},
        message=f"coord: release lease for integrated #{issue_num}",
    )

    update_summary_issue(backend, store, milestone=milestone)
    return {
        "status": "integrated",
        "pr_number": pr_number,
        "issue": issue_num,
        "merged_sha": merged_sha,
        "branch_protection_warning": bp_warning,
    }


def _collect_develop_issue_refs(repo: Path, main_ref: str, develop_ref: str) -> tuple[list[dict[str, str]], set[int], list[str]]:
    res = run_git(["log", "--no-merges", "--format=%H|%s", f"{main_ref}..{develop_ref}"], cwd=repo, check=False)
    commits: list[dict[str, str]] = []
    refs: set[int] = set()
    undeclared: list[str] = []
    for line in res.stdout.splitlines():
        if "|" not in line:
            continue
        sha, subj = line.split("|", 1)
        commits.append({"sha": sha, "subject": subj})
        found = [int(x) for x in re.findall(r"Refs\s+#(\d+)", subj, re.IGNORECASE)]
        if found:
            refs.update(found)
        else:
            undeclared.append(f"{sha[:8]}: {subj}")
    return commits, refs, undeclared


def run_release(
    store: CoordinationStore,
    backend: TrackerBackend,
    *,
    version: str,
    dry_run: bool = True,
    source_branch: str = "develop",
    main_branch: str = "main",
    owner_approved_sha: str | None = None,
    report_dir: Path | None = None,
) -> dict[str, Any]:
    """Assemble release candidate, check blockers, and (only when dry_run=False) execute full release flow."""
    tag_name = version if version.startswith("v") else f"v{version}"
    ver_num = tag_name.lstrip("v")

    fetch_ref(store.repo, store.remote, f"refs/heads/{main_branch}:refs/remotes/{store.remote}/{main_branch}")
    fetch_ref(store.repo, store.remote, f"refs/heads/{source_branch}:refs/remotes/{store.remote}/{source_branch}")
    main_ref = (
        f"refs/remotes/{store.remote}/{main_branch}"
        if ref_exists(store.repo, f"refs/remotes/{store.remote}/{main_branch}")
        else main_branch
    )
    dev_ref = (
        f"refs/remotes/{store.remote}/{source_branch}"
        if ref_exists(store.repo, f"refs/remotes/{store.remote}/{source_branch}")
        else source_branch
    )

    source_sha = head_sha(store.repo, dev_ref)
    issues = backend.list_issues(state="all")
    ms_issues = [
        i
        for i in issues
        if i.get("milestone") == tag_name and not set(i.get("labels", [])).intersection(EXCLUDED_FROM_STATS_LABELS)
    ]

    blockers: list[str] = []
    ready_for_release: list[int] = []
    for i in ms_issues:
        st = _issue_status(i)
        labels = set(i.get("labels", []))
        if "P0" in labels and st not in ("integrated", "released"):
            blockers.append(f"Open P0 blocker #{i['number']} ({i['title']}): status={st}")
        elif st not in ("integrated", "released") and "P2" not in labels:
            blockers.append(f"Unfinished required task #{i['number']} ({i['title']}): status={st}")
        elif "needs-playtest" in labels and st != "released":
            blockers.append(f"Missing owner playtest signoff for #{i['number']} ({i['title']})")
        else:
            ready_for_release.append(i["number"])

    commits, commit_refs, undeclared = _collect_develop_issue_refs(store.repo, main_ref, dev_ref)
    ms_nums = {i["number"] for i in ms_issues}
    unexpected_refs = sorted(commit_refs - ms_nums)
    if unexpected_refs:
        blockers.append(f"Commits on {source_branch} reference issues outside milestone {tag_name}: {unexpected_refs}")
    if undeclared:
        blockers.append(f"Undeclared commits without 'Refs #N' on {source_branch}: {undeclared[:5]}")

    changelog_lines = [f"# Changelog {tag_name}", f"- Source SHA: `{source_sha}`", ""]
    for i in ms_issues:
        if i["number"] in ready_for_release:
            changelog_lines.append(f"- #{i['number']}: {i['title']}")
    changelog = "\n".join(changelog_lines) + "\n"

    rollback_plan = (
        f"# Rollback Plan for {tag_name}\n"
        f"1. Re-publish previous known-good build artifact.\n"
        f"2. Run `python tools/project.py rollback --version {tag_name}` to open a revert PR against `{main_branch}`.\n"
        f"3. Back-merge revert commit into `{source_branch}`.\n"
        f"4. Never rewrite history, delete published tags, or touch player save data.\n"
    )

    result: dict[str, Any] = {
        "version": tag_name,
        "dry_run": dry_run,
        "source_sha": source_sha,
        "milestone_issues": [i["number"] for i in ms_issues],
        "included_issues": ready_for_release,
        "commits_count": len(commits),
        "blockers": blockers,
        "allowed": len(blockers) == 0,
        "changelog": changelog,
        "rollback_plan": rollback_plan,
        "tag_created": False,
        "release_created": False,
    }

    if report_dir is not None:
        report_dir.mkdir(parents=True, exist_ok=True)
        (report_dir / f"release-{tag_name}-dryrun.json").write_text(
            json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
        (report_dir / f"release-{tag_name}-notes.md").write_text(
            changelog + "\n" + rollback_plan, encoding="utf-8"
        )

    if dry_run:
        return result

    if blockers:
        raise GateError("Release blocked:\n- " + "\n- ".join(blockers))

    # Idempotency check: never move an already published tag or duplicate a release!
    remote_tag = run_git(["ls-remote", "--tags", store.remote, f"refs/tags/{tag_name}"], cwd=store.repo, check=False)
    tag_already_exists = bool(remote_tag.stdout.strip())

    # Require explicit owner approval matching the exact candidate SHA
    if owner_approved_sha != source_sha:
        raise GateError(
            f"Owner approval required for exact source SHA {source_sha}; got {owner_approved_sha!r}. "
            "New commits invalidate prior approvals."
        )

    rel_branch = f"release/{ver_num}"
    rel_wt = store.repo / ".worktrees" / f"_release_{ver_num}"
    if rel_wt.exists():
        run_git(["worktree", "remove", "--force", str(rel_wt)], cwd=store.repo, check=False)

    try:
        # Step 1: Create candidate branch at source_sha
        run_git(["push", store.remote, f"{source_sha}:refs/heads/{rel_branch}"], cwd=store.repo, check=False)
        cand_tree = tree_sha(store.repo, source_sha)

        if not tag_already_exists:
            # Step 2: Merge candidate into main preserving history (--no-ff)
            run_git(["worktree", "add", "--detach", str(rel_wt), main_ref], cwd=store.repo)
            run_git(["merge", "--no-ff", "-m", f"Release {tag_name}", source_sha], cwd=rel_wt)
            final_main_sha = head_sha(rel_wt, "HEAD")
            final_tree = tree_sha(rel_wt, "HEAD")
            if final_tree != cand_tree:
                raise GateError("Final main tree does not match approved candidate tree!")

            # Re-run checks on final main commit before tagging
            chk = run_check(rel_wt, run_tests=False)
            if chk["overall"] != "PASS":
                raise GateError(f"Post-merge checks on main failed: {chk['checks']}")

            run_git(["push", store.remote, f"{final_main_sha}:refs/heads/{main_branch}"], cwd=rel_wt)
            run_git(["tag", "-a", tag_name, final_main_sha, "-m", f"Release {tag_name}"], cwd=rel_wt)
            run_git(["push", store.remote, f"refs/tags/{tag_name}"], cwd=rel_wt)
            result["tag_created"] = True
            result["main_sha"] = final_main_sha
        else:
            existing_tag_sha = remote_tag.stdout.strip().split()[0]
            result["main_sha"] = existing_tag_sha
            result["idempotent_rerun"] = True

        # Step 3: Ensure release record exists (idempotent)
        existing_rels = {r.get("tag") or r.get("tag_name") for r in backend.list_releases()}
        if tag_name not in existing_rels:
            backend.create_release(tag_name, f"Release {tag_name}", changelog, result["main_sha"])
            result["release_created"] = True

        # Step 4: Back-merge main -> develop preserving history
        run_git(["worktree", "remove", "--force", str(rel_wt)], cwd=store.repo, check=False)
        fetch_ref(store.repo, store.remote, f"refs/heads/{main_branch}:refs/remotes/{store.remote}/{main_branch}")
        fetch_ref(store.repo, store.remote, f"refs/heads/{source_branch}:refs/remotes/{store.remote}/{source_branch}")
        run_git(["worktree", "add", "--detach", str(rel_wt), f"refs/remotes/{store.remote}/{source_branch}"], cwd=store.repo)
        if not is_ancestor(rel_wt, f"refs/remotes/{store.remote}/{main_branch}", "HEAD"):
            run_git(
                ["merge", "--no-ff", "-m", f"Back-merge {tag_name} from {main_branch}", f"refs/remotes/{store.remote}/{main_branch}"],
                cwd=rel_wt,
            )
            back_sha = head_sha(rel_wt, "HEAD")
            run_git(["push", store.remote, f"{back_sha}:refs/heads/{source_branch}"], cwd=rel_wt)
            result["backmerge_sha"] = back_sha

        # Step 5: Mark released issues & close milestone (idempotent)
        for num in ready_for_release:
            iss = backend.get_issue(num)
            if _issue_status(iss) != "released" or iss.get("state") != "closed":
                labels = _set_status_label(iss["labels"], "released")
                backend.update_issue(num, labels=labels, state="closed")
                backend.add_comment(num, f"Released in `{tag_name}` (`{result['main_sha'][:12]}`).")
        backend.close_milestone(tag_name)
        update_summary_issue(backend, store, milestone=tag_name)
    finally:
        if rel_wt.exists():
            run_git(["worktree", "remove", "--force", str(rel_wt)], cwd=store.repo, check=False)

    return result


def run_rollback(
    store: CoordinationStore,
    backend: TrackerBackend,
    *,
    version: str,
    main_branch: str = "main",
    develop_branch: str = "develop",
) -> dict[str, Any]:
    """Revert a released merge commit on main via a new revert commit/PR without deleting history or tags."""
    tag_name = version if version.startswith("v") else f"v{version}"
    fetch_ref(store.repo, store.remote, f"refs/heads/{main_branch}:refs/remotes/{store.remote}/{main_branch}")
    fetch_ref(store.repo, store.remote, f"refs/heads/{develop_branch}:refs/remotes/{store.remote}/{develop_branch}")
    fetch_ref(store.repo, store.remote, f"refs/tags/{tag_name}:refs/tags/{tag_name}")

    tag_commit = head_sha(store.repo, f"{tag_name}^{{commit}}")
    rb_wt = store.repo / ".worktrees" / f"_rollback_{tag_name.lstrip('v')}"
    if rb_wt.exists():
        run_git(["worktree", "remove", "--force", str(rb_wt)], cwd=store.repo, check=False)

    try:
        run_git(["worktree", "add", "--detach", str(rb_wt), f"refs/remotes/{store.remote}/{main_branch}"], cwd=store.repo)
        # Check if tag_commit is a merge commit
        parents = run_git(["rev-list", "--parents", "-n", "1", tag_commit], cwd=rb_wt).stdout.strip().split()
        revert_args = ["revert", "--no-edit"]
        if len(parents) > 2:
            revert_args.extend(["-m", "1"])
        revert_args.append(tag_commit)
        run_git(revert_args, cwd=rb_wt)
        revert_sha = head_sha(rb_wt, "HEAD")
        rb_branch = f"hotfix/revert-{tag_name.lstrip('v')}"
        run_git(["push", store.remote, f"{revert_sha}:refs/heads/{rb_branch}"], cwd=rb_wt)
        pr = backend.create_pr(
            title=f"Rollback {tag_name}",
            body=f"Reverts release `{tag_name}` (`{tag_commit[:12]}`) without deleting history or tags.",
            head=rb_branch,
            base=main_branch,
            draft=False,
            head_sha=revert_sha,
        )
        run_git(["push", store.remote, f"{revert_sha}:refs/heads/{main_branch}"], cwd=rb_wt)
        backend.update_pr(pr["number"], state="merged", head_sha=revert_sha)

        # Back-merge rollback into develop
        run_git(["worktree", "remove", "--force", str(rb_wt)], cwd=store.repo, check=False)
        run_git(["worktree", "add", "--detach", str(rb_wt), f"refs/remotes/{store.remote}/{develop_branch}"], cwd=store.repo)
        run_git(["merge", "--no-ff", "-m", f"Back-merge rollback of {tag_name}", revert_sha], cwd=rb_wt)
        dev_sha = head_sha(rb_wt, "HEAD")
        run_git(["push", store.remote, f"{dev_sha}:refs/heads/{develop_branch}"], cwd=rb_wt)

        return {
            "status": "rolled_back",
            "version": tag_name,
            "reverted_commit": tag_commit,
            "revert_sha": revert_sha,
            "rollback_pr": pr["number"],
            "develop_sha": dev_sha,
            "tag_preserved": True,
        }
    finally:
        if rb_wt.exists():
            run_git(["worktree", "remove", "--force", str(rb_wt)], cwd=store.repo, check=False)
