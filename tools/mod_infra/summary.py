"""Deterministic project progress summary engine and pinned summary issue updater."""

from __future__ import annotations

import re
from typing import Any

from . import EXCLUDED_FROM_STATS_LABELS, STATUS_LABELS
from .coordination import CoordinationStore
from .github_backend import TrackerBackend, utc_now_iso

SUMMARY_MARKER = "<!-- summary-issue -->"


def _issue_status(issue: dict[str, Any]) -> str:
    for lb in issue.get("labels", []):
        if lb in STATUS_LABELS:
            return lb
    return "backlog"


def _extract_blocker_details(issue: dict[str, Any], lease: dict[str, Any] | None) -> tuple[str, str]:
    if lease and lease.get("blocker"):
        blk = lease["blocker"]
        return str(blk.get("owner", "не указан")), str(blk.get("next_action", "уточнить в карточке"))
    body = issue.get("body") or ""
    owner_m = re.search(r"Владелец блокировки:\s*(.+)", body)
    next_m = re.search(r"Следующее действие:\s*(.+)", body)
    owner = owner_m.group(1).strip() if owner_m else "не указан"
    nxt = next_m.group(1).strip() if next_m else "уточнить в карточке"
    return owner, nxt


def compute_version_stats(
    issues: list[dict[str, Any]],
    *,
    milestone: str | None = None,
    leases: dict[str, dict[str, Any]] | None = None,
) -> dict[str, Any]:
    """Compute exact deduplicated counts, excluding `summary` and `test` issues."""
    leases = leases or {}
    seen: set[int] = set()
    counts = {
        "total": 0,
        "integrated_total": 0,  # integrated + released (entered develop)
        "released": 0,          # subset confirmed in a release
        "integrated_unreleased": 0,
        "review": 0,
        "in_progress": 0,
        "blocked": 0,
        "ready": 0,
        "backlog": 0,
        "needs_playtest": 0,
    }
    blockers: list[dict[str, Any]] = []
    included_numbers: list[int] = []

    for issue in issues:
        num = int(issue["number"])
        if num in seen:
            continue
        seen.add(num)

        labels = set(issue.get("labels", []))
        if labels.intersection(EXCLUDED_FROM_STATS_LABELS):
            continue
        if milestone is not None and issue.get("milestone") != milestone:
            continue

        included_numbers.append(num)
        counts["total"] += 1
        st = _issue_status(issue)
        if "needs-playtest" in labels:
            counts["needs_playtest"] += 1

        if st == "released":
            counts["integrated_total"] += 1
            counts["released"] += 1
        elif st == "integrated":
            counts["integrated_total"] += 1
            counts["integrated_unreleased"] += 1
        elif st == "review":
            counts["review"] += 1
        elif st == "in-progress":
            counts["in_progress"] += 1
        elif st == "blocked":
            counts["blocked"] += 1
            owner, nxt = _extract_blocker_details(issue, leases.get(str(num)))
            blockers.append(
                {
                    "issue": num,
                    "title": issue["title"],
                    "owner": owner,
                    "next_action": nxt,
                }
            )
        elif st == "ready":
            counts["ready"] += 1
        else:
            counts["backlog"] += 1

    return {
        "milestone": milestone or "ALL",
        "counts": counts,
        "blockers": blockers,
        "issue_numbers": sorted(included_numbers),
    }


