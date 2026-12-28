# ТЗ на глубокое независимое RE-исследование #O (Волна 2 · Агент 1)
# Тема: Кастомные `.zcd` анимации зомби через VISE 1.1.0, глубокий разбор `TaskGrappleParams` (захват/укус) и таблицы `motionState` / `locoMotionType` (GTA VI 1.0.2.1)

## ЖЁСТКИЕ ПРАВИЛА И КОНТЕКСТ
- **Целевой бинарник (только чтение):** `C:\Games\by Decepticon\Gta6\Game\game_scarlett_master.exe` (`ImageBase = 0x140000000`).
- **Профиль нативов 1.0.2.1:** `C:\Users\Gigabyte\AppData\Local\VODKA\profiles\natives.1.0.2.1.json`.
- **Исходники и инструменты VISE 1.1.0:** `C:\Users\Gigabyte\.gemini\antigravity\brain\3d39fa55-1da8-4e16-ab75-9ccd9fcad3bb\scratch\vise-v1.1.0` (особенно `docs/custom-anim*`, `scripts/stream-anim/`, `plugins/vise-vfs/`, `anim_runtime.hpp`).
- **Предыдущие отчёты (ОБЯЗАТЕЛЬНО ПРОЧИТАТЬ как базу!):**
  - `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\re-parallel-G-bite-anims-clipsets-audio-1.0.2.1.md`
  - `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\re-parallel-K-grapple-struct-ptfx-sirens-audio-1.0.2.1.md`
