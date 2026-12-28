# ТЗ на Глобальное Беспощадное Код-Ревью #01 (Чекпоинт `v0.1.5`)
# Роль агента: Principal C++ / RAGE Engine / Systems Security & Concurrency Auditor

## ЖЁСТКИЕ ПРАВИЛА РАБОТЫ РЕВЬЮЕРА
- **Репозиторий (ТОЛЬКО ЧТЕНИЕ, ничего не править!):** `C:\Users\Gigabyte\PycharmProjects\Zombie-DLC-gta6` (активная ветка `feat/zm-01-06-v0-0-2-foundation`).
- **Целевой бинарник игры (только чтение, для сверки RVA/ABI/локов):** `C:\Games\by Decepticon\Gta6\Game\game_scarlett_master.exe` (`ImageBase = 0x140000000`).
- **Профиль нативов 1.0.2.1:** `C:\Users\Gigabyte\AppData\Local\VODKA\profiles\natives.1.0.2.1.json`.
- **Исходники хоста VISE 1.1.0 (для сверки ABI, потоков и контрактов колбэков):** `C:\Users\Gigabyte\.gemini\antigravity\brain\3d39fa55-1da8-4e16-ab75-9ccd9fcad3bb\scratch\vise-v1.1.0`.
- **Реальные логи последних запусков и вылетов:**
  - `C:\Users\Gigabyte\AppData\Local\VODKA\vise.log`
  - `C:\Users\Gigabyte\AppData\Local\ZombieMode\Logs\vise_adapter.log`
  - `C:\Users\Gigabyte\AppData\Roaming\app.skuza.vodka\logs\launcher.log`
- **Куда сохранить итоговый отчёт:** `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\review-01-global-code-audit.md`.
- **Запреты:** НЕ запускать игру, НЕ менять код репозитория, НЕ трогать VODKA и сохранения. Твоя задача — **прочесть КАЖДЫЙ файл и КАЖДЫЙ уголок кодовой базы, разнести её в пух и прах с инженерной строгостью и выдать максимально конкретный список реальных багов, крашей, зависаний, гонок потоков, утечек и архитектурных недоработок**.
- **Правило доказательности:** каждый найденный баг ОБЯЗАН содержать:
  1. Уровень критичности: `P0 (Crash / Deadlock / Save Corruption)`, `P1 (Freeze / Broken Feature / Race Condition)`, `P2 (Memory Leak / Perf Hitch / UX Defect)`, `P3 (Code Quality / Edge Case)`.
  2. Точный файл и номера строк (`file.cpp:L123-L145`).
  3. Пошаговый механизм воспроизведения / сценарий отказа (почему именно ломается!).
  4. Конкретное доказательство (по коду C++, контракту VISE или дизассемблеру 1.0.2.1).
  5. Точное рекомендуемое исправление.
  **Не выдумывай проблемы и не лей воду!** Лучше 25 железно доказанных багов, чем 50 общих советов.

---

## ПОДРОБНОЕ ОПИСАНИЕ ВСЕХ ТЕХНИЧЕСКИХ РЕШЕНИЙ (ЧТО И ЗАЧЕМ МЫ СДЕЛАЛИ)

Ниже я подробно расписываю всю нашу архитектуру и каждое техническое решение на этапе `v0.1.5`, чтобы ты мог проверить **каждую гипотезу на прочность** и найти все скрытые дыры.