def render_summary_markdown(
    *,
    milestone: str,
    stats: dict[str, Any],
    leases: dict[str, dict[str, Any]],
    prs: list[dict[str, Any]],
    repo_url: str = "https://github.com/Dlzxn/Zombie-DLC-gta6",
    last_artifact: str = "Stage 0 CI verification report (no gameplay build yet)",
) -> str:
    c = stats["counts"]
    open_prs = [p for p in prs if p.get("state") == "open"]

    lines = [
        SUMMARY_MARKER,
        f"# Статус проекта — целевая версия `{milestone}`",
        "",
        f"_Обновлено (UTC): `{utc_now_iso()}` · Автоматическая сводка (коммиты и строки кода прогрессом не считаются; карточки `summary` и `test` исключены)._",
        "",
        "## Прогресс по версии",
        "",
        f"- **Всего задач в `{milestone}`:** {c['total']}",
        f"- **Вошли в разработку (`integrated` + `released`):** {c['integrated_total']} из {c['total']} (из них **выпущено (`released`)**: {c['released']}, ожидают релиза: {c['integrated_unreleased']})",
        f"- **На проверке (`review`):** {c['review']}",
        f"- **В работе (`in-progress`):** {c['in_progress']}",
        f"- **Заблокировано (`blocked`):** {c['blocked']}",
        f"- **Свободно к взятию (`ready`):** {c['ready']}",
        f"- **Обсуждается (`backlog`):** {c['backlog']}",
        f"- **Ожидают игровой приёмки (`needs-playtest`):** {c['needs_playtest']}",
        "",
        "## Активные назначения (`coordination`)",
        "",
    ]
    if leases:
        lines.append("| Issue | Session | Lease | Статус | Scopes | Ветка | SHA | Истекает (UTC) |")
        lines.append("|---|---|---|---|---|---|---|---|")
        for key in sorted(leases.keys(), key=lambda x: int(x)):
            l = leases[key]
            sha_short = (l.get("head_sha") or "")[:8] or "—"
            lines.append(
                f"| #{l['issue']} | `{l['session_id']}` | `{l['lease_id']}` | `{l['status']}` | "
                f"`{', '.join(l.get('scopes', []))}` | `{l['branch']}` | `{sha_short}` | `{l['expires_at']}` |"
            )
    else:
        lines.append("_Активных назначений нет._")

    lines.extend(["", "## Блокировки", ""])
    if stats["blockers"]:
        lines.append("| Issue | Задача | Владелец блокировки | Следующее действие |")
        lines.append("|---|---|---|---|")
        for b in stats["blockers"]:
            lines.append(f"| #{b['issue']} | {b['title']} | {b['owner']} | {b['next_action']} |")
    else:
        lines.append("_Активных блокировок нет._")

    lines.extend(["", "## Открытые PR", ""])
    if open_prs:
        for pr in open_prs:
            draft_tag = " [DRAFT]" if pr.get("draft") else ""
            lines.append(
                f"- PR #{pr['number']}{draft_tag}: **{pr['title']}** (`{pr['head']}` → `{pr['base']}`, SHA `{(pr.get('head_sha') or '')[:8]}`)"
            )
    else:
        lines.append("_Открытых PR нет._")

    lines.extend(
        [
            "",
            "## Быстрые ссылки",
            "",
            f"- Milestone `{milestone}`: {repo_url}/milestones",
            f"- Pull Requests: {repo_url}/pulls",
            f"- GitHub Actions CI: {repo_url}/actions",
            f"- Последний проверенный артефакт: {last_artifact}",
            "",
        ]
    )
    return "\n".join(lines)


def update_summary_issue(
    backend: TrackerBackend,
    store: CoordinationStore | None,
    *,
    milestone: str = "v0.0.1",
    repo_url: str = "https://github.com/Dlzxn/Zombie-DLC-gta6",
    last_artifact: str = "Stage 0 CI verification report (no gameplay build yet)",
) -> dict[str, Any]:
    """Recompute summary from tracker + coordination and update the single pinned summary Issue in-place."""
    issues = backend.list_issues(state="all")
    prs = backend.list_prs(state="all")
    leases: dict[str, dict[str, Any]] = {}
    if store is not None:
        try:
            _, reg, _ = store.read_registry()
            leases = reg.get("leases", {})
        except Exception:
            leases = {}

    stats = compute_version_stats(issues, milestone=milestone, leases=leases)
    body = render_summary_markdown(
        milestone=milestone,
        stats=stats,
        leases=leases,
        prs=prs,
        repo_url=repo_url,
        last_artifact=last_artifact,
    )

    summary_issue = None
    for iss in issues:
        if SUMMARY_MARKER in (iss.get("body") or ""):
            summary_issue = iss
            break

    if summary_issue is None:
        summary_issue = backend.create_issue(
            title="[SUMMARY] Статус проекта и версий Zombie-DLC-gta6",
            body=body,
            labels=["summary"],
            milestone=None,
        )
    else:
        summary_issue = backend.update_issue(
            summary_issue["number"],
            body=body,
            labels=sorted(set(summary_issue.get("labels", [])) | {"summary"}),
        )

    return {
        "summary_issue_number": summary_issue["number"],
        "stats": stats,
        "markdown": body,
    }