- **Куда сохранить итоговый отчёт:** `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\re-parallel-O-custom-zcd-anims-grapple-locomotion-1.0.2.1.md`.
- **Запреты:** НЕ запускать игру, НЕ менять файлы игры/VODKA/репозитория. Временные скрипты — `%TEMP%\gigatool\re_o\`.
- **ВАЖНО:** В живой игре подтверждён КРАШ + ДЕДЛОК при вызове `AUDIO::SET_PED_IS_DRUNK` (`+0x4C02FF1 reading 0xE48` после захвата лока движка). Поэтому для походки/анимаций зомби нам нужны **100% NULL-safe и lock-safe** механизмы!

---

## ЗАДАЧА (ПОЧЕМУ ЭТО НУЖНО МОДУ)
Классических `PED::SET_PED_MOVEMENT_CLIPSET` и `TASK_SYNCHRONIZED_SCENE` в GTA VI 1.0.2.1 нет (доказано RE #G). Чтобы наши зомби двигались, хватали и кусали на уровне AAA-DLC:
1. Нам нужен **полный конвейер создания и проигрывания собственных `.zcd` (RSC8) анимаций через VISE 1.1.0** (`zm_shamble_walk`, `zm_bite_grab_attacker`, `zm_bite_grab_victim`, `zm_feast_corpse`, `zm_bandage_self`, `zm_crawl_wounded`).
2. Нам нужна **полная расшифровка внутренностей `TASK_GRAPPLE` / `TASK_MELEE`** (`0x044DFCE0`, `0x141E1AB20`, `0x1413D7DC0`, `0x14469C6B0` из RE #K) — какие именно значения `+0x20..+0x40` вызывают чистый захват без краша!
3. Нам нужны **реальные валидные хэши `motionState`, `locoMotionType` и `emotionalPreset`**, зашитые в `.text`/`.rdata` бинарника 1.0.2.1!

---

## РАЗДЕЛ 1. Полный конвейер кастомных `.zcd` анимаций в VISE 1.1.0 (`stream-anim` + `vise-vfs` + `PLAY_ENTITY_SCRIPTED_ANIM`)
Изучи ВСЮ кодовую базу VISE 1.1.0 по кастомным анимациям (`docs/custom-anim*`, `scripts/stream-anim/zcd_write.py`, `vise-vfs`, `anim_runtime.hpp` и любые тесты/примеры):
1. Опиши полный путь от генерации `.zcd` файла на Python до воспроизведения на любом педе в игре:
   - куда кладутся `.zcd` файлы (папка `mods/stream/...` или пакет `vise-vfs`), как прописывается манифест/имя `animDict` и `clipName`, и нужно ли что-то включать в `vise-vfs`;
   - **точная таблица треков костей (bone IDs / channel types: rotation quaternion, translation, root motion)**, которые `zcd_write.py` и движок GTA VI 1.0.2.1 реально поддерживают на человеческом скелете (Джейсон/Люсия и уличные педы!);
   - точный формат `ScriptedAnimParams` (`0x90` байт, `alignas(16)`) для `TASK::PLAY_ENTITY_SCRIPTED_ANIM` (`0xB818030E885E113A`): **расшифруй КАЖДОЕ поле и ВСЕ битовые флаги (`flags`)**: зацикливание (`AF_LOOPING`), верхняя часть тела поверх ходьбы (`AF_UPPERBODY` — чтобы зомби тянул руки вперёд ВО ВРЕМЯ БЕГА/ХОДЬБЫ!), разрешение движения (`AF_SECONDARY` / `AF_ALLOW_MOVEMENT`), удержание последнего кадра, прерывание уроном, `blendIn`, `blendOut`, `rate`!
2. Проверь по дизассемблеру `TASK::PLAY_ENTITY_SCRIPTED_ANIM` (`0x044C15B0` → `0x044F2930`):
   - **КРИТИЧНО:** как работает проверка указателя `ScriptedAnimParams` в стабе (помеченная в #G как «валидирует указатель в script heap»)? Можно ли безопасно передавать stack-переменную из C++ плагина `ZombieMode.asi` через VISE trampoline, или нужен специальный буфер/хелпер VISE? Проверь в исходниках VISE (`core_dll.cpp` / `anim_runtime.hpp`), как сам VISE вызывает `PLAY_ENTITY_SCRIPTED_ANIM`!
   - проверь NULL-safety на ambient-педах (особенно `CPedECS_C14` и наличие локов до проверок!).

---

## РАЗДЕЛ 2. Глубокая расшифровка `TASK_GRAPPLE` / `TASK_MELEE` (`TaskGrappleParams` `+0x20..+0x43`)
Продолжи с того места, где остановился RE #K (`0x044E5030`, `0x044E0090`, `0x044DFCE0`):
1. Дизассемблируй **глубоко (до листьев)** функции:
   - `0x044DFCE0` (сериализатор/фабрика задачи);
   - `0x141E1AB20` (конструктор `CTaskMelee` / `CTaskGrapple` — посмотри, какие аргументы идут в какие поля класса!);
   - `0x1413D7DC0` (куда идёт `u32 +0x24` — это хэш melee-action / grapple-style / weapon? Найди таблицу поиска, в которую ходит `0x1413D7DC0`, и вытащи из `.rdata` реальные валидные хэши/ключи, если они там есть!);
   - `0x14469C6B0` (куда идёт `u32 +0x3c` и `+0x34`).
2. Проверь **LOCK-SAFETY и NULL-SAFETY** всей цепочки `TASK_GRAPPLE` и `TASK_PUT_PED_DIRECTLY_INTO_GRAPPLE`:
   - что происходит, если цель — игрок (`playerPed`), а актор — уличный зомби (или наоборот);
   - что происходит, если цель сидит в машине, находится в ragdoll или мертва;
   - берется ли какой-либо RAGE lock до проверки валидности `CPed`/`CPedECS_C14`?
3. Разбери `PED::GET_PED_GRAPPLE_STATE` (`0x68E5597FDCEE0EA2`) и `PED::_SET_PED_MELEE_ACTION` (`0xC8E38BF83B750BDF`) / `PED::_SET_PED_MELEE_MOVESET` (`0x68915BF02FAFDE5E`) — какие конкретные значения enum / хэшей они принимают и безопасны ли они?

---

## РАЗДЕЛ 3. Дизассемблирование реальных таблиц `motionState`, `locoMotionType` и `emotionalPreset`
В RE #G доказан ABI, но значения хэшей остались `[NEEDS LIVE CHECK]`. Проведи **глубокий поиск по коду движка**:
1. Дизассемблируй `PED::FORCE_PED_MOTION_STATE` (`0x04BEC560`) и `TASK::TASK_FORCE_MOTION_STATE` (`0x044E7AC0`): вытащи **всю switch-таблицу / таблицу сравнений `cmp eax, 0x...`** допустимых `u32 motionState` хэшей! (В GTA V там были `MOTIONSTATE_IDLE`, `WALK`, `RUN`, `SPRINT`, `CROUCH`, `AIMING` — найди реальные 32-битные константы в коде GTA VI 1.0.2.1!).
2. Дизассемблируй `PED::_SET_PED_DESIRED_LOCO_MOTION_TYPE` (`0x04BE1420`) и `PED::_REQUEST_PED_EMOTIONAL_PRESET` (`0x04BE53F0`):
   - в какие глобальные таблицы/менеджеры они ходят (дай RVA этих таблиц и их точный layout для безопасного SEH-дампа!);
   - найди любые захардкоженные `u32` хэши сравнений внутри их реализаций и проверь их NULL-safety + lock-safety!
3. Проверь, есть ли в 1.0.2.1 рабочий способ заставить педа идти **сгорбившись/прихрамывая/раненным** (например `TASK::TASK_SET_CROUCH_MOVEMENT`, `PED::SET_PED_MOVEMENT_...`, `PED::SET_PED_STEALTH_MOVEMENT`, `PED::SET_PED_INJURED_...` — просканируй ВСЕ 6829 нативов по `CROUCH`, `STEALTH`, `INJUR`, `LIMP`, `HURT`, `CRAWL`, `LOCO`, `GAIT`, `POSTURE`, `STANCE`, `WALK`, `MOVEMENT`!).

---

## ФОРМАТ ИТОГОВОГО ОТЧЁТА
1. Краткий итог (реализуемо ли на 100% через `.zcd` + `AF_UPPERBODY` + `TASK_GRAPPLE`).
2. Полные разборы разделов 1–3 с точными RVA, таблицами флагов `ScriptedAnimParams`, константами `motionState` и lock/NULL-аудитом.
3. Реестр `[NOT FOUND]` и `[NEEDS LIVE CHECK]`.
4. **Готовый C++ блок `namespace zm::zombie_anim_grapple_re`** + готовая спецификация параметров для Python-генератора 5 кастомных `.zcd` клипов зомби!
