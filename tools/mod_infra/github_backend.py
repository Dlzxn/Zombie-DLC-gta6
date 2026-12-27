"""Tracker backend abstraction: GitHub CLI (`gh`) and cross-process JSON Mock backend."""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import time
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any


def utc_now_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


class TrackerError(RuntimeError):
    """Raised when tracker operations fail (network drop, auth missing, API error)."""

    def __init__(self, message: str, status: str = "api_error") -> None:
        super().__init__(message)
        self.status = status


@dataclass
class AccessReport:
    backend: str
    auth: str
    issues: str
    milestones: str
    prs: str
    actions: str
    branch_protection: str
    details: dict[str, str]


class TrackerBackend:
    """Common interface for GitHub CLI and Mock tracker backends."""

    backend_name: str = "base"

    def check_access(self) -> AccessReport:
        raise NotImplementedError

    def list_labels(self) -> list[dict[str, Any]]:
        raise NotImplementedError

    def ensure_label(self, name: str, color: str, description: str) -> dict[str, Any]:
        raise NotImplementedError

    def list_milestones(self) -> list[dict[str, Any]]:
        raise NotImplementedError

    def ensure_milestone(self, title: str, description: str = "") -> dict[str, Any]:
        raise NotImplementedError

    def close_milestone(self, title: str) -> dict[str, Any]:
        raise NotImplementedError

    def list_issues(self, state: str = "all") -> list[dict[str, Any]]:
        raise NotImplementedError

    def get_issue(self, number: int) -> dict[str, Any]:
        raise NotImplementedError

    def create_issue(
        self,
        title: str,
        body: str,
        labels: list[str] | None = None,
        milestone: str | None = None,
    ) -> dict[str, Any]:
        raise NotImplementedError

    def update_issue(
        self,
        number: int,
        *,
        title: str | None = None,
        body: str | None = None,
        labels: list[str] | None = None,
        state: str | None = None,
        milestone: str | None = None,
    ) -> dict[str, Any]:
        raise NotImplementedError

    def add_comment(self, number: int, body: str) -> dict[str, Any]:
        raise NotImplementedError

    def list_prs(self, state: str = "all") -> list[dict[str, Any]]:
        raise NotImplementedError

    def get_pr(self, number: int) -> dict[str, Any]:
        raise NotImplementedError

    def create_pr(
        self,
        title: str,
        body: str,
        head: str,
        base: str,
        *,
        draft: bool = False,
        head_sha: str | None = None,
    ) -> dict[str, Any]:
        raise NotImplementedError

    def update_pr(
        self,
        number: int,
        *,
        body: str | None = None,
        draft: bool | None = None,
        state: str | None = None,
        head_sha: str | None = None,
    ) -> dict[str, Any]:
        raise NotImplementedError

    def set_pr_check(self, number: int, head_sha: str, status: str, summary: str = "") -> None:
        """Record check result (implemented in Mock backend; GitHub uses Actions)."""
        raise NotImplementedError

    def get_pr_check(self, number: int, head_sha: str) -> dict[str, Any]:
        raise NotImplementedError

    def list_releases(self) -> list[dict[str, Any]]:
        raise NotImplementedError

    def create_release(
        self,
        tag: str,
        name: str,
        notes: str,
        target_commitish: str,
    ) -> dict[str, Any]:
        raise NotImplementedError

    def get_branch_protection(self, branch: str) -> dict[str, Any]:
        raise NotImplementedError


class _FileLock:
    """Cross-platform cooperative lockfile for safe multi-process mock access."""

    def __init__(self, target: Path, timeout_s: float = 10.0) -> None:
        self.lock_path = Path(str(target) + ".lock")
        self.timeout_s = timeout_s
        self.fd: int | None = None

    def __enter__(self) -> _FileLock:
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        deadline = time.monotonic() + self.timeout_s
        while True:
            try:
                self.fd = os.open(str(self.lock_path), os.O_CREAT | os.O_EXCL | os.O_RDWR)
                os.write(self.fd, f"{os.getpid()}".encode("ascii"))
                return self
            except FileExistsError:
                if time.monotonic() >= deadline:
                    raise TimeoutError(f"Could not acquire lock {self.lock_path}")
                time.sleep(0.02)

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        if self.fd is not None:
            try:
                os.close(self.fd)
            except OSError:
                pass
            self.fd = None
        try:
            self.lock_path.unlink(missing_ok=True)
        except OSError:
            pass


