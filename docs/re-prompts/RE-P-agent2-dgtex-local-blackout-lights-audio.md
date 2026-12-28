# ТЗ на глубокое независимое RE-исследование #P (Волна 2 · Агент 2)
# Тема: Кастомные `.dgtex` текстуры зомби/браслетов (`vise-textures`), локальный блэкаут по районам (свет/светофоры/прожекторы) и реальные Audio-хэши 1.0.2.1

## ЖЁСТКИЕ ПРАВИЛА И КОНТЕКСТ
- **Целевой бинарник (только чтение):** `C:\Games\by Decepticon\Gta6\Game\game_scarlett_master.exe` (`ImageBase = 0x140000000`).
- **Профиль нативов 1.0.2.1:** `C:\Users\Gigabyte\AppData\Local\VODKA\profiles\natives.1.0.2.1.json`.
- **Исходники и RE-документация VISE 1.1.0:** `C:\Users\Gigabyte\.gemini\antigravity\brain\3d39fa55-1da8-4e16-ab75-9ccd9fcad3bb\scratch\vise-v1.1.0` (особенно `docs/custom-tex*`, `plugins/vise-textures/`, `plugins/vise-vfs/`).
- **Предыдущие отчёты (НЕ дублировать):** `re-parallel-A`, `re-parallel-E` (трупная кожа `ECS_04E726B0`), `re-parallel-K` (Audio API и PTFX).
- **Куда сохранить итоговый отчёт:** `C:\Users\Gigabyte\Documents\MultiTool\HomeChats\Chat\re-parallel-P-dgtex-local-blackout-lights-audio-1.0.2.1.md`.
- **Запреты:** НЕ запускать игру, НЕ менять файлы игры/VODKA/репозитория. Временные скрипты — `%TEMP%\gigatool\re_p\`.
- **Стандарт доказательности:** строго `[PROVEN]`, `[PROVEN: VISE]`, `[NOT FOUND]`, `[NEEDS LIVE CHECK]`.

---

## ЗАДАЧА (ПОЧЕМУ ЭТО НУЖНО МОДУ)
1. **Локальный блэкаут по районам (требование R07):** сейчас `GRAPHICS::_DISABLE_LODLIGHTS(true)` выключает свет по ВСЕЙ карте сразу. А по ТЗ v0.1 (§5): *«Отключение электричества в одном районе не должно автоматически остановить весь город. В обесточенном районе погасли светофоры, но на крыше мастерской горит фонарь, а соседний район живёт обычной жизнью»*.
2. **Визуал зомби и сюжетные браслеты (`.dgtex`):** узнать, как `vise-textures` позволяет подменять текстуры педов/декалей крови/браслетов (или нарисовать 3D-декали крови/следов) без правки `.rpf`.
3. **Настоящий безопасный звук:** в RE #K доказан ABI `_AUDIO_SOUND_SET_*`, `_AUDIO_ASSET_ITEM_*` и `PLAY_PAIN`, но **ни одного реального 32-битного хэша звука** пока не найдено. Нужны реальные, подтверждённые хэши звуков в 1.0.2.1!

---

## РАЗДЕЛ 1. Локальное освещение, уличные фонари, светофоры и прожекторы баз (R07)
Просканируй `natives.1.0.2.1.json` по `LIGHT`, `LAMP`, `EMISSIVE`, `BLACKOUT`, `ARTIFICIAL`, `TRAFFIC`, `SPOT`, `CORONA`, `FLARE`, `ELECTRIC`, `POWER` и дизассемблируй:
1. **Локальное отключение света vs глобальное:**
   - Какие есть нативы в `GRAPHICS::*` и `MISC::*` для управления искусственным светом (аналоги `SET_ARTIFICIAL_LIGHTS_STATE`, `SET_ARTIFICIAL_VEHICLE_LIGHTS_STATE`, `_DISABLE_LODLIGHTS`, световые зоны/кластеры)?
   - Дизассемблируй `GRAPHICS::_DISABLE_LODLIGHTS` (и любые смежные light-manager нативы): найди глобальную структуру менеджера уличного света (`CLODLights` / `CLightEntity` / `CStreetLight`). **Можно ли через память/хук или натив гасить уличные фонари ТОЛЬКО внутри заданного AABB/радиуса `(centerX, centerY, radius)`**, оставляя соседний район и фонари на базах выживших светящимися?! Если да — дай точные RVA, layout структуры и безопасную схему!
2. **Светофоры и вывески:**
   - Найди все нативы управления светофорами (`VEHICLE::*TRAFFIC*`, `OBJECT::*TRAFFIC*`, `PATH::*TRAFFIC*`, `GRAPHICS::*NEON*` / `*EMISSIVE*` — если есть). Как потушить светофоры на перекрёстке или перевести их в аварийный мигающий жёлтый?
3. **Свет на базах выживших и фонарик героя:**
   - Дизассемблируй стабы + impl для `GRAPHICS::DRAW_LIGHT_WITH_RANGE`, `GRAPHICS::DRAW_LIGHT_WITH_RANGEEX`, `GRAPHICS::DRAW_SPOT_LIGHT`, `GRAPHICS::DRAW_SHADOWED_SPOT_LIGHT` (или их 1.0.2.1 аналоги — проверь точное число ячеек, packed Vec3, цвета RGB `0..255` или `0..1`, range, intensity!).
   - Проверь, как работает фонарик на оружии или ручной фонарик в 1.0.2.1 (`WEAPON::SET_FLASH_LIGHT_*`, `GRAPHICS::DRAW_SPOT_LIGHT` от кости руки/камеры).

---

## РАЗДЕЛ 2. `vise-textures` (`.dgtex`), Декали крови/грязи и Нумерованные браслеты (Улика §3)
Изучи полностью `vise-v1.1.0/plugins/vise-textures/` и `docs/custom-tex*`:
1. Точный бинарный формат `.dgtex`, правила именования файлов в `mods/textures/`, инструменты конвертации PNG/DDS → `.dgtex` из `vise-v1.1.0/scripts/`.
2. Как `vise-textures` матчит текстуры в рантайме (по 32-битному/64-битному хэшу имени текстуры? Можно ли подменить конкретную текстуру, например blood decal / bruise / damagePack overlay / аксессуар-браслет на запястье, или текстуры привязаны к модели)?
3. **3D-декали на земле и стенах (`GRAPHICS::ADD_DECAL`):** найди в `natives.1.0.2.1.json` все `*DECAL*` нативы, дизассемблируй `ADD_DECAL`, `REMOVE_DECAL`, `REMOVE_DECALS_IN_RANGE` — вытащи **точный список валидных `decalType` (особенно лужи крови, брызги, гарь от взрыва, следы!)** и проверь NULL-safety!
4. **Проверка `PED::SET_PED_COMPONENT_VARIATION` / `PED::SET_PED_PROP_INDEX`:** можно ли на зомби из эпицентра вешать видимый аксессуар на запястье (часы/браслет, слот prop `6` или `7`?) для сюжетной улики «браслет с номером»? Проверь точный ABI и NULL-safety этих нативов в 1.0.2.1!

---

## РАЗДЕЛ 3. Реальные Audio-хэши 1.0.2.1, SoundSet / AssetItem и Безопасная 3D-речь без `CPedECS_C14`
В RE #K доказан ABI:
- `AUDIO::_AUDIO_SOUND_SET_CREATE` (`0x4B41572D497CC750`) → `0x04C0F6E0`
- `AUDIO::_AUDIO_SOUND_SET_SOUND_CREATE` (`0x89D2DB8B713E6164`) → `0x04C0F600 → 0x008634D0`
- `AUDIO::_AUDIO_ASSET_ITEM_CREATE` (`0x67CFF02EF5DC43A0`) → `0x04C0FA40 → 0x00864D90`
- `AUDIO::PLAY_AMBIENT_SPEECH_FROM_POSITION_NATIVE` (`0x12CC81BA129BFFE8`)

Проведи **глубокий поиск реальных звуковых хэшей и структур**:
1. Дизассемблируй `0x008634D0` (`_AUDIO_SOUND_SET_SOUND_CREATE`) и `0x00864D90` (`_AUDIO_ASSET_ITEM_CREATE`):
   - в какую таблицу/менеджер метаданных (`audMetadataManager`?) они ходят по `soundHash`?
   - **дай RVA этой глобальной аудио-таблицы и точный C++ SEH-дампер**, чтобы при запуске игры мы могли сдампить загруженные `soundSet`/`sound` хэши (или проверь, есть ли в `vise-v1.1.0` / `game_scarlett_master.exe` / незашифрованных конфигах готовые имена звуков UI: клики меню, уведомления, телефон, сирена, радиопомехи, взрыв, заправка!).
2. Дизассемблируй `AUDIO::PLAY_AMBIENT_SPEECH_FROM_POSITION_NATIVE` (`0x12CC81BA129BFFE8`):
   - **точный layout структуры `request`**, указатель на которую передаётся 3-й ячейкой (`+0x10`)!
   - подтверди на 100%, что она **НЕ обращается к `CPed` и `CPedECS_C14`** (значит, 100% защищена от крашей уровня `PLAY_PAIN` / `SET_PED_IS_DRUNK`!) и какие реальные `speechName`/`voiceName` хэши или строки можно передавать.
3. Проверь, есть ли в 1.0.2.1 нативы для **эмбиента тревоги / сирены воздушной тревоги / глушения городского шума** (`AUDIO::START_AUDIO_SCENE`, `STOP_AUDIO_SCENE`, `SET_AUDIO_FLAG`, `SET_AMBIENT_ZONE_STATE*`, `SET_STATIC_EMITTER_ENABLED`): точный ABI, NULL-safety и реальные имена флагов/сцен, найденные в бинарнике `.rdata` или VISE!

---

## ФОРМАТ ИТОГОВОГО ОТЧЁТА
1. Краткая сводка (возможен ли локальный блэкаут, как работают `.dgtex` и какие реальные звуки/декали доказаны).
2. Подробные таблицы ABI и RVA по разделам 1–3.
3. Реестр `[NOT FOUND]` и `[NEEDS LIVE CHECK]`.
4. **Готовый C++ блок `namespace zm::atmosphere_fx_audio_re`** (локальный свет/прожекторы, декали, браслет-проп, безопасный аудио-дампер/вызовы).
