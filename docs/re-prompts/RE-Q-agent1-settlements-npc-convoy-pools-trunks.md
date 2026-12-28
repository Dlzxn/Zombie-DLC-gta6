# ТЗ на глубокое независимое RE-исследование #Q (Волна 3 · Агент 1)
# Тема: Поселения (2–100+ жителей), пулы и удаление NPC (`DELETE_PED`), патрули/конвои/укрытия AI, багажники авто и пропы баз (GTA VI 1.0.2.1)

## ЖЁСТКИЕ ПРАВИЛА И КОНТЕКСТ
- **Целевой бинарник (только чтение):** `C:\Games\by Decepticon\Gta6\Game\game_scarlett_master.exe` (`ImageBase = 0x140000000`).
- **Профиль нативов 1.0.2.1:** `C:\Users\Gigabyte\AppData\Local\VODKA\profiles\natives.1.0.2.1.json`.
- **Исходники и RE-документация VISE 1.1.0:** `C:\Users\Gigabyte\.gemini\antigravity\brain\3d39fa55-1da8-4e16-ab75-9ccd9fcad3bb\scratch\vise-v1.1.0`.
- **Предыдущие отчёты (НЕ дублировать):** `re-parallel-H` (PedGroup/Buddy AI), `re-parallel-I` (1-cell pointer `DELETE_VEHICLE`/`DELETE_OBJECT`, баррикады).
- **Куда сохранить итоговый отчёт:** `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\re-parallel-Q-settlements-npc-convoy-pools-trunks-1.0.2.1.md`.
- **Запреты:** НЕ запускать игру, НЕ менять файлы игры/VODKA/репозитория. Временные скрипты — `%TEMP%\gigatool\re_q\`.
- **Стандарт доказательности:** строго `[PROVEN]`, `[PROVEN: VISE]`, `[NOT FOUND]`, `[NEEDS LIVE CHECK]`.

---

## ЗАДАЧА (ПОЧЕМУ ЭТО НУЖНО МОДУ)
Требование **R08** (ТЗ v0.1 §8): в моде должны вырастать живые обитаемые поселения от **Укрытий (2–5)** и **Малых лагерей (6–15)** до **Крупных баз (30–60)** и **Центрального поселения (100+)** — со своими механиками, медиками, дозорными на вышках, патрулями и автоколоннами снабжения!
Чтобы виртуализировать 100+ жителей (спавня только 15–25 ближайших активных NPC вокруг игрока без переполнения пулов и крашей!), нам нужны **100% проверенные ABI жизненного цикла NPC, задач патрулей/конвоев/укрытий и багажников авто**.

---

## РАЗДЕЛ 1. Жизненный цикл и Пулы NPC (`DELETE_PED`, `SET_PED_AS_NO_LONGER_NEEDED`, лимиты `CPed` пула)
1. **КРИТИЧНО (как в RE #I для машин/объектов!):** дизассемблируй стабы + impl для:
   - `PED::DELETE_PED`
   - `ENTITY::SET_PED_AS_NO_LONGER_NEEDED`
   - `ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED`
   - `ENTITY::DELETE_ENTITY`
   Проверь для КАЖДОГО: принимает ли он **1-ячеечный `alignas(16) EntityGuid*` указатель** (как `DELETE_VEHICLE`/`DELETE_OBJECT`!) или 2 ячейки по значению? Обнуляет ли 16 байт после удаления? Безопасно ли удалять наших `VISE::_CREATE_PED_TRACKED` жителей поселения при отъезде игрока на >150м (и НЕ крашит ли, если NPC сидит в машине, находится в сценарии, в группе `PedGroup` или мёртв)?
2. **Реальные лимиты пулов в GTA VI 1.0.2.1:** найди в `game_scarlett_master.exe` / исходниках VISE (`core/src/*pool*`, `docs/re-deep/`) максимальные размеры пулов `CPed`, `CVehicle`, `CObject`, `CBlip`, `PTFX` и сколько одновременно mission-педов и mission-объектов безопасно держать на одной крупной базе (30–60 жителей / пропы лагеря) без вылета `ERR_MEM_POOLALLOC` / исчерпания слотов стриминга!
3. **Управляемое переодевание и роли жителей:** проверь ABI и NULL-safety `PED::SET_PED_RANDOM_COMPONENT_VARIATION`, `PED::SET_PED_DEFAULT_COMPONENT_VARIATION`, `PED::SET_PED_PROP_INDEX`, `PED::SET_PED_NAME_DEBUG` (если есть) и безопасный список **20–30 проверенных MM3-64 моделей NPC** из каталогов VISE по ролям: **механики, медики/парамедики, полицейские/охрана, военные/бойцы, строители/рабочие, гражданские выжившие**!

---

## РАЗДЕЛ 2. AI Жителей, Патрулей, Обороны баз и Автоколонн снабжения
Просканируй `natives.1.0.2.1.json` и дизассемблируй стабы + impl (число ячеек, типы, NULL-safety, lock-safety!):
1. **Патрули и охрана периметра:**
   - `TASK::OPEN_PATROL_ROUTE`, `TASK::ADD_PATROL_ROUTE_NODE`, `TASK::ADD_PATROL_ROUTE_LINK`, `TASK::CLOSE_PATROL_ROUTE`, `TASK::CREATE_PATROL_ROUTE`, `TASK::DELETE_PATROL_ROUTE`, `TASK::TASK_PATROL` (проверь, существуют ли они в 1.0.2.1! Если `char*` заменён на `u32` хэш — подтверди по стабу!).
   - `TASK::TASK_GUARD_ASSIGNED_DEFENSIVE_AREA` / `TASK::_TASK_GUARD_DEFENSIVE_AREA` / `PED::SET_PED_DEFENSIVE_SPHERE_ATTACHED_TO_PED` / `PED::SET_PED_SPHERE_DEFENSIVE_AREA` / `PED::REMOVE_PED_DEFENSIVE_AREA`.
   - `TASK::TASK_PUT_PED_DIRECTLY_INTO_COVER` / `TASK::TASK_STAY_IN_COVER` / `TASK::TASK_SEEK_COVER_FROM_PED`.
   - `TASK::TASK_AIM_GUN_AT_ENTITY`, `TASK::TASK_AIM_GUN_AT_COORD`, `TASK::TASK_SHOOT_AT_ENTITY`, `TASK::TASK_SHOOT_AT_COORD` (для часовых на вышках базы, отстреливающих приближающихся зомби!).
2. **Бытовые занятия и расписание жителей:**
   - `TASK::TASK_USE_NEAREST_SCENARIO_TO_COORD`, `TASK::TASK_USE_NEAREST_SCENARIO_TO_COORD_WARP`, `TASK::TASK_START_SCENARIO_AT_POSITION` (проверь, принимает ли `u32` хэш сценария вместо строки и точный cell-layout!).
   - `TASK::TASK_TURN_PED_TO_FACE_ENTITY`, `TASK::TASK_TURN_PED_TO_FACE_COORD`, `TASK::TASK_LOOK_AT_ENTITY` (чтобы жители поворачивались к Джейсону/Люсии при разговоре/торговле!).
3. **Автоколонны снабжения и эскорт между базами:**
   - `TASK::TASK_VEHICLE_DRIVE_TO_COORD_LONGRANGE`, `TASK::TASK_VEHICLE_ESCORT`, `TASK::TASK_VEHICLE_FOLLOW`, `TASK::TASK_VEHICLE_PARK`, `TASK::TASK_VEHICLE_TEMP_ACTION`, `TASK::TASK_WARP_PED_INTO_VEHICLE` (точные ячейки и `seatIndex`: `-1` водитель, `0..N` пассажиры!).

---

## РАЗДЕЛ 3. Багажники автомобилей (Контейнер R04) и Пропы для строительства крупных баз
1. **Физика багажника и дверей авто (`VEHICLE::*`):**
   - `VEHICLE::GET_VEHICLE_DOOR_ANGLE_RATIO` (проверь, есть ли в 1.0.2.1; индекс багажника = `5`? как узнать, есть ли у машины багажник — например у мотоцикла нет!).
   - `VEHICLE::SET_VEHICLE_DOOR_SHUT`, `VEHICLE::GET_VEHICLE_CLASS` (таблица классов авто 1.0.2.1 для расчёта вместимости багажника: мотоцикл / спорткар / седан / внедорожник / пикап / фургон / грузовик!), `VEHICLE::GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS`, `VEHICLE::GET_VEHICLE_NUMBER_OF_SEATS`, `VEHICLE::GET_ENTITY_BONE_INDEX_BY_NAME` (или как найти точные мировые координаты **заднего багажника** машины, чтобы подсказка `[E] Открыть багажник` появлялась именно сзади машины!).
   - `VEHICLE::ATTACH_VEHICLE_TO_TRAILER` / `IS_VEHICLE_ATTACHED_TO_TRAILER` (для конвоев с прицепами-генераторами/грузом, если есть).
2. **Каталог MM3-64 пропов для обустройства баз (30+ проверенных `u64` моделей из VISE):**
   - Ворота, заборы из сетки-рабицы, бетонные джерси-барьеры, мешки с песком, сторожевые вышки/леса, палатки/навесы, медицинские столы/носилки, генераторы, прожекторы на треногах, бочки с огнём, складские стеллажи/ящики, радиоантенны/вышки связи!

---

## ФОРМАТ ИТОГОВОГО ОТЧЁТА
1. Краткая сводка (ABI `DELETE_PED`, лимиты пулов, рабочие задачи патрулей/конвоев).
2. Подробные таблицы по разделам 1–3 (`Hash | Stub RVA | Impl RVA | Exact Cells | Return | NULL-Safety & Lock Audit | Status`).
3. Реестр `[NOT FOUND]` и `[NEEDS LIVE CHECK]`.
4. **Готовый C++ блок `namespace zm::settlements_and_convoys_re`** (удаление педов, каталог ролей NPC, задачи патрулей/вышек/колонн, багажник и пропы баз).
