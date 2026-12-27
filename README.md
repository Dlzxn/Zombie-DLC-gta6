# Zombie-DLC-gta6

Инфраструктура разработки и мультиагентной координации для проекта зомби-мода GTA VI (**Этап 0 · v0.0.1**).

- **Единый регламент для всех агентов:** [AGENTS.md](./AGENTS.md) (в [GEMINI.md](./GEMINI.md) — короткий указатель)
- **Трекер и закреплённая сводка:** [GitHub Issues (`summary`)](https://github.com/Dlzxn/Zombie-DLC-gta6/issues?q=is%3Aissue+label%3Asummary) · [Milestones](https://github.com/Dlzxn/Zombie-DLC-gta6/milestones) · [Pull Requests](https://github.com/Dlzxn/Zombie-DLC-gta6/pulls) · [Actions CI](https://github.com/Dlzxn/Zombie-DLC-gta6/actions)
- **Выпуск, откат и восстановление:** [docs/RELEASE_AND_RECOVERY.md](./docs/RELEASE_AND_RECOVERY.md)
- **Отчёт о 9 приёмочных испытаниях:** [docs/STAGE_0_ACCEPTANCE_REPORT.md](./docs/STAGE_0_ACCEPTANCE_REPORT.md)
- **Черновики следующего этапа (`R01–R14`):** [docs/NEXT_STAGE_DRAFTS.md](./docs/NEXT_STAGE_DRAFTS.md)
- **Локальный шаблон замера бюджета:** [docs/QUOTA_LOG_TEMPLATE.md](./docs/QUOTA_LOG_TEMPLATE.md)

---

## Быстрый старт из чистой копии

Требования: **Python 3.10+** (только стандартная библиотека, без внешних пакетов), **Git**, **GitHub CLI (`gh`)** для работы с живым GitHub-трекером.

### Windows (PowerShell)
```powershell
git clone git@github.com:Dlzxn/Zombie-DLC-gta6.git
cd Zombie-DLC-gta6
python tools/project.py doctor
python tools/project.py bootstrap
python tools/project.py check
```

### macOS / Linux (bash/zsh)
```bash
git clone git@github.com:Dlzxn/Zombie-DLC-gta6.git
cd Zombie-DLC-gta6
python3 tools/project.py doctor
python3 tools/project.py bootstrap
python3 tools/project.py check
```

### Первичная активация GitHub-трекера (выполняется владельцем после `gh auth login`)
```bash
gh auth login
python tools/project.py doctor
python tools/project.py tracker-sync
python tools/project.py summary --milestone v0.0.1
```

---

## Основные команды (`python tools/project.py`)

| Команда | Назначение | Пример |
|---|---|---|
| `doctor` | Проверить версии, гигиену, доступ к GitHub | `python tools/project.py doctor` |
| `bootstrap` | Подготовить локальные игнорируемые папки (идемпотентно) | `python tools/project.py bootstrap` |
| `tracker-sync` | Идемпотентно создать метки, milestones, INF-01..06 и сводку | `python tools/project.py tracker-sync` |
| `status` / `next` | Показать статус версии и следующую свободную задачу | `python tools/project.py status --milestone v0.0.1` |
| `claim` | Атомарно занять задачу в `coordination` и создать worktree | `python tools/project.py claim --issue 1 --scopes tools --session ide-a` |
| `checkpoint` | Проверить lease/scopes, запушить и продлить на 90 мин | `python tools/project.py checkpoint --issue 1 --session ide-a --lease <ID> --worktree <DIR>` |
| `handoff` | Оставить короткую передачу и обновить черновик PR | `python tools/project.py handoff --issue 1 --session ide-a --lease <ID> --worktree <DIR> --done "..." --remaining "..." --next-step "..."` |
| `resume` | Продолжить переданную/зависшую задачу на новой ветке | `python tools/project.py resume --issue 1 --session ide-b` |
| `block` | Зафиксировать блокировку, владельца и освобождаемые scopes | `python tools/project.py block --issue 1 --reason "..." --owner owner --next-action "..."` |
| `reconcile` | Сверить `coordination` и Issues после сбоя без удаления веток | `python tools/project.py reconcile` |
| `check` | Запустить единые проверки (гигиена, шаблоны, синтаксис, тесты) | `python tools/project.py check --report-dir build/report` |
| `review` | Запустить проверки, запушить ветку и открыть PR с `Refs #N` | `python tools/project.py review --issue 1 --session ide-a --lease <ID> --worktree <DIR>` |
| `integrate` | Проверить lease, SHA, базу, конфликты, CI и влить squash в `develop` | `python tools/project.py integrate --pr 1` |
| `release --dry-run` | Собрать состав релиза и блокировки без тега и правки `main` | `python tools/project.py release --version v0.0.1 --dry-run` |
| `summary` | Пересчитать и обновить закреплённую сводную Issue | `python tools/project.py summary --milestone v0.0.1` |

Для офлайн-проверок и CI все команды принимают `--mock-tracker <path/to/mock.json>` и `--remote <remote_name>`.

---

## Модель веток

- `main` — стабильные принятые релизы и `hotfix/*` только через PR.
- `develop` — ветка интеграции принятых задач (squash-merge через `integrate`).
- `feat/<N>-<slug>`, `fix/<N>-<slug>` — одна задача = одна ветка и отдельный Git worktree (`.worktrees/`).
- `release/<X.Y.Z>` — подготовка релиза от выбранного коммита `develop`.
- `hotfix/<X.Y.Z>` — срочное исправление от `main` с обратным слиянием в `develop`.
- `coordination` — служебная orphan-ветка реестра назначений (`leases.json`), не вливается в код и не запускает CI.
