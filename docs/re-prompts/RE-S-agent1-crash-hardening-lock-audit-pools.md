# ТЗ на глубокое независимое RE-исследование #S (Волна 4 · Агент 1)
# Тема: Глобальный анти-краш аудит всех 45+ горячих нативов мода (Lock-Leaks, `CPedECS_C14`, `m_audioEntity`), C++ SEH-предикат безопасности и оптимизация 60 FPS (GTA VI 1.0.2.1)

## ЖЁСТКИЕ ПРАВИЛА И КОНТЕКСТ
- **Целевой бинарник (только чтение):** `C:\Games\by Decepticon\Gta6\Game\game_scarlett_master.exe` (`ImageBase = 0x140000000`).
- **Профиль нативов 1.0.2.1:** `C:\Users\Gigabyte\AppData\Local\VODKA\profiles\natives.1.0.2.1.json`.
- **Исходный код нашего мода (только чтение!):** `C:\Users\Gigabyte\PycharmProjects\Zombie-DLC-gta6\native\zombiemode\vise_adapter\vise_abi_v1.h`, `zm_zombie_runtime.cpp`, `zm_survival_world.cpp`, `zm_vise_adapter.cpp`.
- **Исходники VISE 1.1.0:** `C:\Users\Gigabyte\.gemini\antigravity\brain\3d39fa55-1da8-4e16-ab75-9ccd9fcad3bb\scratch\vise-v1.1.0`.
- **Куда сохранить итоговый отчёт:** `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\re-parallel-S-crash-hardening-lock-audit-pools-1.0.2.1.md`.
- **Запреты:** НЕ запускать игру, НЕ менять файлы игры/VODKA/репозитория. Временные скрипты — `%TEMP%\gigatool\re_s\`.
- **Стандарт доказательности:** строго `[PROVEN]` по дизассемблеру каждой функции, `[NOT FOUND]`, `[NEEDS LIVE CHECK]`.

---

## ПРЕДЫСТОРИЯ (ПОЧЕМУ ЭТОТ АУДИТ КРИТИЧЕН!)
На живой игре мы столкнулись с коварнейшим классом вылетов RAGE в GTA VI 1.0.2.1:
- `AUDIO::SET_PED_IS_DRUNK` (`0xFB20B8A5825E7177`, stub `0x04BF8F30 → impl 0x04C02FB0`) **захватил внутренний RAGE lock**, после чего разыменовал `NULL + 0xE48` по адресу `+0x04C02FF1`!
- Хотя SEH-перехватчик VISE (`invoke_guarded`) поймал `0xC0000005`, стек развернулся **без освобождения лока** → на следующем же кадре игра встала в вечный дедлок → через 30 секунд встроенный watchdog убил игру (`write 0x0` по `+0x29E0880`)!
- Ранее аналогично падали `PED::SET_PED_MAX_HEALTH` (NULL `CPed+0x20`), `VEHICLE::DELETE_VEHICLE` на амбиентной машине (`+0x4AB70F8`) и `VISE::_GIVE_ITEM_TO_PED` на амбиентном педе (`+0x5225CA9`, NULL `CPedECS_C14`).

**Цель #S — раз и навсегда искоренить этот класс вылетов на уровне статического анализа ВСЕХ наших нативов!**

---

## РАЗДЕЛ 1. Глубокий Lock-Leak & NULL-Safety Аудит всех 45+ нативов нашего мода
Прочитай список нативов в `C:\Users\Gigabyte\PycharmProjects\Zombie-DLC-gta6\native\zombiemode\vise_adapter\vise_abi_v1.h` и **для КАЖДОГО натива, вызываемого в `zm_zombie_runtime.cpp` и `zm_survival_world.cpp` на уличных педах, машинах и объектах**, прогони автоматический + ручной дизассемблерный аудит (глубиной до 3 уровней вызовов!):
Обязательно включи в аудит:
1. **Педы / Зомби (горячий цикл):**
   - `PED_SET_MELEE_ONLY` (`0x00B9ADCF9CDA1D8F`), `PED_SET_MELEE_ABILITY` (`0x0B0B2E48F90A640D`), `PED_SET_MELEE_TRIGGER_RANGE` (`0x49BF8B0B044F142F`), `PED_SET_USING_ACTION_MODE` (`0x1F04AC9828A5330A`)
   - `PED_SET_PED_MOVE_RATE_OVERRIDE`, `PED_SET_MAX_MOVE_BLEND_RATIO`, `PED_SET_TOTAL_DAMAGE_MODIFIER`, `PED_SET_PED_CONFIG_FLAG`, `PED_SET_PED_COMBAT_ATTRIBUTES`, `PED_SET_PED_FLEE_ATTRIBUTES`, `PED_SET_PED_COMBAT_ABILITY`, `PED_SET_PED_COMBAT_MOVEMENT`, `PED_SET_PED_COMBAT_RANGE`, `PED_SET_RAGDOLL_BLOCKING_FLAGS`, `PED_CLEAR_RAGDOLL_BLOCKING_FLAGS`, `PED_SET_PED_CAN_RAGDOLL`, `PED_REQUEST_RAGDOLL_FOR_PED`, `PED_BLOCK_PED_GETUP_FOR_TIME`, `PED_UNBLOCK_GETUP`, `PED_SET_BLOCKING_NON_TEMP_EVENTS`, `PED_SET_PED_KEEP_TASK`
   - `PED_APPLY_BLOOD_DAMAGE_BY_ZONE`, `PED_APPLY_DAMAGE_PACK`, `PED_SET_OUTFIT_DIRT_LEVEL`, `PED_SET_OUTFIT_WETNESS_LEVEL`, `PED_SET_PED_SWEAT`, `ENTITY_SET_RENDER_SCORCHED`, `GRAPHICS_ADD_BLOOD_POOLS_FOR_PED`
   - `WEAPON_SET_CURRENT_PED_WEAPON`, `WEAPON_REMOVE_ALL_OF_CATEGORY`, `WEAPON_MAKE_PED_DROP_ALL_WEAPONS`, `WEAPON_GET_SELECTED_PED_WEAPON`, `WEAPON_HAS_PED_GOT_WEAPON`, `WEAPON_GET_AMMO_TYPE_FROM_WEAPON`, `WEAPON_GET_PED_AMMO_BY_TYPE`, `WEAPON_SET_PED_AMMO_BY_TYPE`
   - `TASK_TASK_COMBAT_PED`, `TASK_TASK_GO_STRAIGHT_TO_COORD`, `TASK_START_SCENARIO_IN_PLACE_HASH`, `TASK_ENTER_VEHICLE`, `TASK_GUARD_CURRENT_POSITION`, `CLEAR_PED_TASKS_IMMEDIATELY`
   - `AUDIO_STOP_PED_SPEAKING`, `AUDIO_PLAY_PAIN`
   - `ENTITY_HAS_BEEN_DAMAGED_BY_ENTITY`, `ENTITY_GET_LAST_DAMAGE_ENTITY`, `ENTITY_CLEAR_LAST_DAMAGE_ENTITY`, `PED_GET_LAST_DAMAGE_BONE`, `PED_IS_PED_IN_MELEE_COMBAT`, `PED_IS_PED_PERFORMING_MELEE_ACTION`, `PED_IS_PED_IN_COMBAT`
2. **Напарник / PersChar / Машины / PTFX / Мир:**
   - `MISC_GET_DEFAULT_OUTFIT_PERS`, `MISC_FORCE_APPLY_OUTFIT_COLL`, `PED_BUDDY_ADD_PED`, `PED_SET_ENABLE_BUDDY_MODE`, `PLAYER::_CHANGE_PLAYER_TO_PED`
   - `VEH_GET_PETROL_CAP_AND_LEVEL`, `VEH_SET_PETROL_LEVEL_FRACTION`, `VEH_GET_ENGINE_HEALTH`, `VEH_GET_IS_ENGINE_RUNNING`, `VEH_SET_TYRE_FIXED`, `VEH_SET_SPECIAL_LIGHTS`, `VEH_SET_HAS_MUTED_SIRENS`, `VEH_SET_ON_GROUND_PROPERLY`, `VEH_SET_ENGINE_HEALTH`, `VEH_SET_BODY_HEALTH`, `VEH_SET_DOOR_OPEN`, `VEH_SMASH_WINDOW`, `VEH_SET_TYRE_BURST`
   - `GRAPHICS_START_PTFX_LOOPED_COORD`, `GRAPHICS_STOP_PTFX_LOOPED`, `GRAPHICS_REMOVE_PTFX`, `GRAPHICS_SET_HIGHLIGHT_ENT`, `GRAPHICS_SET_TIMECYCLE_HASH`, `GRAPHICS_SET_TIMECYCLE_STR`

Для КАЖДОГО натива проверь и занеси в таблицу:
1. **Точное число ячеек стаба** (сверь с тем, как вызываем мы в `zm_*.cpp` — найди ЛЮБЫЕ расхождения!).
2. **NULL-safety handle & resolved entity** (`test rax,rax` есть или нет?).
3. **Зависимость от ECS-компонентов** (`CPedECS_C14`, `m_audioEntity`, `CVehicleECS_C12`, `C1C`, `C32` — проверяется ли NULL после геттера компонента?).
4. **LOCK-SAFETY:** захватывает ли функция `EnterCriticalSection` / `AcquireSRWLock*` / RAGE spinlock (`lock cmpxchg` / `sysCriticalSectionToken`) **ДО** разыменования указателя, который может быть NULL? (Если ДА — пометь красным **`[CRITICAL LOCK-LEAK RISK]`**!).

---

## РАЗДЕЛ 2. Универсальный C++ SEH-предикат безопасности `is_ped_safe_for_ai_and_audio()` и `is_vehicle_safe()`
Разбери точно (на базе `0x0526E340` CPed resolver, `0x04FA1020` `CPedECS_C14`, и смещений из краша `0x04C02FF1` `AUDIO::SET_PED_IS_DRUNK`!):
1. Что именно лежит по смещению `0xE48` в `0x04C02FB0` (`AUDIO::SET_PED_IS_DRUNK`)? Какой указатель был `rax == 0` — `CPed::m_audioEntity`, `CPedECS` компонент или что-то ещё?
2. Напиши **100% доказанный C++ SEH-предикат** `bool seh_is_ped_fully_initialized(uint64_t image_base, uint64_t lo, uint64_t hi, bool require_c14, bool require_audio)`:
   - резолвит `CPed*` тем же безопасным путём, что `0x0526E340` (или через проверенные RVA-таблицы);
   - проверяет, что `CPed* != nullptr`, не помечен на удаление/стриминг-аут, имеет валидный `CPedECS_C14` (`0x04FA1020` без вызова с локом — чистым чтением таблицы!) и (опционально) валидный audio subobject!
3. Аналогичный SEH-предикат `bool seh_is_vehicle_fully_initialized(uint64_t image_base, uint64_t lo, uint64_t hi, bool require_c12)` для безопасной работы с топливом/сиренами/двигателем на любых машинах (включая велосипеды/лодки/поезда, у которых может не быть `CVehicleECS_C12`!).

---

## РАЗДЕЛ 3. Оптимизация 60 FPS: стоимость нативов, пулы и бюджет тика
1. Посмотри в `vise-v1.1.0/core/src/` как работает `invoke_native` (стоимость 1 вызова через `invoke_guarded` + SEH), `VISE::_POOL_SNAPSHOT` и `on_hud` (`draw_rect` / `draw_text` / `draw_canvas`).
2. Проанализируй наши горячие циклы в `zm_zombie_runtime.cpp` (например `capture_ped_weapons` сканирует 117 стволов, `tick_zombie_outbreak` вызывает `HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY` на каждом кадре, `collect_zombie_screen_markers` вызывает `WORLD_TO_SCREEN` до 28 раз за тик):
   - где главные узкие места по CPU / script-tick latency?
   - можно ли в `capture_ped_weapons` читать инвентарь оружия педа **за 1 проход** через ECS/inventory-таблицу (если безопасно) или батчить без просадок?
   - какие жёсткие лимиты нужно поставить для стабильных 60 FPS: максимум активных зомби в радиусе, максимум PTFX, максимум 3D-баррикад, максимум блипов!

---

## ФОРМАТ ИТОГОВОГО ОТЧЁТА
1. **Красный список угроз (`[CRITICAL LOCK-LEAK RISK]` и `[ABI MISMATCH]`)** — на самом верху отчёта!
2. Полная таблица аудита всех 45+ нативов нашего мода.
3. Разбор краша `0x04C02FF1` (`+0xE48`) + готовый чистый C++ SEH-предикат `seh_is_ped_fully_initialized` / `seh_is_vehicle_fully_initialized`.
4. Конкретные рекомендации по оптимизации CPU/FPS в `zm_zombie_runtime.cpp` и `zm_survival_world.cpp`.