class MockTrackerBackend(TrackerBackend):
    """Stateful JSON-backed GitHub simulator for CI, offline dev, and acceptance tests."""

    backend_name = "mock"

    def __init__(self, state_file: Path) -> None:
        self.state_file = state_file.resolve()
        self.state_file.parent.mkdir(parents=True, exist_ok=True)
        if not self.state_file.exists():
            self._write_raw(self._empty_state())

    @staticmethod
    def _empty_state() -> dict[str, Any]:
        return {
            "next_issue": 1,
            "next_pr": 1,
            "labels": {},
            "milestones": {},
            "issues": {},
            "prs": {},
            "checks": {},
            "releases": [],
            "branch_protection": {
                "main": {"protected": False, "status": "no_permission", "details": "Simulated free-plan limit"},
                "develop": {"protected": False, "status": "no_permission", "details": "Simulated free-plan limit"},
            },
            "faults": {"fail_next_issue_update": False},
        }

    def _read_raw(self) -> dict[str, Any]:
        return json.loads(self.state_file.read_text(encoding="utf-8"))

    def _write_raw(self, data: dict[str, Any]) -> None:
        tmp = self.state_file.with_suffix(".tmp")
        tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        os.replace(tmp, self.state_file)

    def set_fault(self, name: str, value: bool) -> None:
        with _FileLock(self.state_file):
            state = self._read_raw()
            state.setdefault("faults", {})[name] = value
            self._write_raw(state)

    def check_access(self) -> AccessReport:
        return AccessReport(
            backend="mock",
            auth="ok",
            issues="ok",
            milestones="ok",
            prs="ok",
            actions="ok",
            branch_protection="no_permission",
            details={"note": "Local mock tracker (no live GitHub API calls)."},
        )

    def list_labels(self) -> list[dict[str, Any]]:
        with _FileLock(self.state_file):
            return list(self._read_raw()["labels"].values())

    def ensure_label(self, name: str, color: str, description: str) -> dict[str, Any]:
        with _FileLock(self.state_file):
            state = self._read_raw()
            label = {"name": name, "color": color, "description": description}
            state["labels"][name] = label
            self._write_raw(state)
            return label

    def list_milestones(self) -> list[dict[str, Any]]:
        with _FileLock(self.state_file):
            return list(self._read_raw()["milestones"].values())

    def ensure_milestone(self, title: str, description: str = "") -> dict[str, Any]:
        with _FileLock(self.state_file):
            state = self._read_raw()
            existing = state["milestones"].get(title)
            if existing:
                return existing
            ms = {
                "number": len(state["milestones"]) + 1,
                "title": title,
                "description": description,
                "state": "open",
            }
            state["milestones"][title] = ms
            self._write_raw(state)
            return ms

    def close_milestone(self, title: str) -> dict[str, Any]:
        with _FileLock(self.state_file):
            state = self._read_raw()
            if title not in state["milestones"]:
                raise TrackerError(f"Milestone {title!r} not found")
            state["milestones"][title]["state"] = "closed"
            self._write_raw(state)
            return state["milestones"][title]

    def list_issues(self, state: str = "all") -> list[dict[str, Any]]:
        with _FileLock(self.state_file):
            items = list(self._read_raw()["issues"].values())
            if state != "all":
                items = [i for i in items if i["state"] == state]
            items.sort(key=lambda x: x["number"])
            return items

    def get_issue(self, number: int) -> dict[str, Any]:
        with _FileLock(self.state_file):
            issue = self._read_raw()["issues"].get(str(number))
            if not issue:
                raise TrackerError(f"Issue #{number} not found")
            return issue

    def create_issue(
        self,
        title: str,
        body: str,
        labels: list[str] | None = None,
        milestone: str | None = None,
    ) -> dict[str, Any]:
        with _FileLock(self.state_file):
            state = self._read_raw()
            num = state["next_issue"]
            state["next_issue"] += 1
            now = utc_now_iso()
            issue = {
                "number": num,
                "title": title,
                "body": body,
                "labels": sorted(set(labels or [])),
                "milestone": milestone,
                "state": "open",
                "comments": [],
                "created_at": now,
                "updated_at": now,
                "url": f"mock://issues/{num}",
            }
            state["issues"][str(num)] = issue
            self._write_raw(state)
            return issue

    def update_issue(
        self,
        number: int,
        *,
        title: str | None = None,
        body: str | None = None,
        labels: list[str] | None = None,
        state: str | None = None,
        milestone: str | None = None,
    ) -> dict[str, Any]:
        with _FileLock(self.state_file):
            data = self._read_raw()
            if data.get("faults", {}).get("fail_next_issue_update"):
                data["faults"]["fail_next_issue_update"] = False
                self._write_raw(data)
                raise TrackerError("Simulated network failure during issue update", status="network_error")
            issue = data["issues"].get(str(number))
            if not issue:
                raise TrackerError(f"Issue #{number} not found")
            if title is not None:
                issue["title"] = title
            if body is not None:
                issue["body"] = body
            if labels is not None:
                issue["labels"] = sorted(set(labels))
            if state is not None:
                issue["state"] = state
            if milestone is not None:
                issue["milestone"] = milestone
            issue["updated_at"] = utc_now_iso()
            self._write_raw(data)
            return issue

    def add_comment(self, number: int, body: str) -> dict[str, Any]:
        with _FileLock(self.state_file):
            data = self._read_raw()
            issue = data["issues"].get(str(number))
            if not issue:
                raise TrackerError(f"Issue #{number} not found")
            comment = {"body": body, "created_at": utc_now_iso()}
            issue["comments"].append(comment)
            issue["updated_at"] = comment["created_at"]
            self._write_raw(data)
            return comment

    def list_prs(self, state: str = "all") -> list[dict[str, Any]]:
        with _FileLock(self.state_file):
            items = list(self._read_raw()["prs"].values())
            if state != "all":
                items = [p for p in items if p["state"] == state]
            items.sort(key=lambda x: x["number"])
            return items

    def get_pr(self, number: int) -> dict[str, Any]:
        with _FileLock(self.state_file):
            pr = self._read_raw()["prs"].get(str(number))
            if not pr:
                raise TrackerError(f"PR #{number} not found")
            return pr

    def create_pr(
        self,
        title: str,
        body: str,
        head: str,
        base: str,
        *,
        draft: bool = False,
        head_sha: str | None = None,
    ) -> dict[str, Any]:
        with _FileLock(self.state_file):
            data = self._read_raw()
            num = data["next_pr"]
            data["next_pr"] += 1
            now = utc_now_iso()
            pr = {
                "number": num,
                "title": title,
                "body": body,
                "head": head,
                "base": base,
                "draft": draft,
                "state": "open",
                "head_sha": head_sha or "",
                "approved_sha": "",
                "created_at": now,
                "updated_at": now,
                "url": f"mock://pulls/{num}",
            }
            data["prs"][str(num)] = pr
            self._write_raw(data)
            return pr

    def update_pr(
        self,
        number: int,
        *,
        body: str | None = None,
        draft: bool | None = None,
        state: str | None = None,
        head_sha: str | None = None,
    ) -> dict[str, Any]:
        with _FileLock(self.state_file):
            data = self._read_raw()
            pr = data["prs"].get(str(number))
            if not pr:
                raise TrackerError(f"PR #{number} not found")
            if body is not None:
                pr["body"] = body
            if draft is not None:
                pr["draft"] = draft
            if state is not None:
                pr["state"] = state
            if head_sha is not None:
                if pr.get("head_sha") and pr["head_sha"] != head_sha:
                    pr["approved_sha"] = ""
                pr["head_sha"] = head_sha
            pr["updated_at"] = utc_now_iso()
            self._write_raw(data)
            return pr

    def set_pr_check(self, number: int, head_sha: str, status: str, summary: str = "") -> None:
        with _FileLock(self.state_file):
            data = self._read_raw()
            data["checks"][f"{number}:{head_sha}"] = {
                "status": status,
                "head_sha": head_sha,
                "summary": summary,
                "updated_at": utc_now_iso(),
            }
            self._write_raw(data)

    def get_pr_check(self, number: int, head_sha: str) -> dict[str, Any]:
        with _FileLock(self.state_file):
            data = self._read_raw()
            rec = data["checks"].get(f"{number}:{head_sha}")
            if not rec:
                return {"status": "pending", "head_sha": head_sha, "summary": "No check recorded for exact SHA"}
            return rec

    def list_releases(self) -> list[dict[str, Any]]:
        with _FileLock(self.state_file):
            return list(self._read_raw()["releases"])

    def create_release(
        self,
        tag: str,
        name: str,
        notes: str,
        target_commitish: str,
    ) -> dict[str, Any]:
        with _FileLock(self.state_file):
            data = self._read_raw()
            for rel in data["releases"]:
                if rel["tag"] == tag:
                    return rel
            rel = {
                "tag": tag,
                "name": name,
                "notes": notes,
                "target_commitish": target_commitish,
                "created_at": utc_now_iso(),
                "url": f"mock://releases/{tag}",
            }
            data["releases"].append(rel)
            self._write_raw(data)
            return rel

    def get_branch_protection(self, branch: str) -> dict[str, Any]:
        with _FileLock(self.state_file):
            bp = self._read_raw().get("branch_protection", {}).get(branch)
            return bp or {"protected": False, "status": "no_permission", "details": "Not configured"}


