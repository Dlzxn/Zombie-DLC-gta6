# Отчёт о приёмочных испытаниях · Этап 0 (`v0.0.1`)

- **Целевая версия:** `v0.0.1` (инфраструктура разработки, без игровых механик)
- **Дата прогона (UTC):** `2026-12-27`
- **Среда локального прогона:** Windows 11 · Python `3.13.14` (только стандартная библиотека) · Git `2.56.1.windows.2` · GitHub CLI `2.102.0`
- **Удалённый репозиторий:** `git@github.com:Dlzxn/Zombie-DLC-gta6.git` (SSH-доступ подтверждён; `gh` на этой машине не авторизован)
- **Ветка инфраструктуры:** `feat/inf-01-06-stage0-infra` (база: `develop` / `main` @ `a2afe9e`)
- **Настоящие теги / релизы:** **не создавались** (`main` не изменялся)

---

## 1. Статус готовности (честное разделение)

> [!IMPORTANT]
> **Инфраструктура полностью проверена локально и на имитации (10/10 тестов PASS), но НЕ считается полностью подтверждённой на сервере GitHub до прохождения удалённых шагов владельцем** (ТЗ §8, §9, §10.3), так как `gh` не авторизован в этой сессии.

| Слой проверки | Статус | Детали |
|---|---|---|
| Локальные команды (`doctor`, `bootstrap`, `check`) на Windows | **PASS** | Все проверки гигиены, шаблонов, CI-синтаксиса и 12 Python-файлов пройдены |
| 9 обязательных приёмочных испытаний + учебный прогон (временный bare Git remote + `MockTrackerBackend` + 2 реальных ОС-процесса) | **PASS (10/10)** | `python tools/project.py check --report-dir build/ci-report` (`63.47s`, `0` ошибок) |
| Изоляция реального репозитория (`main` не тронут, тегов и релизов нет) | **PASS** | Проверено через `git tag -l` и `git log` |
| GitHub Issues / Milestones / Pinned Summary (`tracker-sync`) | **NO_ACCESS (ожидает `gh auth login`)** | Требуется авторизация владельца в `gh` |
| Живой PR `feat/inf-01-06-stage0-infra -> develop` и GitHub Actions (`ubuntu-latest`, `windows-latest`) | **NOT_RUN (ожидает открытия PR)** | Workflow `.github/workflows/ci.yml` готов и провалидирован локально |
| Серверная защита веток `main` / `develop` (Branch Protection) | **NO_ACCESS (не проверялась)** | Требуется `gh auth login` и проверка тарифа/прав; пока действует только локальный гейт `integrate` (обходим прямым `git push`) |
| Запуск на macOS-раннере | **NOT_RUN (только инструкция)** | Код кроссплатформенный (stdlib + `pathlib` + LF), но на macOS физически не запускался |
| Игровые тесты мода | **SKIPPED (отдельная категория)** | На этапе 0.0.1 игровой код не добавлялся |

---

## 2. Таблица результатов 9 обязательных приёмочных испытаний (+ учебный прогон)

Команда воспроизведения:
```bash
python tools/project.py check --report-dir build/ci-report
```
(или отдельно `python -m unittest discover -s tests -v`)