### 1. Общая архитектура (ADR-001)
Мы разделили мод на 2 слоя:
- **Платформонезависимое C++17 ядро (`native/zombiemode/include/` + `native/zombiemode/src/`):**
  - `zm_save_engine.hpp/.cpp` — изолированные сохранения в `%LOCALAPPDATA%\ZombieMode\Saves\<profile_id>\slot{1,2}\world.zmsave` + `.bak` + `profile_index.zmidx`. Использует атомарную запись (`tmp` → `MoveFileExW` с `MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH`), CRC32/контрольную сумму и парсер `key=value` с оружием обоих героев (`weapons`), заражением и аптечками.
  - `zm_menu_fsm.hpp/.cpp` — конечный автомат состояний меню (`MainMenu`, `ProfileRequired`, `ZombieSubmenu`, `NewGameSlotSelect`, `LoadSlotSelect`, `OverwriteConfirm`, `BackupRecoveryConfirm`, `Loading`, `InWorld`, `PauseMenu`, `DeathPrompt`, `BlockedSafety`). Реализует fail-closed защиту: если условия A/B/C или `SaveGuard` не подтверждены — вход блокируется.
  - `zm_zombie_engine.hpp/.cpp` — чистая логика 80/20 городского заражения, 4 классов зомби (`Shambler`, `Fast`, `Sprinter`, `Heavy` с правилом 2 хэдшотов), 3–6 укусов до падения мирного NPC, поедания трупов ближайшими зомби, таймера превращения 5–120с, зелёной шкалы укусов героя (`0–100%`), аптечек и шума (`emit_noise`).
  - `tests/zm_tests.cpp` — 6 автономных юнит-тестов ядра (`zm_tests.exe`).
  - **Проверь:** нет ли нарушений ADR-001 (утечек `<windows.h>` или VISE-типов в ядро!), багов сериализации/десериализации (например спецсимволы, переполнения, `locale`, потеря данных при перезаписи слота, гонка `profile_index.zmidx`), логических дыр в FSM!

### 2. Точка входа, BootGate и Direct2D Кинематограф (`vise_plugin_main.cpp`, `zm_boot_cinema.cpp`, `zm_vise_adapter.cpp`)
- **Как решено:**
  - В `vise_plugin_start_early` (до старта игры) перехватываются 3 адреса игры: `AutoloadTask::Update` (`0x0289E250`), `SlotSelect` (`0x0289CE60`) и `CreateScrThread` (`0x0002F4F0`).
  - Когда игра доходит до `AutoloadTask::Update`, хук удерживает загрузку кампании (`return 0`) и поднимает на отдельном потоке полноэкранное topmost-окно Win32 с **Direct2D + DirectWrite + WIC** (`zm_boot_cinema.cpp`), рисующее split-screen выбор режима (Слева — Сюжет, Справа — Зомби-DLC с удержанием клавиши/мыши/геймпада).
  - При выборе Зомби-DLC:
    - Включаются 3 защиты (`g_save_guard_armed`, `g_fade_guard_armed`, `g_block_story_threads`);
    - Автоматически выбирается последний исправный слот профиля (или `.bak`, или Новая игра Слот 1);
    - Окно `BootCinema` переключается в режим слайд-шоу загрузки с Ken Burns анимацией, затем после `world_ready` показывает **2.2с чистый чёрный settle-экран** (включая `WS_EX_LAYERED` только на финальном `0.95с` альфа-фейде!).
- **Что копать максимально жёстко:**
  - **Безопасность хуков `e250`/`ce60`/`f4f0`:** нет ли гонок при записи `g_boot_profile_hint` / `g_boot_saves_root` (std::string/path без мьютекса?), утечек COM/Direct2D/WIC/HWND ресурсов, зависаний при Alt+Tab, потере фокуса, смене разрешения, закрытии игры во время BootCinema или повторном входе!
  - **Изоляция `g_block_story_threads`:** не пропускает ли он какие-то сюжетные скрипты или наоборот не ломает ли нужные системные скрипты (например скрипты паузы, сохранения, кровати, дверей)?

### 3. SaveGuard и Зависание при Сохранении (ГЛАВНЫЙ ПРИОРИТЕТ РЕВЬЮ!)
- **Как решено:**
  - Установлены 3 detours: `hook_plm_save_` (`detour_plm_queue_savegame_op`), `hook_script_save_` (`detour_request_script_save`) и `hook_lowlevel_save_writer_` (`detour_lowlevel_save_writer`).
  - Пользователь пожаловался: **«при сохранении просто зависает картинка»**!
  - В `vise_adapter.log` последней строкой было `Leonida POI GPS route set`, после чего игра 35 секунд стояла на статичной картинке (`4858 draws/frame`, `script ticks` остановились).
