"""Idempotent tracker initialization from `tools/tracker_schema.json`."""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

from .github_backend import TrackerBackend


def _task_marker(task_id: str) -> str:
    return f"<!-- task-id: {task_id} -->"


def _render_seed_body(item: dict[str, Any], task_num_map: dict[str, int]) -> str:
    dep_ids = item.get("dependencies") or []
    if dep_ids:
        dep_parts = [f"#{task_num_map[d]} ({d})" if d in task_num_map else d for d in dep_ids]
        dep_line = ", ".join(dep_parts)
    else:
        dep_line = "Нет"

    scopes = ", ".join(item.get("scopes", []))
    return (
        f"{_task_marker(item['task_id'])}\n\n"
        f"### Цель\n{item['goal']}\n\n"
        f"### Приоритет и версия\n- Приоритет: `{item['priority']}`\n- Версия (Milestone): `{item['milestone']}`\n\n"
        f"### Границы\n- Разрешённые области (`scopes`): `{scopes}`\n"
        f"- Запрещено: игровые механики, правка `main` напрямую, добавление игровых файлов/секретов\n\n"
        f"### Зависимости\n{dep_line}\n\n"
        f"### Приёмка\n{item['acceptance']}\n"
        f"- Ручная проверка в игре: не требуется (этап инфраструктуры 0.0.1)\n\n"
        f"### Исполнитель\n- Session ID: —\n- Lease ID: —\n- Branch: —\n- Published SHA: —\n- PR: —\n\n"
        f"### Передача\n- Updated (UTC): —\n- Готово: —\n- Проверки: —\n- Осталось: —\n- Следующий шаг: —\n"
    )


def sync_tracker(
    backend: TrackerBackend,
    schema_path: Path,
    *,
    create_seed_issues: bool = True,
) -> dict[str, Any]:
    """Idempotently sync labels, milestones, seed issues, and pinned summary issue."""
    schema = json.loads(schema_path.read_text(encoding="utf-8"))

    labels_synced = 0
    for group in ("status_labels", "auxiliary_labels"):
        for lb in schema.get(group, []):
            backend.ensure_label(lb["name"], lb["color"], lb["description"])
            labels_synced += 1

    milestones_synced = 0
    for ms in schema.get("milestones", []):
        backend.ensure_milestone(ms["title"], ms.get("description", ""))
        milestones_synced += 1

    existing_issues = backend.list_issues(state="all")
    by_task_id: dict[str, dict[str, Any]] = {}
    summary_issue: dict[str, Any] | None = None
    summary_marker = schema["summary_issue"]["marker"]

    for issue in existing_issues:
        body = issue.get("body") or ""
        if summary_marker in body:
            summary_issue = issue
        m = re.search(r"<!--\s*task-id:\s*([A-Za-z0-9_-]+)\s*-->", body)
        if m:
            by_task_id[m.group(1)] = issue

    created_seed: list[int] = []
    preserved_seed: list[int] = []
    task_num_map = {tid: iss["number"] for tid, iss in by_task_id.items()}

    if create_seed_issues:
        for item in schema.get("seed_issues", []):
            tid = item["task_id"]
            if tid in by_task_id:
                preserved_seed.append(by_task_id[tid]["number"])
                continue
            body = _render_seed_body(item, task_num_map)
            labels = sorted(set(item.get("labels", []) + [item["status"]]))
            created = backend.create_issue(
                title=item["title"],
                body=body,
                labels=labels,
                milestone=item["milestone"],
            )
            by_task_id[tid] = created
            task_num_map[tid] = created["number"]
            created_seed.append(created["number"])

    if summary_issue is None:
        s_cfg = schema["summary_issue"]
        summary_issue = backend.create_issue(
            title=s_cfg["title"],
            body=f"{summary_marker}\n\n_Инициализировано автоматически. Обновите командой `python tools/project.py summary`._\n",
            labels=s_cfg.get("labels", ["summary"]),
            milestone=None,
        )

    return {
        "status": "synced",
        "labels_synced": labels_synced,
        "milestones_synced": milestones_synced,
        "seed_created": created_seed,
        "seed_preserved": preserved_seed,
        "summary_issue_number": summary_issue["number"],
    }