| № | Сценарий (ТЗ §9) | Тест-кейс | Где проверено | Результат | Подтверждённый критерий |
|---|---|---|---|---|---|
| 1 | Дважды развернуть в чистой копии | `test_01_clean_clone_bootstrap_twice_idempotent` | Временный bare remote + чистый клон + mock | **PASS** | Повторный `bootstrap` и `tracker-sync` не создают дублей, не меняют отслеживаемые файлы, сохраняют правки карточек, 0 внешних зависимостей, 0 секретов |
| 2 | Два процесса одновременно запрашивают одну карточку | `test_02_two_process_concurrent_claim_race` | **2 независимых ОС-процесса** (`subprocess.Popen`) + bare remote + mock | **PASS** | Строго 1 победитель (`exit 0`), 1 понятный отказ (`exit 1`), 1 активная запись в `coordination`, 1 worktree/ветка (проигравший не создал worktree) |
| 3 | Конфликт общей области, затем независимые области | `test_03_scope_conflict_and_independent_parallel_worktrees` | Временный bare remote + mock | **PASS** | Конфликт общей области `tools` отклонён **до** редактирования и создания worktree; независимые `tools` и `docs` получили отдельные ветки и worktree |
| 4 | Прервать сессию после коммита, передать другой, заблокировать старую | `test_04_handoff_resume_and_stale_lease_rejection` | Временный bare remote + mock | **PASS** | `resume` нашёл точный SHA и `next_step`, создал новую ветку и новый `lease_id`; старый `lease_id` отклонён в `checkpoint` и `integrate` |
| 5 | Потеря связи между `coordination` и Issue -> `reconcile` | `test_05_partial_claim_network_drop_and_reconcile` | Временный bare remote + fault injection в mock | **PASS** | `claim` остановился с `partial_failure` без двойной выдачи; повторный `claim` отклонён; `reconcile` восстановил соответствие без удаления веток/файлов |
| 6 | Ошибочный PR -> фикс -> сдвиг базы `develop` -> обновление PR | `test_06_red_pr_stale_base_and_updated_pr_integration` | Временный bare remote + mock | **PASS** | Красный PR отклонён; устаревшая зелёная проверка после сдвига `develop` отклонена; обновлённый PR с зелёным CI интегрирован squash-коммитом |
| 7 | Блокирующая задача -> запрет кандидата -> снятие блокировки | `test_07_release_blocker_then_clean_candidate` | Временный bare remote + mock | **PASS** | `release --dry-run` сначала запретил выпуск по P0-блокеру, затем после снятия и интеграции собрал ровно одобренные задачи |
| 8 | Выпуск на временном remote, повторный запуск, откат | `test_08_release_rehearsal_idempotent_and_rollback` | Временный bare remote + mock | **PASS** | Создан 1 тег `v0.0.1`, повторный запуск идемпотентен (0 дублей), back-merge в `develop` выполнен, `rollback` восстановил исходное дерево без удаления истории и тега; реальный remote не затронут |
| 9 | Сводка после закрытия и повторного открытия задачи | `test_09_summary_accuracy_after_close_reopen_and_exclusions` | Временный bare remote + mock | **PASS** | Числа сходятся с трекером, карточка не учитывается дважды, `integrated` и `released` разделены, карточки `summary` и `test` исключены |
| 10 | Короткий путь на 2 учебных карточках (`test`, `test-sandbox`) | `test_10_two_training_cards_sandbox_walkthrough` | Временный bare remote + mock | **PASS** | 2 учебные карточки прошли `claim -> review -> integrate` параллельно, статистика реального milestone `v0.0.1` не затронута |

---

## 3. Недоступные разрешения и неподтверждённые возможности

1. **`gh` CLI не авторизован** (`You are not logged into any GitHub hosts`). Из-за этого не выполнены:
   - `python tools/project.py tracker-sync` на живом `Dlzxn/Zombie-DLC-gta6`;
   - создание живого PR `feat/inf-01-06-stage0-infra -> develop`;
   - живой прогон `.github/workflows/ci.yml` в GitHub Actions;
   - чтение/настройка серверной защиты веток `main` и `develop`.
2. **Политика защиты веток на тарифе GitHub:** после авторизации владельцу следует проверить `python tools/project.py doctor`. Если Branch Protection недоступен на текущем тарифе/правах, защиту продолжает проверять `python tools/project.py integrate` с явным предупреждением о возможности локального обхода прямым `git push`.
3. **Файл `GTA-VI-Zombie-Mod-Spec-v0.1.md` отсутствует в репозитории:** в `docs/NEXT_STAGE_DRAFTS.md` заведены только структура `R01–R14` и порядок зависимостей из ТЗ §10.4 без выдумывания продуктовых деталей.
4. **Проверка на macOS:** не выполнялась физически; для macOS предоставлены команды и кроссплатформенная реализация (`python3 tools/project.py ...`).
5. **Найденные существующие локальные файлы:** папка `.idea/` (PyCharm) была обнаружена как неотслеживаемая, сохранена нетронутой и добавлена в `.gitignore`.

---

## 4. Шаги владельца для завершения удалённой активации на GitHub

```bash
# 1. Авторизовать GitHub CLI
gh auth login

# 2. Проверить права доступа (Issues, PRs, Actions, Branch Protection)
python tools/project.py doctor

# 3. Идемпотентно создать метки, milestones, INF-01..INF-06 и закреплённую сводку
python tools/project.py tracker-sync

# 4. Открыть единый инфраструктурный PR: feat/inf-01-06-stage0-infra -> develop
gh pr create --base develop --head feat/inf-01-06-stage0-infra \
  --title "[INF-01..06] Stage 0 development infrastructure (v0.0.1)" \
  --body "Refs #1, Refs #2, Refs #3, Refs #4, Refs #5, Refs #6"

# 5. Дождаться зелёного CI (Verify ubuntu-latest & windows-latest) и закрепить Summary Issue в GitHub UI
```
