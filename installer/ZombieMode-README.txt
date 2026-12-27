# ZombieMode v0.0.2-vise — Инструкция установки и проверки (ADR-001 · VISE + VODKA)

## Состав и требования
- **Целевая среда:** Windows 10/11 x64 · GTA VI `1.0.2.1` · VODKA `0.9.1`
- **Основной фреймворк (ADR-001):** **VISE v1.1.0+** (`vise_core.dll` + `xinput1_4.dll` + `vise-bundle.json` в каталоге `vodka.exe`).
- **Плагин мода:** `plugins\ZombieMode.asi` (статическая x64 сборка, без Python/компилятора/дополнительных DLL).
- **Собственные сохранения мода:** `%LOCALAPPDATA%\ZombieMode\Saves\<profile-id>\slot1..2\` (полностью отделены от кампании и сохраняются при удалении).
- **Журнал диагностики:** `%LOCALAPPDATA%\ZombieMode\Logs\vise_adapter.log`.

> ВАЖНО: Защита сохранений основной кампании (`SaveGuard` через VISE ABI 1.6 `register_hook` на `0x03E8EB30` и `0x04461180`) активна автоматически.
> В пользовательском запуске вход в мир остаётся заблокированным (fail-closed) до подтверждения условий B/C в изолированной одноразовой среде (`LARP_DATA_DIR=<одноразовая_папка>` + `ZM_ISOLATED_C_TEST=1`).

## Вариант 1 — Установщик ZombieMode-Setup.exe (рекомендуется)
1. Закройте игру и VODKA.
2. Запустите `ZombieMode-Setup.exe`, укажите `vodka.exe` (или `vodka-launcher.exe` рядом с `vodka.exe`).
3. Установщик проверит наличие совместимого **VISE** (`vise-bundle.json`, `vise_core.dll`, `xinput1_4.dll`):
   - Если VISE установлен — установит `plugins\ZombieMode.asi` без изменения чужих настроек.
   - Если VISE отсутствует — покажет инструкцию (VODKA → `Mods` → `VISE` либо официальный релиз `https://github.com/letilav0/VISE/releases/tag/v1.1.0`) и кнопку **«Проверить снова»**.
   - Если найдена старая диагностическая `mods\ZombieMode.dll` (от `v0.0.2-probe`), она будет безопасно переименована в `ZombieMode.dll.probe-disabled` для исключения двойной загрузки.

## Вариант 2 — Ручная установка (только если VISE v1.1.0 уже установлен)
1. Закройте игру и VODKA.
2. Скопируйте `ZombieMode.asi` в `<каталог vodka.exe>\plugins\ZombieMode.asi`.
3. Если ранее ставили `mods\ZombieMode.dll` из `v0.0.2-probe`, удалите её, чтобы избежать двойной загрузки.
4. Запустите VODKA; в игре нажмите `F8` (или пункт `Zombie Mode` в меню паузы) и проверьте `%LOCALAPPDATA%\ZombieMode\Logs\vise_adapter.log`.

## Откат и удаление
- Удалите `ZombieMode` через «Установка и удаление программ» Windows (или `unins000.exe` в `%LOCALAPPDATA%\ZombieMode\Uninstall\`) либо удалите `plugins\ZombieMode.asi` при закрытой игре.
- Удаление **не трогает** VISE, другие моды, файлы VODKA/игры и **сохраняет** ваши слоты в `%LOCALAPPDATA%\ZombieMode\Saves\`.
