"""Multi-agent task lease coordination over the orphan `coordination` Git branch.

Implements atomic optimistic-concurrency claiming (no force push), scope conflict
detection, isolated worktrees, 90-minute leases, checkpointing, handoff/resume,
blocking, and non-destructive reconciliation.
"""

from __future__ import annotations

import json
import re
import uuid
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any

from . import (
    COORDINATION_BRANCH,
    DEFAULT_LEASE_MINUTES,
    DEFAULT_MAX_WIP,
    SHARED_SCOPES,
    STATUS_LABELS,
)
from .git_ops import (
    GitError,
    changed_files_between,
    create_tree_commit,
    create_worktree,
    fetch_ref,
    head_sha,
    push_commit_atomic,
    read_blob_from_commit,
    ref_exists,
    remote_has_branch,
    run_git,
    update_local_ref,
    working_tree_changed_files,
)
from .github_backend import TrackerBackend, TrackerError, utc_now_iso


class CoordinationError(RuntimeError):
    """Raised when a coordination rule rejects an action."""


def _parse_iso(ts: str) -> datetime:
    return datetime.strptime(ts, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc)


def _format_iso(dt: datetime) -> str:
    return dt.astimezone(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _slugify(text: str, max_len: int = 28) -> str:
    cleaned = re.sub(r"[^a-zA-Z0-9]+", "-", text.lower()).strip("-")
    return (cleaned[:max_len].strip("-")) or "task"


def _issue_status(issue: dict[str, Any]) -> str:
    for lb in issue.get("labels", []):
        if lb in STATUS_LABELS:
            return lb
    return "backlog"


def _set_status_label(labels: list[str], new_status: str) -> list[str]:
    kept = [lb for lb in labels if lb not in STATUS_LABELS]
    kept.append(new_status)
    return sorted(set(kept))


def _parse_dependencies(issue: dict[str, Any]) -> list[int]:
    body = issue.get("body") or ""
    deps: list[int] = []
    # Match explicit dependency line or section
    for line in body.splitlines():
        low = line.lower()
        if "зависимост" in low or "dependencies" in low or "depends" in low:
            for m in re.findall(r"#(\d+)", line):
                deps.append(int(m))
    # Also scan section right after "### Зависимости"
    sec = re.search(r"###\s*Зависимости\s*\n([^\n#][^\n]*)", body, re.IGNORECASE)
    if sec:
        for m in re.findall(r"#(\d+)", sec.group(1)):
            deps.append(int(m))
    return sorted(set(deps))


def _infer_scope_from_path(rel_path: str) -> str:
    p = rel_path.replace("\\", "/").lstrip("./")
    if p.startswith(".github/workflows/"):
        return "ci"
    if p.startswith(".github/"):
        return "contracts"
    if p.startswith("tools/"):
        return "tools"
    if p in ("AGENTS.md", "GEMINI.md", "pyproject.toml", ".gitignore", ".gitattributes"):
        return "contracts"
    if p.startswith("tests/"):
        return "tools"
    parts = p.split("/")
    return parts[0] if parts else "root"


class CoordinationStore:
    """Stores active leases in `leases.json` and audit log in `history.jsonl` on `coordination`."""

    def __init__(
        self,
        repo: Path,
        remote: str = "origin",
        branch: str = COORDINATION_BRANCH,
        *,
        max_wip: int = DEFAULT_MAX_WIP,
    ) -> None:
        self.repo = repo.resolve()
        self.remote = remote
        self.branch = branch
        self.max_wip = max_wip

    @staticmethod
    def empty_registry() -> dict[str, Any]:
        return {
            "schema_version": 1,
            "max_wip": DEFAULT_MAX_WIP,
            "leases": {},
            "revoked_leases": [],
            "updated_at": utc_now_iso(),
        }

    def ensure_initialized(self) -> str:
        """Ensure orphan coordination branch exists on remote (idempotent, no force push)."""
        if remote_has_branch(self.repo, self.remote, self.branch):
            fetch_ref(self.repo, self.remote, f"refs/heads/{self.branch}:refs/remotes/{self.remote}/{self.branch}")
            return head_sha(self.repo, f"refs/remotes/{self.remote}/{self.branch}")

        reg = self.empty_registry()
        reg["max_wip"] = self.max_wip
        init_event = json.dumps({"ts": utc_now_iso(), "event": "init", "branch": self.branch}) + "\n"
        commit_sha = create_tree_commit(
            self.repo,
            {
                "leases.json": json.dumps(reg, indent=2, ensure_ascii=False) + "\n",
                "history.jsonl": init_event,
            },
            message="coord: initialize coordination registry",
        )
        res = push_commit_atomic(self.repo, self.remote, commit_sha, self.branch)
        if res.code != 0:
            # Another process may have initialized it concurrently
            fetch_ref(self.repo, self.remote, f"refs/heads/{self.branch}:refs/remotes/{self.remote}/{self.branch}")
            if ref_exists(self.repo, f"refs/remotes/{self.remote}/{self.branch}"):
                return head_sha(self.repo, f"refs/remotes/{self.remote}/{self.branch}")
            raise CoordinationError(f"Failed to initialize {self.branch} on {self.remote}: {res.stderr}")
        fetch_ref(self.repo, self.remote, f"refs/heads/{self.branch}:refs/remotes/{self.remote}/{self.branch}")
        update_local_ref(self.repo, f"refs/heads/{self.branch}", commit_sha)
        return commit_sha

    def read_registry(self) -> tuple[str, dict[str, Any], str]:
        """Fetch latest coordination tip from remote and return (tip_sha, registry, history_text)."""
        fetch_res = fetch_ref(
            self.repo,
            self.remote,
            f"refs/heads/{self.branch}:refs/remotes/{self.remote}/{self.branch}",
        )
        remote_ref = f"refs/remotes/{self.remote}/{self.branch}"
        if fetch_res.code != 0 and not ref_exists(self.repo, remote_ref):
            raise CoordinationError(
                f"Cannot reach coordination branch '{self.branch}' on remote '{self.remote}'. "
                "New claims are refused while offline."
            )
        tip = head_sha(self.repo, remote_ref)
        raw_leases = read_blob_from_commit(self.repo, tip, "leases.json")
        raw_hist = read_blob_from_commit(self.repo, tip, "history.jsonl") or ""
        reg = json.loads(raw_leases) if raw_leases else self.empty_registry()
        return tip, reg, raw_hist

    def try_push_registry(
        self,
        parent_sha: str,
        registry: dict[str, Any],
        history_text: str,
        event: dict[str, Any],
        message: str,
    ) -> tuple[bool, str]:
        """Attempt optimistic CAS commit+push to remote coordination branch (no force push)."""
        registry["updated_at"] = utc_now_iso()
        event_line = json.dumps({"ts": registry["updated_at"], **event}, ensure_ascii=False) + "\n"
        new_hist = history_text + event_line
        commit_sha = create_tree_commit(
            self.repo,
            {
                "leases.json": json.dumps(registry, indent=2, ensure_ascii=False) + "\n",
                "history.jsonl": new_hist,
            },
            message=message,
            parent_sha=parent_sha,
        )
        res = push_commit_atomic(self.repo, self.remote, commit_sha, self.branch)
        if res.code != 0:
            return False, (res.stderr or res.stdout).strip()
        update_local_ref(self.repo, f"refs/remotes/{self.remote}/{self.branch}", commit_sha)
        update_local_ref(self.repo, f"refs/heads/{self.branch}", commit_sha)
        return True, commit_sha


def _active_leases(reg: dict[str, Any], now: datetime) -> dict[str, dict[str, Any]]:
    """Return leases that currently hold locks (active, review, handed_off, or non-released blocked)."""
    result: dict[str, dict[str, Any]] = {}
    for k, lease in reg.get("leases", {}).items():
        status = lease.get("status", "active")
        if status == "active":
            exp = _parse_iso(lease["expires_at"])
            if exp <= now:
                continue  # expired — requires reconcile/resume
        result[k] = lease
    return result


def claim_task(
    store: CoordinationStore,
    backend: TrackerBackend,
    *,
    issue_number: int,
    session_id: str,
    scopes: list[str],
    base_branch: str = "develop",
    lease_minutes: int = DEFAULT_LEASE_MINUTES,
    worktrees_dir: Path | None = None,
    max_retries: int = 3,
    branch_prefix: str = "feat",
) -> dict[str, Any]:
    """Atomically claim a ready issue, then create branch/worktree and update Issue."""
    norm_scopes = sorted({s.strip().lower() for s in scopes if s.strip()})
    if not norm_scopes:
        raise CoordinationError("At least one scope must be specified when claiming a task.")

    for attempt in range(1, max_retries + 1):
        tip, reg, hist = store.read_registry()
        now = datetime.now(timezone.utc)
        issue = backend.get_issue(issue_number)

        # 1. Check issue status
        status = _issue_status(issue)
        if status != "ready":
            raise CoordinationError(
                f"Issue #{issue_number} is in status '{status}', expected 'ready'."
            )

        # 2. Check dependencies
        deps = _parse_dependencies(issue)
        for dep_num in deps:
            dep_issue = backend.get_issue(dep_num)
            dep_status = _issue_status(dep_issue)
            if dep_status not in ("integrated", "released"):
                raise CoordinationError(
                    f"Issue #{issue_number} depends on #{dep_num} (status '{dep_status}'); "
                    "dependencies must be 'integrated' or 'released' first."
                )

        active = _active_leases(reg, now)
        # 3. Check issue not already leased
        if str(issue_number) in active:
            holder = active[str(issue_number)]
            raise CoordinationError(
                f"Issue #{issue_number} is already claimed by session '{holder['session_id']}' "
                f"(lease {holder['lease_id']}, status {holder['status']})."
            )

        # 4. One active task per session
        for held in active.values():
            if held["session_id"] == session_id and held["status"] in ("active", "review"):
                raise CoordinationError(
                    f"Session '{session_id}' already holds active task #{held['issue']}."
                )

        # 5. Concurrency cap (max_wip active implementers)
        implementing = [l for l in active.values() if l["status"] in ("active", "review")]
        cap = int(reg.get("max_wip", store.max_wip))
        if len(implementing) >= cap:
            raise CoordinationError(
                f"WIP limit reached ({len(implementing)}/{cap} concurrent implementers active)."
            )

        # 6. Check scope conflicts (including shared scopes & leases still in review)
        for held in active.values():
            held_scopes = set(held.get("scopes", []))
            if held["status"] == "blocked":
                held_scopes -= set(held.get("released_scopes", []))
            overlap = held_scopes.intersection(norm_scopes)
            if overlap:
                shared_note = " (shared scope)" if overlap.intersection(SHARED_SCOPES) else ""
                raise CoordinationError(
                    f"Scope conflict{shared_note}: {sorted(overlap)} reserved by issue #{held['issue']} "
                    f"(session {held['session_id']}, status {held['status']})."
                )

        # Fetch base branch SHA for reproducibility
        fetch_ref(store.repo, store.remote, f"refs/heads/{base_branch}:refs/remotes/{store.remote}/{base_branch}")
        base_ref = (
            f"refs/remotes/{store.remote}/{base_branch}"
            if ref_exists(store.repo, f"refs/remotes/{store.remote}/{base_branch}")
            else base_branch
        )
        base_sha = head_sha(store.repo, base_ref)

        slug = _slugify(issue["title"])
        branch_name = f"{branch_prefix}/{issue_number}-{slug}"
        wt_root = (worktrees_dir or (store.repo / ".worktrees")).resolve()
        wt_path = wt_root / f"issue-{issue_number}-{slug}"
        lease_id = f"lease-{issue_number}-{uuid.uuid4().hex[:10]}"

        lease = {
            "issue": issue_number,
            "session_id": session_id,
            "lease_id": lease_id,
            "scopes": norm_scopes,
            "released_scopes": [],
            "branch": branch_name,
            "worktree": str(wt_path),
            "base_branch": base_branch,
            "base_sha": base_sha,
            "head_sha": base_sha,
            "created_at": _format_iso(now),
            "updated_at": _format_iso(now),
            "expires_at": _format_iso(now + timedelta(minutes=lease_minutes)),
            "status": "active",
            "pr_number": None,
            "handoff": None,
            "blocker": None,
            "issue_synced": False,
        }
        reg.setdefault("leases", {})[str(issue_number)] = lease
        ok, push_info = store.try_push_registry(
            tip,
            reg,
            hist,
            event={"event": "claim", "issue": issue_number, "session_id": session_id, "lease_id": lease_id, "scopes": norm_scopes},
            message=f"coord: claim #{issue_number} by {session_id} ({lease_id})",
        )
        if not ok:
            if attempt < max_retries:
                continue  # Race lost — re-fetch and re-run ALL checks!
            raise CoordinationError(
                f"Lost concurrent claim race for #{issue_number} after {attempt} attempts: {push_info}"
            )

        # Push won! Now update Issue & re-read to verify consistency.
        partial_failure: str | None = None
        try:
            new_labels = _set_status_label(issue["labels"], "in-progress")
            backend.update_issue(issue_number, labels=new_labels)
            backend.add_comment(
                issue_number,
                f"Claimed by `{session_id}` · `{lease_id}` · branch `{branch_name}` · "
                f"scopes `{', '.join(norm_scopes)}` · expires `{lease['expires_at']}`.",
            )
            verified = backend.get_issue(issue_number)
            if _issue_status(verified) != "in-progress":
                partial_failure = "Issue status did not reflect 'in-progress' on re-read"
        except TrackerError as exc:
            partial_failure = str(exc)

        if partial_failure:
            # Stop start cleanly without creating worktree; reconcile will restore consistency
            return {
                "status": "partial_failure",
                "issue": issue_number,
                "lease_id": lease_id,
                "session_id": session_id,
                "branch": branch_name,
                "worktree": None,
                "error": partial_failure,
                "next_action": "Run `python tools/project.py reconcile` once tracker connectivity returns.",
            }

        # Mark issue_synced = True in coordination (best effort)
        tip2, reg2, hist2 = store.read_registry()
        if str(issue_number) in reg2.get("leases", {}) and reg2["leases"][str(issue_number)]["lease_id"] == lease_id:
            reg2["leases"][str(issue_number)]["issue_synced"] = True
            store.try_push_registry(
                tip2,
                reg2,
                hist2,
                event={"event": "claim_synced", "issue": issue_number, "lease_id": lease_id},
                message=f"coord: confirm issue sync for #{issue_number}",
            )

        # Create isolated branch & worktree ONLY after claim & issue sync succeeded
        created_wt = create_worktree(store.repo, branch_name, base_ref, wt_path)
        return {
            "status": "claimed",
            "issue": issue_number,
            "lease_id": lease_id,
            "session_id": session_id,
            "scopes": norm_scopes,
            "branch": branch_name,
            "worktree": str(created_wt),
            "base_sha": base_sha,
            "expires_at": lease["expires_at"],
        }

    raise CoordinationError(f"Failed to claim #{issue_number}")


def _validate_lease_owner(reg: dict[str, Any], issue_number: int, session_id: str, lease_id: str) -> dict[str, Any]:
    lease = reg.get("leases", {}).get(str(issue_number))
    if not lease:
        raise CoordinationError(f"No active lease found for issue #{issue_number}.")
    if lease["lease_id"] != lease_id or lease["session_id"] != session_id:
        raise CoordinationError(
            f"Stale or mismatched lease for #{issue_number}: provided ({session_id}, {lease_id}), "
            f"current holder is ({lease['session_id']}, {lease['lease_id']})."
        )
    if lease_id in reg.get("revoked_leases", []):
        raise CoordinationError(f"Lease {lease_id} has been revoked.")
    return lease


def checkpoint_task(
    store: CoordinationStore,
    *,
    issue_number: int,
    session_id: str,
    lease_id: str,
    worktree: Path,
    push: bool = True,
    lease_minutes: int = DEFAULT_LEASE_MINUTES,
    enforce_scopes: bool = True,
) -> dict[str, Any]:
    """Verify lease ownership & scope boundaries, push branch commits, and extend lease."""
    tip, reg, hist = store.read_registry()
    lease = _validate_lease_owner(reg, issue_number, session_id, lease_id)

    wt = worktree.resolve()
    current_sha = head_sha(wt, "HEAD")
    branch_name = lease["branch"]

    if enforce_scopes:
        touched = set(changed_files_between(wt, lease["base_sha"], "HEAD")) | set(working_tree_changed_files(wt))
        allowed = set(lease["scopes"])
        out_of_scope = [f for f in sorted(touched) if _infer_scope_from_path(f) not in allowed]
        if out_of_scope:
            raise CoordinationError(
                f"Files modified outside declared scopes {sorted(allowed)}: {out_of_scope}. "
                "Update lease scopes before editing."
            )

    pushed = False
    push_note = "local-only"
    if push:
        p = run_git(["push", "-u", store.remote, branch_name], cwd=wt, check=False)
        if p.code == 0:
            pushed = True
            push_note = "pushed"
        else:
            push_note = f"local-only (push failed: {(p.stderr or p.stdout).strip()[:120]})"

    now = datetime.now(timezone.utc)
    lease["head_sha"] = current_sha
    lease["updated_at"] = _format_iso(now)
    lease["expires_at"] = _format_iso(now + timedelta(minutes=lease_minutes))
    lease["last_push_state"] = push_note

    ok, err = store.try_push_registry(
        tip,
        reg,
        hist,
        event={"event": "checkpoint", "issue": issue_number, "lease_id": lease_id, "head_sha": current_sha, "pushed": pushed},
        message=f"coord: checkpoint #{issue_number} ({current_sha[:8]})",
    )
    if not ok:
        raise CoordinationError(f"Checkpoint registry update failed: {err}")

    return {
        "status": "checkpointed",
        "issue": issue_number,
        "lease_id": lease_id,
        "branch": branch_name,
        "head_sha": current_sha,
        "pushed": pushed,
        "push_note": push_note,
        "expires_at": lease["expires_at"],
    }


def handoff_task(
    store: CoordinationStore,
    backend: TrackerBackend,
    *,
    issue_number: int,
    session_id: str,
    lease_id: str,
    worktree: Path,
    done: str,
    remaining: str,
    next_step: str,
    blockers: str = "Блокировок нет",
    push: bool = True,
) -> dict[str, Any]:
    """Push working commits (or note local-only), open/update draft PR, and leave concise handoff."""
    tip, reg, hist = store.read_registry()
    lease = _validate_lease_owner(reg, issue_number, session_id, lease_id)

    wt = worktree.resolve()
    current_sha = head_sha(wt, "HEAD")
    branch_name = lease["branch"]

    pushed = False
    local_warning = ""
    if push:
        p = run_git(["push", "-u", store.remote, branch_name], cwd=wt, check=False)
        if p.code == 0:
            pushed = True
        else:
            local_warning = f" (ВНИМАНИЕ: коммит остался только локально: {(p.stderr or p.stdout).strip()[:100]})"
    else:
        local_warning = " (ВНИМАНИЕ: push пропущен, изменения локальны)"

    issue = backend.get_issue(issue_number)
    status = _issue_status(issue)
    scope_str = ",".join(lease["scopes"])
    ts = utc_now_iso()
    note = (
        f"#{issue_number} · {scope_str} · {status} · ветка {branch_name} · коммит {current_sha[:12]}{local_warning}\n"
        f"Готово — {done}\n"
        f"Осталось — {remaining}. Следующий шаг — {next_step}. {blockers}.\n"
        f"Updated (UTC): {ts}"
    )

    # Create or update draft PR if pushed
    pr_number = lease.get("pr_number")
    if pushed:
        pr_body = f"Refs #{issue_number}\n\n## Handoff\n\n{note}\n\n- Lease ID: `{lease_id}`\n- Session ID: `{session_id}`\n"
        if pr_number:
            backend.update_pr(int(pr_number), body=pr_body, draft=True, head_sha=current_sha)
        else:
            pr = backend.create_pr(
                title=f"[WIP] {issue['title']}",
                body=pr_body,
                head=branch_name,
                base=lease["base_branch"],
                draft=True,
                head_sha=current_sha,
            )
            pr_number = pr["number"]

    lease["head_sha"] = current_sha
    lease["pr_number"] = pr_number
    lease["status"] = "handed_off"
    lease["updated_at"] = ts
    lease["handoff"] = {
        "from_session": session_id,
        "from_lease": lease_id,
        "head_sha": current_sha,
        "pushed": pushed,
        "done": done,
        "remaining": remaining,
        "next_step": next_step,
        "blockers": blockers,
        "note": note,
        "updated_at": ts,
    }

    ok, err = store.try_push_registry(
        tip,
        reg,
        hist,
        event={"event": "handoff", "issue": issue_number, "lease_id": lease_id, "head_sha": current_sha, "pushed": pushed},
        message=f"coord: handoff #{issue_number} at {current_sha[:8]}",
    )
    if not ok:
        raise CoordinationError(f"Failed to push handoff to coordination: {err}")

    backend.add_comment(issue_number, f"**Передача задачи (Handoff)**\n\n> " + note.replace("\n", "\n> "))
    return {
        "status": "handed_off",
        "issue": issue_number,
        "lease_id": lease_id,
        "head_sha": current_sha,
        "pushed": pushed,
        "pr_number": pr_number,
        "note": note,
    }


def resume_task(
    store: CoordinationStore,
    backend: TrackerBackend,
    *,
    issue_number: int,
    new_session_id: str,
    lease_minutes: int = DEFAULT_LEASE_MINUTES,
    worktrees_dir: Path | None = None,
) -> dict[str, Any]:
    """Take over a handed-off or expired/stale task on a NEW branch from confirmed SHA."""
    tip, reg, hist = store.read_registry()
    old_lease = reg.get("leases", {}).get(str(issue_number))
    if not old_lease:
        raise CoordinationError(f"No lease record exists for issue #{issue_number} to resume.")

    now = datetime.now(timezone.utc)
    is_expired = old_lease["status"] == "active" and _parse_iso(old_lease["expires_at"]) <= now
    if old_lease["status"] not in ("handed_off", "stale") and not is_expired:
        raise CoordinationError(
            f"Issue #{issue_number} cannot be resumed: status is '{old_lease['status']}' and lease has not expired."
        )

    # Verify confirmed SHA exists on remote branch
    old_branch = old_lease["branch"]
    fetch_ref(store.repo, store.remote, f"refs/heads/{old_branch}:refs/remotes/{store.remote}/{old_branch}")
    remote_branch_ref = f"refs/remotes/{store.remote}/{old_branch}"
    if not ref_exists(store.repo, remote_branch_ref):
        raise CoordinationError(
            f"Previous branch '{old_branch}' is not on remote '{store.remote}'; cannot verify handoff SHA."
        )
    confirmed_sha = head_sha(store.repo, remote_branch_ref)
    expected_sha = old_lease.get("head_sha")
    if expected_sha and confirmed_sha != expected_sha:
        raise CoordinationError(
            f"SHA mismatch on '{old_branch}': handoff recorded {expected_sha}, remote has {confirmed_sha}."
        )

    # Revoke old lease_id so stale session can NEVER update issue or pass integrate
    revoked = set(reg.get("revoked_leases", []))
    revoked.add(old_lease["lease_id"])
    reg["revoked_leases"] = sorted(revoked)

    new_lease_id = f"lease-{issue_number}-{uuid.uuid4().hex[:10]}"
    rev_suffix = uuid.uuid4().hex[:4]
    new_branch = f"{old_branch}-r{rev_suffix}"
    wt_root = (worktrees_dir or (store.repo / ".worktrees")).resolve()
    wt_path = wt_root / f"issue-{issue_number}-resume-{rev_suffix}"

    new_lease = dict(old_lease)
    new_lease.update(
        {
            "session_id": new_session_id,
            "lease_id": new_lease_id,
            "previous_lease_id": old_lease["lease_id"],
            "previous_branch": old_branch,
            "branch": new_branch,
            "worktree": str(wt_path),
            "head_sha": confirmed_sha,
            "status": "active",
            "updated_at": _format_iso(now),
            "expires_at": _format_iso(now + timedelta(minutes=lease_minutes)),
        }
    )
    reg["leases"][str(issue_number)] = new_lease

    ok, err = store.try_push_registry(
        tip,
        reg,
        hist,
        event={
            "event": "resume",
            "issue": issue_number,
            "old_lease_id": old_lease["lease_id"],
            "new_lease_id": new_lease_id,
            "new_session_id": new_session_id,
            "confirmed_sha": confirmed_sha,
            "new_branch": new_branch,
        },
        message=f"coord: resume #{issue_number} by {new_session_id} ({new_lease_id})",
    )
    if not ok:
        raise CoordinationError(f"Failed to push resume lease to coordination: {err}")

    created_wt = create_worktree(store.repo, new_branch, confirmed_sha, wt_path)
    backend.add_comment(
        issue_number,
        f"Resumed by `{new_session_id}` · new lease `{new_lease_id}` (revoked `{old_lease['lease_id']}`) · "
        f"new branch `{new_branch}` from confirmed SHA `{confirmed_sha[:12]}`.",
    )
    return {
        "status": "resumed",
        "issue": issue_number,
        "session_id": new_session_id,
        "lease_id": new_lease_id,
        "revoked_lease_id": old_lease["lease_id"],
        "confirmed_sha": confirmed_sha,
        "branch": new_branch,
        "worktree": str(created_wt),
        "handoff": old_lease.get("handoff"),
    }


def block_task(
    store: CoordinationStore,
    backend: TrackerBackend,
    *,
    issue_number: int,
    reason: str,
    owner: str,
    next_action: str,
    release_scopes: list[str] | None = None,
) -> dict[str, Any]:
    """Mark an issue blocked, recording blocker owner, next action, and released scopes."""
    tip, reg, hist = store.read_registry()
    issue = backend.get_issue(issue_number)
    new_labels = _set_status_label(issue["labels"], "blocked")
    rel = sorted({s.strip().lower() for s in (release_scopes or []) if s.strip()})
    blocker_info = {
        "reason": reason,
        "owner": owner,
        "next_action": next_action,
        "released_scopes": rel,
        "updated_at": utc_now_iso(),
    }

    if str(issue_number) in reg.get("leases", {}):
        lease = reg["leases"][str(issue_number)]
        lease["status"] = "blocked"
        lease["blocker"] = blocker_info
        lease["released_scopes"] = rel
        lease["updated_at"] = blocker_info["updated_at"]
        ok, err = store.try_push_registry(
            tip,
            reg,
            hist,
            event={"event": "block", "issue": issue_number, "owner": owner, "released_scopes": rel},
            message=f"coord: block #{issue_number}",
        )
        if not ok:
            raise CoordinationError(f"Failed to update coordination on block: {err}")

    backend.update_issue(issue_number, labels=new_labels)
    backend.add_comment(
        issue_number,
        f"**Blocked**\n- Причина: {reason}\n- Владелец блокировки: {owner}\n"
        f"- Следующее действие: {next_action}\n- Освобождённые области: {', '.join(rel) or 'нет'}",
    )
    return {"status": "blocked", "issue": issue_number, "blocker": blocker_info}


def reconcile_state(store: CoordinationStore, backend: TrackerBackend) -> dict[str, Any]:
    """Reconcile coordination leases against tracker issues without deleting branches or files."""
    tip, reg, hist = store.read_registry()
    now = datetime.now(timezone.utc)
    issues_by_num = {i["number"]: i for i in backend.list_issues(state="all")}
    prs_by_num = {p["number"]: p for p in backend.list_prs(state="all")}

    actions: list[str] = []
    mutated_reg = False

    for key in list(reg.get("leases", {}).keys()):
        lease = reg["leases"][key]
        num = int(lease["issue"])
        issue = issues_by_num.get(num)
        if not issue:
            actions.append(f"Removed orphan lease for missing issue #{num}")
            del reg["leases"][key]
            mutated_reg = True
            continue

        st = _issue_status(issue)
        # Case 1: Issue already integrated/released -> clean up stale lease
        if st in ("integrated", "released"):
            actions.append(f"Released completed lease {lease['lease_id']} for #{num} (status '{st}')")
            del reg["leases"][key]
            mutated_reg = True
            continue

        # Case 2: Linked PR already merged -> clean up lease
        pr_num = lease.get("pr_number")
        if pr_num and pr_num in prs_by_num and prs_by_num[pr_num]["state"] == "merged":
            actions.append(f"Released lease {lease['lease_id']} for #{num} (PR #{pr_num} merged)")
            del reg["leases"][key]
            mutated_reg = True
            continue

        # Case 3: Partial claim failure (lease exists in coordination, Issue still 'ready')
        if st == "ready" and lease["status"] == "active":
            new_labels = _set_status_label(issue["labels"], "in-progress")
            backend.update_issue(num, labels=new_labels)
            backend.add_comment(
                num,
                f"Reconciled partial claim: synced Issue status to `in-progress` for existing lease `{lease['lease_id']}` "
                f"(session `{lease['session_id']}`). No duplicate claim issued.",
            )
            lease["issue_synced"] = True
            mutated_reg = True
            actions.append(f"Synced partial claim for #{num} -> in-progress ({lease['lease_id']})")
            continue

        # Case 4: Expired active lease -> mark stale (do NOT delete branch or files)
        if lease["status"] == "active" and _parse_iso(lease["expires_at"]) <= now:
            lease["status"] = "stale"
            lease["updated_at"] = _format_iso(now)
            mutated_reg = True
            backend.add_comment(
                num,
                f"Lease `{lease['lease_id']}` (session `{lease['session_id']}`) expired at `{lease['expires_at']}` "
                "and is marked `stale`. Branch preserved; ready for integrator check or `resume`.",
            )
            actions.append(f"Marked expired lease {lease['lease_id']} for #{num} as stale")

    # Case 5: Issue says 'in-progress' in tracker, but no lease exists in coordination
    for num, issue in issues_by_num.items():
        if _issue_status(issue) == "in-progress" and str(num) not in reg.get("leases", {}):
            new_labels = _set_status_label(issue["labels"], "ready")
            backend.update_issue(num, labels=new_labels)
            backend.add_comment(
                num,
                "Reconciled: issue was `in-progress` with no active lease in `coordination`; returned to `ready`. "
                "Existing branches and files were not touched.",
            )
            actions.append(f"Returned unleased in-progress issue #{num} to ready")

    if mutated_reg:
        ok, err = store.try_push_registry(
            tip,
            reg,
            hist,
            event={"event": "reconcile", "actions": actions},
            message=f"coord: reconcile ({len(actions)} adjustments)",
        )
        if not ok:
            raise CoordinationError(f"Reconcile push failed: {err}")

    return {"status": "reconciled", "actions": actions, "active_leases": len(reg.get("leases", {}))}
