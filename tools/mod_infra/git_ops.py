"""Cross-platform Git operations and plumbing for atomic coordination branch updates."""

from __future__ import annotations

import os
import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import Sequence


class GitError(RuntimeError):
    """Raised when a Git command fails."""

    def __init__(self, args: Sequence[str], code: int, stdout: str, stderr: str) -> None:
        self.args_cmd = list(args)
        self.code = code
        self.stdout = stdout
        self.stderr = stderr
        msg = f"git {' '.join(args)} failed (exit {code}): {(stderr or stdout).strip()}"
        super().__init__(msg)


@dataclass
class GitResult:
    code: int
    stdout: str
    stderr: str


def run_git(
    args: Sequence[str],
    cwd: Path,
    *,
    check: bool = True,
    input_text: str | None = None,
    env: dict[str, str] | None = None,
) -> GitResult:
    full_env = os.environ.copy()
    full_env["GIT_TERMINAL_PROMPT"] = "0"
    full_env["LC_ALL"] = "C"
    if env:
        full_env.update(env)

    input_bytes = input_text.encode("utf-8") if input_text is not None else None
    proc = subprocess.run(
        ["git", *args],
        cwd=str(cwd),
        input=input_bytes,
        capture_output=True,
        env=full_env,
    )
    stdout = proc.stdout.decode("utf-8", errors="replace") if proc.stdout else ""
    stderr = proc.stderr.decode("utf-8", errors="replace") if proc.stderr else ""
    res = GitResult(proc.returncode, stdout, stderr)
    if check and res.code != 0:
        raise GitError(args, res.code, res.stdout, res.stderr)
    return res


def find_repo_root(start: Path | None = None) -> Path:
    base = (start or Path.cwd()).resolve()
    res = run_git(["rev-parse", "--show-toplevel"], cwd=base)
    return Path(res.stdout.strip()).resolve()


def current_branch(repo: Path) -> str:
    res = run_git(["rev-parse", "--abbrev-ref", "HEAD"], cwd=repo)
    return res.stdout.strip()


def head_sha(repo: Path, ref: str = "HEAD") -> str:
    res = run_git(["rev-parse", ref], cwd=repo)
    return res.stdout.strip()


def tree_sha(repo: Path, ref: str = "HEAD") -> str:
    res = run_git(["rev-parse", f"{ref}^{{tree}}"], cwd=repo)
    return res.stdout.strip()


def remote_url(repo: Path, remote: str = "origin") -> str | None:
    res = run_git(["remote", "get-url", remote], cwd=repo, check=False)
    if res.code != 0:
        return None
    return res.stdout.strip() or None


def list_tracked_files(repo: Path) -> list[str]:
    res = run_git(["ls-files"], cwd=repo)
    return [line.strip() for line in res.stdout.splitlines() if line.strip()]


def ref_exists(repo: Path, ref: str) -> bool:
    res = run_git(["show-ref", "--verify", "--quiet", ref], cwd=repo, check=False)
    return res.code == 0


def remote_has_branch(repo: Path, remote: str, branch: str) -> bool:
    res = run_git(["ls-remote", "--heads", remote, branch], cwd=repo, check=False)
    return res.code == 0 and bool(res.stdout.strip())


def fetch_ref(repo: Path, remote: str, refspec: str) -> GitResult:
    return run_git(["fetch", "--quiet", remote, refspec], cwd=repo, check=False)


def is_ancestor(repo: Path, ancestor: str, descendant: str) -> bool:
    res = run_git(["merge-base", "--is-ancestor", ancestor, descendant], cwd=repo, check=False)
    return res.code == 0


def changed_files_between(repo: Path, base_ref: str, head_ref: str = "HEAD") -> list[str]:
    res = run_git(["diff", "--name-only", f"{base_ref}...{head_ref}"], cwd=repo, check=False)
    if res.code != 0:
        return []
    return [line.strip() for line in res.stdout.splitlines() if line.strip()]


def working_tree_changed_files(repo: Path) -> list[str]:
    res = run_git(["status", "--porcelain"], cwd=repo)
    files: list[str] = []
    for line in res.stdout.splitlines():
        if len(line) >= 4:
            path_part = line[3:].strip()
            if " -> " in path_part:
                path_part = path_part.split(" -> ", 1)[1].strip()
            files.append(path_part.replace("\\", "/"))
    return files


