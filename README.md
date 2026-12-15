# ZeroSouls

[English](#english) | [Русский](#русский)

## English

A mod for **Dark Souls III** (Steam, 1.15.2.0 / 1.15.2.1): each specific enemy yields souls and
items only once per NG playthrough. Repeat kills work as usual but grant no rewards. NG+ and a new
character reset the restrictions.

### Rules

- **A specific enemy** means its spawn location, not the enemy type. The tracking key is
  `(map_id, entity_id)`. Ten identical mobs are ten different enemies.
- **The first kill** of a specific enemy is recorded in the state, and the reward stays vanilla:
  souls and drop chance as in the original game. If an item did not drop on the first kill, it
  cannot be obtained from that enemy again.
- **A repeat kill** of the same enemy (same character, same NG cycle) grants nothing: no items,
  no souls.
- **Dynamic enemies** — spawned by scripts/the creator and having no `entity_id` — never grant
  anything (no items, no souls).
- **A death not caused by the player** (falling, other enemies, a script) counts as the first kill:
  the reward is processed as in vanilla. If the game itself marks the death as "no reward" (for
  example, a forced death triggered by an event), the first kill is neither consumed nor recorded.
- **NG+**: when moving to the next cycle, tracking for the character is reset.
- **New character / new game**: tracking is reset if the character name in the save slot changed,
  the NG cycle changed, or playtime dropped almost to zero (a new character in the same slot).
  A playtime rollback after a crash or loading an older save does not reset progress.

### Installation

1. Copy `build\dinput8.dll` into the game folder:
   `...\Steam\steamapps\common\DARK SOULS III\Game` (next to `DarkSoulsIII.exe`).
2. Launch the game through Steam as usual.

The mod is built as a standalone DLL loaded by the game as a `dinput8.dll` proxy: the game imports
only `DirectInput8Create` from `dinput8.dll`, and our DLL forwards all exports to the system
`C:\Windows\System32\dinput8.dll`. There are no other dependencies and no installer.

**Uninstallation:** delete `dinput8.dll` from the game folder. Optionally delete
`%APPDATA%\ZeroSouls`.

**Important:**
- No other `dinput8.dll` (from another mod/proxy) may be present in the game folder.
- Play offline: the mod modifies game memory, and Dark Souls III online mode may treat this as
  tampering and issue a softban.
- The mod intentionally does not touch combat mechanics or bosses: bosses are regular enemies with
  an `entity_id`, and the first kill grants the vanilla reward.

### Files

- `%APPDATA%\ZeroSouls\state.ini` — state: one `[slotN]` section per save slot, containing the
  character name (hex UTF-16), NG cycle, playtime, and a list of `kill=MAP:ENTITY` entries (hex).
  The file is written atomically (`.tmp` + `MoveFileExW`). Deleting the file resets all tracking.
- `%APPDATA%\ZeroSouls\ZeroSouls.log` — mod log (rotated to `.old` after 2 MB).

If `%APPDATA%\ZeroSouls` cannot be created, the `ZeroSouls` folder next to the game is used instead.

### How it works

- Hook on the death setup function `DarkSoulsIII.exe+0x8936E0` (MinHook). After calling the
  original, the mod checks the enemy (`team == 6`), finds its `entity_id` via the `WorldChrMan`
  blocks (`world+0x8E0+b*0x138`: character set + `handle -> entity_id` mapping table) and the
  dynamic set (`world+0x68`), and reads `map_id` from `FieldArea`.
- If the enemy is new, the key `(map_id, entity_id)` is added to the character's state and the
  reward follows the vanilla path. If it is a repeat or dynamic enemy, bit `0x40` ("no reward for
  this death") is set in `ChrIns+0x1A0A`. The shared gate `+0x88CB50`, called by both the drop
  handler `+0x899370` and the souls payout `+0x8991B0`, then returns `true` and the reward is
  skipped.
- An additional hook on the drop handler `+0x899370` is needed for the drop-only path
  (`+0x888400 -> jmp +0x899370`), where the death setup function is not called. To avoid
  evaluating the normal path twice, the death hook remembers processed characters in a
  thread-local ring (1000 ms window).
- The character is identified by slot (`GameMan+0xA60`), name (`PlayerGameData+0x88`, UTF-16[17]),
  NG cycle (`GameDataMan+0x78`), and playtime (`GameDataMan+0xA4`). A background watcher takes a
  snapshot once per second and saves playtime; new kills are saved immediately after notification.
- Before installing hooks, the mod checks the `DarkSoulsIII.exe` version (1.15.2.0 and 1.15.2.1 are
  allowed) and that all byte patterns for functions/statics are found in the game image exactly
  once. On any mismatch, hooks are not installed and the reason is written to the log.
- Game memory is read through SEH-safe wrappers.

All RVAs/patterns refer to 1.15.2.0 and were verified against the game binary:

| What | RVA / pattern |
|---|---|
| death setup | `+0x8936E0` |
| drop handler | `+0x899370` |
| souls payout | `+0x8991B0` |
| "skip reward" gate | `+0x88CB50` |
| `WorldChrMan` static | `+0x477FDB8` (`4c 8b 3d ?? ?? ?? ?? 33 ff`) |
| `FieldArea` static | `+0x475ABD0` (`48 8b 05 ?? ?? ?? ?? 48 3b c7`) |
| `GameDataMan` static | `+0x47572B8` (`48 8b 15 ?? ?? ?? ?? 32 c0`) |
| `GameMan` static | `+0x475AC00` (`48 8b 05 ?? ?? ?? ?? 89 48 28 c3`) |

### Building

Visual Studio with MSVC x64 is required (verified with VS 18 Community).

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Clean
```

The script locates `VsDevCmd.bat` via `vswhere`, compiles the vendored MinHook and the sources from
`src\` with `/MT`, links `build\dinput8.dll` using `src\dinput8.def`, then prints the exports.
Expected exports: `DirectInput8Create`, `DllCanUnloadNow`, `DllGetClassObject`,
`DllRegisterServer`, `DllUnregisterServer`, `GetdfDIJoystick`.

Project structure:

- `src\proxy.cpp`, `src\dinput8.def` — `dinput8.dll` proxy;
- `src\dllmain.cpp` — entry point, initialization thread, and watcher;
- `src\game.*` — version check, pattern scanner, memory reads, and game structures;
- `src\state.*` — `state.ini` storage;
- `src\hooks.*` — death/drop hooks and first-kill logic;
- `src\paths.*`, `src\log.*` — paths and logging;
- `third_party\MinHook` — MinHook (BSD 2-Clause, see `THIRD_PARTY_NOTICES.md`).

### Diagnostics

After launching the game, `ZeroSouls.log` should contain:

```
DarkSoulsIII.exe version 1.15.2.0
pattern death setup (+0x8936E0): found at ... (RVA +0x8936E0)
...
hooks: death setup ... -> ... (original ...)
hooks: drop handler ... -> ... (original ...)
initialization complete; watching for character changes
```

During gameplay the log records events:

- `state: new character in slot ...` — character loaded for the first time;
- `death: first kill map=0x... entity=0x... ... -> reward allowed`;
- `death: repeat kill map=0x... entity=0x... ... -> reward suppressed`;
- `death: dynamic enemy (...) -> no drop, no souls`;
- `state: resetting slot ...` — reset on NG/name change/new character.

If the log contains `unsupported game executable version` or `pattern ...: not found`, hooks are
not installed — this is protection against an incompatible game build.

### Verification status

- MSVC build: no warnings or errors; exports verified with `dumpbin /exports`.
- `StateStore` self-test (first/repeat kill, reload from file, NG+, name change, playtime rollback
  after a crash, new character in the same slot, different character slots, corrupted/BOM file):
  all checks passed.
- Launching the licensed game 1.15.2.0 with the DLL installed: the DLL loaded as a proxy, the
  version was accepted, all 8 patterns were found at the exact RVAs, both hooks were installed,
  and the game reached the first-launch screen without errors.
- The in-game combat test (first/repeat kill, drops, dynamic enemies, NG+) must be performed
  manually using the checklist below: at build time there were no saves on the machine, and the
  game stopped at the first-launch EULA screen.

#### In-game test checklist

1. Create a character, reach the first enemy, kill it: the log should show
   `first kill ... reward allowed`, and souls should be awarded as usual.
2. Rest at a bonfire/reload, kill the same enemy again: `repeat kill ... reward suppressed`,
   souls do not increase, no items drop.
3. Kill another enemy of the same type: it should produce `first kill` (keyed by `entity_id`).
4. Kill an enemy that died not at the player's hands (e.g. pushed off / finished by another
   enemy): it should count as `first kill`.
5. Move to NG+: when the new cycle loads, the log should show
   `resetting slot ... (NG cycle changed)`, and enemies should grant first-kill rewards again.
6. Create a new character in the same slot with the same name: the log should show a
   playtime-based reset, and rewards should be available again.

### License

The mod's code is distributed without any warranty; MinHook is distributed under the BSD 2-Clause
license (see `THIRD_PARTY_NOTICES.md`). Dark Souls III is a trademark of Bandai Namco
Entertainment / FromSoftware; this project is not affiliated with them.

---

## Русский

Мод для **Dark Souls III** (Steam, 1.15.2.0 / 1.15.2.1): каждый конкретный противник даёт души и
предметы только один раз за прохождение в текущем цикле NG. Повторные убийства работают как обычно,
но награды не дают. В NG+ и на новом персонаже ограничения сбрасываются.

### Правила

- **Конкретный противник** — это место его появления, а не тип врага. Ключ учёта:
  `(map_id, entity_id)`. Десять одинаковых мобов — десять разных противников.
- **Первое убийство** конкретного противника записывается в состояние, а награда остаётся
  ванильной: души и шанс дропа как в оригинале. Если предмет при первом убийстве не выпал,
  повторно с этого противника его получить нельзя.
- **Повторное убийство** того же противника (тем же персонажем в том же цикле NG) не даёт ничего:
  ни предметов, ни душ.
- **Динамические враги** — заспавненные скриптами/создателем и не имеющие `entity_id` — не дают
  ничего никогда (ни предметов, ни душ).
- **Смерть не от рук игрока** (падение, другие враги, скрипт) считается первым убийством: награда
  обрабатывается как в ваниле. Если игра сама пометила смерть как «без награды» (например,
  принудительная смерть по событию), первое убийство не расходуется и не записывается.
- **NG+**: при переходе в следующий цикл учёт для персонажа сбрасывается.
- **Новый персонаж / новая игра**: учёт сбрасывается, если в слоте сохранения сменилось имя
  персонажа, сменился цикл NG или playtime вернулся почти к нулю (новый персонаж в том же слоте).
  Откат playtime после краша или загрузки более старого сейва прогресс не сбрасывает.

### Установка

1. Скопируйте `build\dinput8.dll` в папку игры:
   `...\Steam\steamapps\common\DARK SOULS III\Game` (рядом с `DarkSoulsIII.exe`).
2. Запустите игру через Steam как обычно.

Мод собран как standalone DLL, подгружаемая игрой как прокси `dinput8.dll`: игра импортирует из
`dinput8.dll` только `DirectInput8Create`, а наш DLL перенаправляет все экспорты в системный
`C:\Windows\System32\dinput8.dll`. Других зависимостей и установщика нет.

**Удаление:** удалите `dinput8.dll` из папки игры. При желании удалите `%APPDATA%\ZeroSouls`.

**Важно:**
- В папке игры не должно лежать другого `dinput8.dll` (другого мода/прокси).
- Играйте оффлайн: мод изменяет память игры, а онлайн-режим Dark Souls III может расценить это
  как вмешательство и выдать softban.
- Мод намеренно не трогает механику боя и боссов: боссы — обычные противники с `entity_id`,
  первое убийство даёт ванильную награду.

### Файлы

- `%APPDATA%\ZeroSouls\state.ini` — состояние: по секции `[slotN]` на слот сохранения, в ней имя
  персонажа (hex UTF-16), цикл NG, playtime и список `kill=MAP:ENTITY` (hex). Файл пишется
  атомарно (`.tmp` + `MoveFileExW`). Удаление файла сбрасывает весь учёт.
- `%APPDATA%\ZeroSouls\ZeroSouls.log` — лог работы мода (ротация в `.old` после 2 МБ).

Если `%APPDATA%\ZeroSouls` создать не удалось, используется папка `ZeroSouls` рядом с игрой.

### Как это устроено

- Хук на функцию настройки смерти `DarkSoulsIII.exe+0x8936E0` (MinHook). После вызова оригинала
  мод проверяет врага (`team == 6`), находит его `entity_id` по блокам `WorldChrMan`
  (`world+0x8E0+b*0x138`: набор символов + таблица соответствия `handle -> entity_id`) и
  динамическому набору (`world+0x68`), а также `map_id` из `FieldArea`.
- Если враг первый — ключ `(map_id, entity_id)` добавляется в состояние персонажа, награда идёт
  по ванильному пути. Если повторный или динамический — в `ChrIns+0x1A0A` выставляется бит `0x40`
  («нет награды за эту смерть»). Общий гейт `+0x88CB50`, который вызывают и обработчик дропа
  `+0x899370`, и начисление душ `+0x8991B0`, после этого возвращает `true`, и награда пропускается.
- Дополнительный хук на обработчик дропа `+0x899370` нужен для drop-only пути
  (`+0x888400 -> jmp +0x899370`), где функция настройки смерти не вызывается. Чтобы обычный путь
  не оценивался дважды, хук смерти запоминает обработанных персонажей в thread-local кольце
  (окно 1000 мс).
- Персонаж определяется по слоту (`GameMan+0xA60`), имени (`PlayerGameData+0x88`, UTF-16[17]),
  циклу NG (`GameDataMan+0x78`) и playtime (`GameDataMan+0xA4`). Фоновый watcher раз в секунду
  снимает снимок и сохраняет playtime; новые убийства сохраняются сразу после уведомления.
- Перед установкой хуков проверяется версия `DarkSoulsIII.exe` (допускаются 1.15.2.0 и 1.15.2.1) и
  что все байтовые паттерны функций/статиков находятся в образе игры ровно по одному разу.
  При любом несовпадении хуки не ставятся, а причина пишется в лог.
- Чтение памяти игры идёт через SEH-безопасные обёртки.

Все RVА/паттерны относятся к 1.15.2.0 и сверены с бинарником игры:

| Что | RVA / паттерн |
|---|---|
| death setup | `+0x8936E0` |
| drop handler | `+0x899370` |
| souls payout | `+0x8991B0` |
| гейт «пропустить награду» | `+0x88CB50` |
| `WorldChrMan` static | `+0x477FDB8` (`4c 8b 3d ?? ?? ?? ?? 33 ff`) |
| `FieldArea` static | `+0x475ABD0` (`48 8b 05 ?? ?? ?? ?? 48 3b c7`) |
| `GameDataMan` static | `+0x47572B8` (`48 8b 15 ?? ?? ?? ?? 32 c0`) |
| `GameMan` static | `+0x475AC00` (`48 8b 05 ?? ?? ?? ?? 89 48 28 c3`) |

### Сборка

Требуется Visual Studio с MSVC x64 (проверено на VS 18 Community).

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Clean
```

Скрипт находит `VsDevCmd.bat` через `vswhere`, компилирует вендоренный MinHook и исходники из
`src\` с `/MT` и линкует `build\dinput8.dll` по `src\dinput8.def`, затем печатает экспорты.
Ожидаемые экспорты: `DirectInput8Create`, `DllCanUnloadNow`, `DllGetClassObject`,
`DllRegisterServer`, `DllUnregisterServer`, `GetdfDIJoystick`.

Структура проекта:

- `src\proxy.cpp`, `src\dinput8.def` — прокси `dinput8.dll`;
- `src\dllmain.cpp` — точка входа, поток инициализации и watcher;
- `src\game.*` — проверка версии, паттерн-сканер, чтение памяти и структур игры;
- `src\state.*` — хранилище `state.ini`;
- `src\hooks.*` — хуки смерти/дропа и логика первого убийства;
- `src\paths.*`, `src\log.*` — пути и логирование;
- `third_party\MinHook` — MinHook (BSD 2-Clause, см. `THIRD_PARTY_NOTICES.md`).

### Диагностика

После запуска игры в `ZeroSouls.log` должны быть строки:

```
DarkSoulsIII.exe version 1.15.2.0
pattern death setup (+0x8936E0): found at ... (RVA +0x8936E0)
...
hooks: death setup ... -> ... (original ...)
hooks: drop handler ... -> ... (original ...)
initialization complete; watching for character changes
```

Во время игры в лог пишутся события:

- `state: new character in slot ...` — персонаж загружен впервые;
- `death: first kill map=0x... entity=0x... ... -> reward allowed`;
- `death: repeat kill map=0x... entity=0x... ... -> reward suppressed`;
- `death: dynamic enemy (...) -> no drop, no souls`;
- `state: resetting slot ...` — сброс при смене NG/имени/новом персонаже.

Если в логе `unsupported game executable version` или `pattern ...: not found`, хуки не
устанавливаются — это защита от несовместимой сборки игры.

### Статус проверки

- Сборка MSVC: без предупреждений и ошибок, экспорты проверены `dumpbin /exports`.
- Автотест `StateStore` (первое/повторное убийство, перезагрузка из файла, NG+, смена имени,
  откат playtime после краша, новый персонаж в том же слоте, слоты разных персонажей,
  битый/BOM файл): все проверки пройдены.
- Запуск лицензионной игры 1.15.2.0 с установленной DLL: DLL загрузилась как прокси, версия
  принята, все 8 паттернов найдены по точным RVA, оба хука установлены, игра дошла до экрана
  первого запуска без ошибок.
- Игровой тест боёв (первое/повторное убийство, дроп, динамические враги, NG+) нужно провести
  вручную по чек-листу ниже: на момент сборки на машине не было сохранений, а игра остановилась
  на экране пользовательского соглашения первого запуска.

#### Чек-лист игрового теста

1. Создать персонажа, дойти до первого врага, убить его: в логе `first kill ... reward allowed`,
   души начисляются как обычно.
2. Отдохнуть у костра/перезайти, убить того же врага снова: `repeat kill ... reward suppressed`,
   души не растут, предметы не выпадают.
3. Убить другого врага того же типа: для него должен быть `first kill` (ключ по `entity_id`).
4. Убить врага, умершего не от рук игрока (например, столкнуть/добить другим врагом): он должен
   засчитаться как `first kill`.
5. Перейти в NG+: при загрузке нового цикла в логе `resetting slot ... (NG cycle changed)`,
   враги снова дают награду за первое убийство.
6. Создать нового персонажа в том же слоте с тем же именем: в логе сброс по playtime, награда
   снова доступна.

### Лицензия

Код мода распространяется без каких-либо гарантий; MinHook распространяется по лицензии
BSD 2-Clause (см. `THIRD_PARTY_NOTICES.md`). Dark Souls III — торговая марка Bandai Namco
Entertainment / FromSoftware; проект не аффилирован с ними.