class GhCliBackend(TrackerBackend):
    """GitHub tracker backend backed by `gh` CLI (never interpolates untrusted text into a shell)."""

    backend_name = "github"

    def __init__(self, repo_root: Path, repo_slug: str | None = None) -> None:
        self.repo_root = repo_root
        self._repo_slug = repo_slug

    @staticmethod
    def gh_available() -> bool:
        return shutil.which("gh") is not None

    def _run_gh(self, args: list[str], *, input_text: str | None = None, check: bool = True) -> subprocess.CompletedProcess[str]:
        if not self.gh_available():
            raise TrackerError("gh CLI is not installed", status="no_auth")
        proc = subprocess.run(
            ["gh", *args],
            cwd=str(self.repo_root),
            input=input_text,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        if check and proc.returncode != 0:
            err = (proc.stderr or proc.stdout).strip()
            status = "api_error"
            low = err.lower()
            if "not logged" in low or "authentication" in low or "gh auth login" in low:
                status = "no_auth"
            elif "403" in low or "resource not accessible" in low or "upgrade to github pro" in low:
                status = "no_permission"
            raise TrackerError(f"gh {' '.join(args[:3])} failed: {err}", status=status)
        return proc

    def repo_slug(self) -> str:
        if self._repo_slug:
            return self._repo_slug
        proc = self._run_gh(["repo", "view", "--json", "nameWithOwner", "-q", ".nameWithOwner"])
        self._repo_slug = proc.stdout.strip()
        return self._repo_slug

    def check_access(self) -> AccessReport:
        details: dict[str, str] = {}
        if not self.gh_available():
            return AccessReport(
                backend="github",
                auth="no_auth",
                issues="no_auth",
                milestones="no_auth",
                prs="no_auth",
                actions="no_auth",
                branch_protection="no_auth",
                details={"gh": "gh CLI not found"},
            )
        auth_proc = self._run_gh(["auth", "status"], check=False)
        if auth_proc.returncode != 0:
            msg = (auth_proc.stderr or auth_proc.stdout).strip()
            return AccessReport(
                backend="github",
                auth="no_auth",
                issues="no_auth",
                milestones="no_auth",
                prs="no_auth",
                actions="no_auth",
                branch_protection="no_auth",
                details={"auth": msg},
            )
        details["auth"] = "authenticated"
        slug = self.repo_slug()

        def probe(endpoint: str) -> str:
            p = self._run_gh(["api", endpoint], check=False)
            if p.returncode == 0:
                return "ok"
            err = (p.stderr or p.stdout).strip()
            details[endpoint] = err[:200]
            low = err.lower()
            if "403" in low or "upgrade" in low or "404" in low:
                return "no_permission"
            return "api_error"

        return AccessReport(
            backend="github",
            auth="ok",
            issues=probe(f"repos/{slug}/issues?per_page=1"),
            milestones=probe(f"repos/{slug}/milestones?per_page=1"),
            prs=probe(f"repos/{slug}/pulls?per_page=1"),
            actions=probe(f"repos/{slug}/actions/workflows"),
            branch_protection=probe(f"repos/{slug}/branches/main/protection"),
            details=details,
        )

    def list_labels(self) -> list[dict[str, Any]]:
        slug = self.repo_slug()
        res = self._run_gh(["api", f"repos/{slug}/labels?per_page=100"])
        return json.loads(res.stdout)

    def ensure_label(self, name: str, color: str, description: str) -> dict[str, Any]:
        slug = self.repo_slug()
        existing = {lb["name"]: lb for lb in self.list_labels()}
        payload = json.dumps({"name": name, "color": color, "description": description})
        if name in existing:
            res = self._run_gh(
                ["api", "-X", "PATCH", f"repos/{slug}/labels/{name}", "--input", "-"],
                input_text=payload,
            )
            return json.loads(res.stdout)
        res = self._run_gh(["api", "-X", "POST", f"repos/{slug}/labels", "--input", "-"], input_text=payload)
        return json.loads(res.stdout)

    def list_milestones(self) -> list[dict[str, Any]]:
        slug = self.repo_slug()
        res = self._run_gh(["api", f"repos/{slug}/milestones?state=all&per_page=100"])
        return json.loads(res.stdout)

    def ensure_milestone(self, title: str, description: str = "") -> dict[str, Any]:
        slug = self.repo_slug()
        for ms in self.list_milestones():
            if ms["title"] == title:
                return ms
        payload = json.dumps({"title": title, "description": description})
        res = self._run_gh(["api", "-X", "POST", f"repos/{slug}/milestones", "--input", "-"], input_text=payload)
        return json.loads(res.stdout)

    def close_milestone(self, title: str) -> dict[str, Any]:
        slug = self.repo_slug()
        for ms in self.list_milestones():
            if ms["title"] == title:
                payload = json.dumps({"state": "closed"})
                res = self._run_gh(
                    ["api", "-X", "PATCH", f"repos/{slug}/milestones/{ms['number']}", "--input", "-"],
                    input_text=payload,
                )
                return json.loads(res.stdout)
        raise TrackerError(f"Milestone {title!r} not found")

    @staticmethod
    def _normalize_issue(raw: dict[str, Any]) -> dict[str, Any]:
        return {
            "number": raw["number"],
            "title": raw["title"],
            "body": raw.get("body") or "",
            "labels": sorted(lb["name"] if isinstance(lb, dict) else lb for lb in raw.get("labels", [])),
            "milestone": raw["milestone"]["title"] if isinstance(raw.get("milestone"), dict) else raw.get("milestone"),
            "state": raw["state"],
            "created_at": raw.get("created_at", ""),
            "updated_at": raw.get("updated_at", ""),
            "url": raw.get("html_url", ""),
        }

    def list_issues(self, state: str = "all") -> list[dict[str, Any]]:
        slug = self.repo_slug()
        res = self._run_gh(["api", f"repos/{slug}/issues?state={state}&per_page=100"])
        raw = json.loads(res.stdout)
        # Filter out PRs returned by GitHub issues endpoint
        return [self._normalize_issue(i) for i in raw if "pull_request" not in i]

    def get_issue(self, number: int) -> dict[str, Any]:
        slug = self.repo_slug()
        res = self._run_gh(["api", f"repos/{slug}/issues/{number}"])
        return self._normalize_issue(json.loads(res.stdout))

    def _milestone_number(self, title: str | None) -> int | None:
        if not title:
            return None
        for ms in self.list_milestones():
            if ms["title"] == title:
                return int(ms["number"])
        return None

    def create_issue(
        self,
        title: str,
        body: str,
        labels: list[str] | None = None,
        milestone: str | None = None,
    ) -> dict[str, Any]:
        slug = self.repo_slug()
        payload: dict[str, Any] = {"title": title, "body": body, "labels": labels or []}
        ms_num = self._milestone_number(milestone)
        if ms_num is not None:
            payload["milestone"] = ms_num
        res = self._run_gh(["api", "-X", "POST", f"repos/{slug}/issues", "--input", "-"], input_text=json.dumps(payload))
        return self._normalize_issue(json.loads(res.stdout))

    def update_issue(
        self,
        number: int,
        *,
        title: str | None = None,
        body: str | None = None,
        labels: list[str] | None = None,
        state: str | None = None,
        milestone: str | None = None,
    ) -> dict[str, Any]:
        slug = self.repo_slug()
        payload: dict[str, Any] = {}
        if title is not None:
            payload["title"] = title
        if body is not None:
            payload["body"] = body
        if labels is not None:
            payload["labels"] = sorted(set(labels))
        if state is not None:
            payload["state"] = state
        if milestone is not None:
            ms_num = self._milestone_number(milestone)
            if ms_num is not None:
                payload["milestone"] = ms_num
        res = self._run_gh(
            ["api", "-X", "PATCH", f"repos/{slug}/issues/{number}", "--input", "-"],
            input_text=json.dumps(payload),
        )
        return self._normalize_issue(json.loads(res.stdout))

    def add_comment(self, number: int, body: str) -> dict[str, Any]:
        slug = self.repo_slug()
        res = self._run_gh(
            ["api", "-X", "POST", f"repos/{slug}/issues/{number}/comments", "--input", "-"],
            input_text=json.dumps({"body": body}),
        )
        return json.loads(res.stdout)

    def list_prs(self, state: str = "all") -> list[dict[str, Any]]:
        slug = self.repo_slug()
        res = self._run_gh(["api", f"repos/{slug}/pulls?state={state}&per_page=100"])
        return [
            {
                "number": p["number"],
                "title": p["title"],
                "body": p.get("body") or "",
                "head": p["head"]["ref"],
                "base": p["base"]["ref"],
                "head_sha": p["head"]["sha"],
                "draft": bool(p.get("draft")),
                "state": "merged" if p.get("merged_at") else p["state"],
                "url": p.get("html_url", ""),
            }
            for p in json.loads(res.stdout)
        ]

    def get_pr(self, number: int) -> dict[str, Any]:
        slug = self.repo_slug()
        res = self._run_gh(["api", f"repos/{slug}/pulls/{number}"])
        p = json.loads(res.stdout)
        return {
            "number": p["number"],
            "title": p["title"],
            "body": p.get("body") or "",
            "head": p["head"]["ref"],
            "base": p["base"]["ref"],
            "head_sha": p["head"]["sha"],
            "draft": bool(p.get("draft")),
            "state": "merged" if p.get("merged_at") else p["state"],
            "url": p.get("html_url", ""),
        }

    def create_pr(
        self,
        title: str,
        body: str,
        head: str,
        base: str,
        *,
        draft: bool = False,
        head_sha: str | None = None,
    ) -> dict[str, Any]:
        slug = self.repo_slug()
        payload = {"title": title, "body": body, "head": head, "base": base, "draft": draft}
        res = self._run_gh(["api", "-X", "POST", f"repos/{slug}/pulls", "--input", "-"], input_text=json.dumps(payload))
        p = json.loads(res.stdout)
        return self.get_pr(int(p["number"]))

    def update_pr(
        self,
        number: int,
        *,
        body: str | None = None,
        draft: bool | None = None,
        state: str | None = None,
        head_sha: str | None = None,
    ) -> dict[str, Any]:
        slug = self.repo_slug()
        payload: dict[str, Any] = {}
        if body is not None:
            payload["body"] = body
        if state is not None:
            payload["state"] = state
        if payload:
            self._run_gh(
                ["api", "-X", "PATCH", f"repos/{slug}/pulls/{number}", "--input", "-"],
                input_text=json.dumps(payload),
            )
        return self.get_pr(number)

    def get_pr_check(self, number: int, head_sha: str) -> dict[str, Any]:
        slug = self.repo_slug()
        p = self._run_gh(["api", f"repos/{slug}/commits/{head_sha}/check-runs"], check=False)
        if p.returncode != 0:
            return {"status": "no_access", "head_sha": head_sha, "summary": (p.stderr or p.stdout).strip()}
        data = json.loads(p.stdout)
        runs = data.get("check_runs", [])
        if not runs:
            return {"status": "pending", "head_sha": head_sha, "summary": "No check runs yet"}
        if any(r.get("status") != "completed" for r in runs):
            return {"status": "pending", "head_sha": head_sha, "summary": "Checks in progress"}
        if all(r.get("conclusion") in ("success", "neutral", "skipped") for r in runs):
            return {"status": "pass", "head_sha": head_sha, "summary": f"{len(runs)} check runs passed"}
        return {"status": "fail", "head_sha": head_sha, "summary": "One or more check runs failed"}

    def list_releases(self) -> list[dict[str, Any]]:
        slug = self.repo_slug()
        res = self._run_gh(["api", f"repos/{slug}/releases?per_page=100"])
        return json.loads(res.stdout)

    def create_release(
        self,
        tag: str,
        name: str,
        notes: str,
        target_commitish: str,
    ) -> dict[str, Any]:
        slug = self.repo_slug()
        for rel in self.list_releases():
            if rel.get("tag_name") == tag:
                return rel
        payload = {
            "tag_name": tag,
            "name": name,
            "body": notes,
            "target_commitish": target_commitish,
        }
        res = self._run_gh(["api", "-X", "POST", f"repos/{slug}/releases", "--input", "-"], input_text=json.dumps(payload))
        return json.loads(res.stdout)

    def get_branch_protection(self, branch: str) -> dict[str, Any]:
        slug = self.repo_slug()
        p = self._run_gh(["api", f"repos/{slug}/branches/{branch}/protection"], check=False)
        if p.returncode == 0:
            return {"protected": True, "status": "ok", "details": "Server-side branch protection active"}
        err = (p.stderr or p.stdout).strip()
        return {"protected": False, "status": "no_permission", "details": err[:200]}