def read_blob_from_commit(repo: Path, commit_or_ref: str, path: str) -> str | None:
    res = run_git(["show", f"{commit_or_ref}:{path}"], cwd=repo, check=False)
    if res.code != 0:
        return None
    return res.stdout


def create_tree_commit(
    repo: Path,
    files: dict[str, str],
    message: str,
    parent_sha: str | None = None,
    author_name: str | None = None,
    author_email: str | None = None,
) -> str:
    """Create a Git commit from an in-memory file map without touching index or worktree."""
    tree_lines: list[str] = []
    for filename in sorted(files.keys()):
        content = files[filename]
        blob_res = run_git(["hash-object", "-w", "--stdin"], cwd=repo, input_text=content)
        blob_sha = blob_res.stdout.strip()
        tree_lines.append(f"100644 blob {blob_sha}\t{filename}")

    mktree_res = run_git(["mktree"], cwd=repo, input_text="\n".join(tree_lines) + "\n")
    new_tree_sha = mktree_res.stdout.strip()

    commit_args = ["commit-tree", new_tree_sha]
    if parent_sha:
        commit_args.extend(["-p", parent_sha])
    commit_args.extend(["-m", message])

    env: dict[str, str] = {}
    if author_name:
        env["GIT_AUTHOR_NAME"] = author_name
        env["GIT_COMMITTER_NAME"] = author_name
    if author_email:
        env["GIT_AUTHOR_EMAIL"] = author_email
        env["GIT_COMMITTER_EMAIL"] = author_email

    commit_res = run_git(commit_args, cwd=repo, env=env or None)
    return commit_res.stdout.strip()


def update_local_ref(repo: Path, ref: str, new_sha: str, old_sha: str | None = None) -> GitResult:
    args = ["update-ref", ref, new_sha]
    if old_sha is not None:
        args.append(old_sha)
    return run_git(args, cwd=repo, check=False)


def push_commit_atomic(repo: Path, remote: str, commit_sha: str, remote_branch: str) -> GitResult:
    """Push commit to remote branch WITHOUT --force so races fail atomically."""
    return run_git(
        ["push", remote, f"{commit_sha}:refs/heads/{remote_branch}"],
        cwd=repo,
        check=False,
    )


def create_worktree(repo: Path, branch: str, base_ref: str, worktree_path: Path) -> Path:
    worktree_path.parent.mkdir(parents=True, exist_ok=True)
    if ref_exists(repo, f"refs/heads/{branch}"):
        run_git(["worktree", "add", str(worktree_path), branch], cwd=repo)
    else:
        run_git(["worktree", "add", "-b", branch, str(worktree_path), base_ref], cwd=repo)
    return worktree_path.resolve()


def list_worktrees(repo: Path) -> list[dict[str, str]]:
    res = run_git(["worktree", "list", "--porcelain"], cwd=repo, check=False)
    if res.code != 0:
        return []
    entries: list[dict[str, str]] = []
    current: dict[str, str] = {}
    for line in res.stdout.splitlines():
        if not line.strip():
            if current:
                entries.append(current)
                current = {}
            continue
        if " " in line:
            k, v = line.split(" ", 1)
            current[k] = v
        else:
            current[line] = "true"
    if current:
        entries.append(current)
    return entries


def check_merge_conflicts(repo: Path, base_ref: str, head_ref: str) -> tuple[bool, str]:
    """Return (has_conflicts, details) without mutating working tree."""
    res = run_git(["merge-tree", "--write-tree", base_ref, head_ref], cwd=repo, check=False)
    if res.code == 0:
        return False, "clean"
    if res.code == 1:
        return True, (res.stdout + "\n" + res.stderr).strip()
    # Fallback for older git without --write-tree
    mb = run_git(["merge-base", base_ref, head_ref], cwd=repo, check=False)
    if mb.code != 0:
        return True, "no common ancestor"
    legacy = run_git(["merge-tree", mb.stdout.strip(), base_ref, head_ref], cwd=repo, check=False)
    has_conf = "changed in both" in legacy.stdout or "<<<<<<<" in legacy.stdout
    return has_conf, legacy.stdout[:400]