- **Что копать максимально жёстко:**
  1. **Проверь ОБА пути сохранения:**
     - Что происходит, если игрок жмёт ванильное сохранение GTA VI (`Esc → Игра → Сохранить` или кровать в доме Джейсона), когда наши `SaveGuard` detours возвращают `*ctx->result = 1` / `return 0`? Зависает ли скрипт игры навсегда в ожидании `IS_SAVE_IN_PROGRESS == false` или callback'а завершения XGameSave?! Проверь дизассемблер `0x0451...` / `plm_save` / `lowlevel_writer`!
     - Что происходит при сохранении через наше меню **`[F6]` → «Быстрое сохранение» / «Сохранить в Слот 1/2»** и через **нативную паузу GTA VI (`Esc → Зомби-режим`)** и через **сон `[N]`**? Проверь каждый переход `fsm_`, `overlay_open_`, `pause_page_owned_`, `deferred_pause_action_`, `on_key`, `on_pause_select`, `on_pause_command`, `on_tick`, `on_hud` на **дедлоки, вечное удержание `pause_page_owned_`, блокировку ввода, зависание DX12/Streamline/DLSS-G (особенно `create_canvas`/`update_canvas` из `on_hud`!) или зависание `capture_live_world_state()`!**
  2. **Проверь `dpa == 1/2/11/12/21/22/31/32` в `process_ui_inputs()`:**
     - Что будет, если нажать «Сохранить в Слот 1», когда активен Слот 2 — меняется ли `active_slot_` и `active_world_id_`? Не перетирает ли `world_id` чужой слот?
     - Что будет, если нажать «Загрузить Слот 1» или «Новая игра Слот 1» из `[F6]` — корректно ли сбрасываются зомби, напарник, PTFX, машины, GPS, таймеры, `curtain_alpha_` и загружается ли мир БЕЗ чёрного экрана и БЕЗ вылета?

### 4. Многопоточность и Контракт VISE 1.1.0 (`zm_vise_adapter.hpp/.cpp`)
У нас минимум **5 потоков**:
1. Скриптовый поток GTA VI (`on_tick`);
2. DX12 Present / ImGui поток (`on_hud`);
3. Поток ввода / UI паузы (`on_key`, `on_pause_select`, `on_pause_command`);
4. Поток Direct2D `BootCinema` (`zm_boot_cinema.cpp`);
5. Фоновый поток декодирования превью-артов для `[F6]` (detached `std::thread`).
- **Проверь КАЖДУЮ переменную-член `ViseGameAdapter` и КАЖДУЮ глобальную переменную:**
  - Где есть **data race** (неатомарное чтение/запись с разных потоков)?
  - Где возможен **AB-BA deadlock** между `fsm_mu_`, `input_mu_`, `hud_mu_`, `g_cinema_mu`, `g_wic_decode_mu` и внутренними мьютексами `vise_core.dll`?
  - Какие функции `vise_host_api_v1` можно и НЕЛЬЗЯ вызывать с `on_key` / `on_pause_select` / `on_pause_command` / `on_hud` / `shutdown` (сверь прямо с исходниками `vise-v1.1.0/core/src/` и `sdk/include/vise.h`!)?
  - Что происходит с detached `std::thread` и `static` DX12 canvas IDs при `shutdown()` / выгрузке DLL (нет ли Use-After-Free)?

