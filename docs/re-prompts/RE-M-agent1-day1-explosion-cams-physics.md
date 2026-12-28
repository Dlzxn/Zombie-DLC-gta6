# ТЗ на глубокое независимое RE-исследование #M (Волна 1 · Агент 1)
# Тема: Сцена «День 1 — Взрыв», скриптовые камеры (`CAM::*`), взрывы/огонь (`FIRE::*`), физика разлёта зомби (`APPLY_FORCE` / Ragdoll) и панический трафик (GTA VI 1.0.2.1)

## ЖЁСТКИЕ ПРАВИЛА И КОНТЕКСТ
- **Целевой бинарник (только чтение):** `C:\Games\by Decepticon\Gta6\Game\game_scarlett_master.exe` (`ImageBase = 0x140000000`, `SizeOfImage = 0x0B06D000`, `TimeDateStamp = 0x6AF783D4`).
- **Профиль нативов 1.0.2.1:** `C:\Users\Gigabyte\AppData\Local\VODKA\profiles\natives.1.0.2.1.json` (6829 записей).
- **Исходники и RE-документация VISE 1.1.0:** `C:\Users\Gigabyte\.gemini\antigravity\brain\3d39fa55-1da8-4e16-ab75-9ccd9fcad3bb\scratch\vise-v1.1.0`.
- **Предыдущие отчёты (НЕ дублировать уже доказанное, опираться на них):** `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\re-parallel-A..L-*.md`.
- **Куда сохранить итоговый отчёт:** `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\re-parallel-M-day1-explosion-cams-physics-1.0.2.1.md`.
- **Запреты:** НЕ запускать игру, НЕ менять файлы игры/VODKA/сохранений/репозитория. Временные Python-скрипты анализа держи в `%TEMP%\gigatool\re_m\`.
- **Стандарт доказательности:** каждый хэш, RVA стаба, RVA impl, число 8-байтных ячеек, смещения аргументов, выравнивание указателей (`alignas(16)`), диапазоны enum и **наличие/отсутствие NULL-проверок и внутренних локов** обязаны быть проверены дизассемблером (Capstone/PE) и промаркированы строго `[PROVEN]`, `[NOT FOUND]` или `[NEEDS LIVE CHECK]`. Выдуманные константы из GTA V строго запрещены!
- **Напоминание про ABI 1.0.2.1:** 1 ячейка = 8 байт (`u64`), `Entity`/`Ped`/`Vehicle` = 16 байт (2 ячейки), `Vec3` = 16 байт (2 ячейки, packed `x|y<<32`, `z|0`). Обязательно проверяй, принимает ли стаб указатель или значение!

---

## ЗАДАЧА (ПОЧЕМУ ЭТО НУЖНО МОДУ)
Мы реализуем кинематографичную завязку **«День 1 — Взрыв»** для GTA VI Zombie DLC:
1. В сильный ливень над городом гремит чудовищный взрыв, камера плавно облетает несколько точек удара и показывает разлёт заражённых, которые падают на капоты/стёкла стоящих в пробке машин, после чего камера плавно возвращается к окну дома Джейсона и Люсии в Key Lento.
2. По трассе стоит паническая пробка (мигающие стоп-сигналы, орущие сигнализации, водители выбегают из машин, скорая пытается пробиться по встречной).
3. Все вызовы должны быть **100% crash-safe** (без NULL-deref и утечек локов движка!).

---

## РАЗДЕЛ 1. Полный ABI и NULL-safety скриптовых камер (`CAM::*`)
Найди в `natives.1.0.2.1.json` и дизассемблируй стабы + impl для ВСЕХ камерных нативов, нужных для вступительного ролика:
1. `CAM::CREATE_CAM`, `CAM::CREATE_CAM_WITH_PARAMS`, `CAM::CREATE_CAMERA`, `CAM::CREATE_CAMERA_WITH_PARAMS` (проверь, принимают ли они `const char*` или `u32` JOAAT32-хэш типа камеры! Если хэш — найди в бинарнике `.text`/`.rdata` все реальные хэши/имена типов камер, например `DEFAULT_SCRIPTED_CAMERA`).
2. `CAM::DESTROY_CAM`, `CAM::DESTROY_ALL_CAMS`, `CAM::DOES_CAM_EXIST`.
3. `CAM::SET_CAM_ACTIVE`, `CAM::SET_CAM_ACTIVE_WITH_INTERP`, `CAM::IS_CAM_ACTIVE`, `CAM::IS_CAM_INTERPOLATING`.
4. `CAM::RENDER_SCRIPT_CAMS` (подтверди точные ячейки, плавный переход `ease`, `easeTimeMs` и поведение возврата к игровой камере).
5. `CAM::SET_CAM_COORD`, `CAM::SET_CAM_ROT`, `CAM::SET_CAM_FOV`, `CAM::SET_CAM_PARAMS`, `CAM::POINT_CAM_AT_COORD`, `CAM::POINT_CAM_AT_ENTITY`, `CAM::STOP_CAM_POINTING`.
6. `CAM::SHAKE_CAM`, `CAM::SHAKE_GAMEPLAY_CAM`, `CAM::STOP_CAM_SHAKING` — найди реальные типы тряски (хэш или строка?) для ударной волны взрыва!
7. `CAM::DO_SCREEN_FADE_OUT` / `CAM::DO_SCREEN_FADE_IN` — проверь, существуют ли они в 1.0.2.1 или вместо них только `INITIATE_SCREEN_FADE_OUT`/`REVOKE_SCREEN_FADE_OUT` (сравни с нашими FadeGuard-хуками).
8. Для КАЖДОГО натива: проверь, как передаётся `Cam` handle (1 ячейка `i32` или 2 ячейки `16B`?) и что будет при передаче невалидного `camHandle = 0` / `-1`.

---

## РАЗДЕЛ 2. Взрывы, ударная волна и огонь (`FIRE::*`)
Найди и полностью дизассемблируй стабы + impl:
1. `FIRE::ADD_EXPLOSION`, `FIRE::ADD_OWNED_EXPLOSION`, `FIRE::ADD_EXPLOSION_WITH_USER_VFX` (если есть).
2. **КРИТИЧНО:** вытащи из бинарника (`CExplosionInfoManager` / таблица типов взрывов в `.rdata`/`.text`, проверь `cmp reg, MAX_TYPE` внутри `ADD_EXPLOSION`!) **точный допустимый диапазон `explosionType` (0..N)** и, если в `.rdata`/VISE есть имена/свойства типов (сила, радиус, видимость, звук, камера-шейк, без урона игроку vs с уроном), приведи таблицу. Укажи, какой тип даёт максимальный зрелищный огненный гриб/взрыв в небе/далеко без краша!
3. `FIRE::START_SCRIPT_FIRE`, `FIRE::REMOVE_SCRIPT_FIRE`, `FIRE::START_ENTITY_FIRE`, `FIRE::STOP_ENTITY_FIRE`, `FIRE::STOP_FIRE_IN_RANGE`, `FIRE::IS_ENTITY_ON_FIRE`.
4. Проверь NULL-safety `START_ENTITY_FIRE` / `STOP_ENTITY_FIRE` на ambient-педах и машинах (особенно не берёт ли `CPedECS_C14` без проверки!).

---

## РАЗДЕЛ 3. Физика разлёта заражённых (`APPLY_FORCE`, `SET_ENTITY_VELOCITY`, Ragdoll, удар об авто)
Нам нужно физически запускать/бросать падающих заражённых в небе/на дорогу и машины так, чтобы они реалистично падали, бились о крыши/стёкла и сразу вставали атаковать водителей:
1. Полный разбор стабов + impl:
   - `ENTITY::APPLY_FORCE_TO_ENTITY` (проверь все ячейки: `forceType`, 2×`Vec3`, `boneIndex`, `isDirectionRel`, `ignoreUpVec`, `isForceRel`, `p12`, `p13` — часто в 1.0.2.1 раскладка отличается от GTA V!).
   - `ENTITY::APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS`.
   - `ENTITY::SET_ENTITY_VELOCITY` + `ENTITY::GET_ENTITY_VELOCITY` + `ENTITY::GET_ENTITY_SPEED`.
   - `ENTITY::HAS_ENTITY_COLLIDED_WITH_ANYTHING` / `ENTITY::GET_LAST_MATERIAL_HIT_BY_ENTITY` / `ENTITY::IS_ENTITY_IN_AIR`.
2. **Безопасность Ragdoll при полёте:** проверь `PED::SET_PED_TO_RAGDOLL`, `PED::SET_PED_TO_RAGDOLL_WITH_FALL`, `PED::IS_PED_RAGDOLL`, `PED::SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT` — сравни с нашим `PED::_REQUEST_RAGDOLL_FOR_PED` (0x...). Выясни, можно ли безопасно перевести летящего зомби в ragdoll в воздухе и не сломает ли это `CPedECS_C14` или скелет.
3. **Защита от мгновенной смерти при падении:** проверь `ENTITY::SET_ENTITY_PROOFS` (точные ячейки: `bullet`, `fire`, `explosion`, `collision`, `melee`, `steam`, `p7`, `drown`!) и `PED::SET_PED_DIES_WHEN_INJURED` / `SET_PED_CONFIG_FLAG` для временной защиты падающих с неба зомби от смерти от `collisionProof`, чтобы они не разбивались насмерть до первого укуса!

---

## РАЗДЕЛ 4. Панический трафик Дня 1, сигнализации и бегство водителей
Для сцены пробки у Key Lento и паники в День 1 разбери точный ABI и NULL-safety:
1. `VEHICLE::SET_VEHICLE_ALARM`, `VEHICLE::START_VEHICLE_ALARM`, `VEHICLE::IS_VEHICLE_ALARM_ACTIVATED` (сработает ли на брошенных машинах и на наших `VISE_CREATE_VEHICLE_TRACKED`?).
2. `VEHICLE::SET_VEHICLE_BRAKE_LIGHTS`, `VEHICLE::SET_VEHICLE_HANDBRAKE`, `VEHICLE::SET_VEHICLE_FORWARD_SPEED`, `VEHICLE::SET_VEHICLE_REDUCE_GRIP`, `VEHICLE::SET_VEHICLE_DOORS_LOCKED_FOR_ALL_PLAYERS`, `VEHICLE::EXPLODE_VEHICLE`, `VEHICLE::SMASH_VEHICLE_WINDOW` (диапазон индексов окон `0..N` — есть ли bounds check?!).
3. `TASK::TASK_VEHICLE_DRIVE_TO_COORD`, `TASK::TASK_VEHICLE_DRIVE_WANDER`, `TASK::TASK_LEAVE_VEHICLE` (точные флаги: `0` нормально, `256` оставить дверь открытой, `4160` выпрыгнуть в панике!), `TASK::TASK_SMART_FLEE_PED`, `TASK::TASK_SMART_FLEE_COORD`, `TASK::TASK_REACT_AND_FLEE_PED`.
4. `PED::SET_DRIVER_AGGRESSIVENESS`, `PED::SET_DRIVER_ABILITY`, `PED::SET_DRIVE_TASK_DRIVING_STYLE` (значения `drivingStyle` битовой маски в 1.0.2.1: объезд препятствий, игнор светофоров, встречка для скорой!).

---

## ФОРМАТ ИТОГОВОГО ОТЧЁТА
1. Краткая сводка (ключевые находки + опасные ловушки/краши).
2. Подробные таблицы ABI по разделам 1–4 (`Name | Hash | Stub RVA | Impl RVA | Exact Cells & Offsets | Return | NULL-Safety & Lock Audit | Status`).
3. Полный реестр `[NOT FOUND]` и `[NEEDS LIVE CHECK]`.
4. **Готовый C++ блок `namespace zm::day1_cinema_re`** (только `[PROVEN]` константы, структуры с `static_assert(sizeof(...))` и безопасный пошаговый псевдокод-рецепт сцены «Взрыв Дня 1 → Разлёт 3 зомби → Плавный переход к дому Джейсона»).