### 5. Игровая логика зомби, оружия, трафика и мира (`zm_zombie_runtime.cpp`, `zm_survival_world.cpp`, `vise_abi_v1.h`)
- **Как решено:**
  - Сканирование педов через `VISE_POOL_SNAPSHOT` (4 Гц), конвертация 80% уличных NPC в 4 класса зомби и 20% в вооружённых выживших (но `VISE_GIVE_ITEM_TO_PED` вызывается только на наших mission-педах, чтобы избежать краша `+0x5225CA9`!).
  - Трупная кожа через прямой SEH-вызов `ECS_04E726B0` (`seh_apply_corpse_skin`) + 4-float `PED_APPLY_BLOOD_DAMAGE_BY_ZONE` + live-дамп `damagePack`.
  - 3-канальное определение укуса героя (`HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY`, `IS_PED_IN_MELEE_COMBAT`/`PERFORMING_MELEE_ACTION` на `<= 1.75м`, и `HP_DROP` на `<= 4.2м`).
  - Разрежённый трафик (RE #F + #I): `VEH_SET_DENSITY_MULT_CAP(0.02f)`, `POP_DISABLE_AMBIENT_ROAD_POP(true, false)`, `DELETE_VEHICLE` НЕ вызывается на уличных машинах (только 1-ячеечный `alignas(16)` pointer delete на наших `owned_wrecks_`).
  - Напарник Люсия/Джейсон (`PERSCHAR` + `MISC_GET_DEFAULT_OUTFIT_PERS` + `PedGroup` + `BuddyAI` + `TASK_ENTER_VEHICLE` + `[F7]` `CHANGE_PLAYER_TO_PED` + `[B]` `TASK_GUARD_CURRENT_POSITION`).
  - 4 брошенных машины Дня 1 на дорожных узлах с мигалками (`SET_VEHICLE_HAS_MUTED_SIRENS` + `_SET_VEHICLE_SPECIAL_LIGHTS`), PTFX (`core` дым/искры, 1-ячеечный `STOP`/`REMOVE`), лут `[E]`, 6-зонная броня, реальное топливо (`_GET_VEHICLE_PETROL_CAPACITY_AND_LEVEL`, `_SET_PETROL_LEVEL_FRACTION`), частичный ремонт `[R]` (двигатель + шины `0..7`), баррикады `[K]`, двери `[L]`, День/Ночь + сон `[N]` (`CLOCK::ADD_TO_CLOCK_TIME(8,0,0)`), 32 POI Леониды + GPS `[G]` (`VISE::_START_GPS_ROUTE_TO_BLIP`).
- **Что копать максимально жёстко в каждом уголке:**
  1. **Каждый нативный вызов в `zm_vise_adapter.cpp`, `zm_zombie_runtime.cpp`, `zm_survival_world.cpp`:** проверь число ячеек (`arg_count`), типы аргументов, `alignas(16)`, порядок аргументов, возврат, NULL-safety и риск **lock-leak** (как было с `AUDIO::SET_PED_IS_DRUNK`)!
  2. **Прямые чтения/записи памяти через SEH (`seh_apply_corpse_skin`, `seh_dump_damage_packs`, `seh_dump_clipsets_and_animdicts`, `seh_copy_nearby_vehicles`, `read_fade_mgr_category3_count`, `read_u8_safe`):** проверь КАЖДЫЙ RVA и смещение против `game_scarlett_master.exe` — нет ли там устаревшего смещения, гонки с игровыми потоками или порчи памяти?
  3. **Утечки сущностей / блипов / PTFX / памяти / таймеров:** что происходит после смены героя `[F7]`, после смерти, после загрузки другого слота из `[F6]`, после отъезда на 1 км от Key Lento (переспавнятся ли новые машины Дня 1? не останутся ли висеть PTFX / баррикады / блипы / старая `companion_group_`?)!
  4. **Логические баги геймплея:**
     - Ложные срабатывания укуса героя (например от дружественного NPC, от падения, от машины в канале `HP_DROP` или `ACTIVE_MELEE_STRIKE`)?
     - Баг с `heavy_count_now` / 2-headshot на Тяжёлом зомби (не сбрасывает ли `ENTITY_CLEAR_LAST_DAMAGE_ENTITY` что-то нужное?)?
     - Проблема с `capture_ped_weapons()` (117 стволов × 2 героя = 234+ нативных вызова за 1 кадр при сохранении — не вызывает ли это фриз / hitch / сбой DLSS Frame Gen?)!
     - Проблемы с `handle_refuel_or_repair_vehicle()` (обрати внимание на мёртвый/недописанный блок поиска ближайшей машины снаружи!)
     - Проблемы с `handle_sleep_in_safehouse()` (увеличивается ли `survival_day_` корректно при переходе через полночь от `+8ч`? не ломается ли `prev_clock_hour_`?)
     - Проблемы с `WorldSaveData` (сохраняются ли `fuel_cans_`, `survival_day_`, броня, положение личной машины, или они теряются при перезапуске?)!

---

## СТРУКТУРА ИТОГОВОГО ОТЧЁТА `review-01-global-code-audit.md`
1. **Вердикт и Топ-5 критических находок (`P0` / `P1`)** — с отдельным подробным разбором причины **«зависания картинки при сохранении»**.
2. **Полный реестр всех багов (`P0`, `P1`, `P2`, `P3`)** — с таблицей `ID | Severity | File:Lines | Subsystem | Root Cause | Fix`.
3. **Аудит многопоточности и контрактов VISE 1.1.0** (матрица всех мьютексов, потоков, колбэков и гонок).
4. **Аудит всех подозрительных нативных вызовов и SEH-операций с памятью** (сверка с `natives.1.0.2.1.json` и `game_scarlett_master.exe`).
5. **Аудит SaveEngine, FSM, инвентаря/оружия и UX-дыр.**
6. **Приоритетный план фиксов (порядок правки от самых опасных к мелким).**
