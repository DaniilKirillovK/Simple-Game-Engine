# Проверка сборки GameEngine

## Запуск

1. В [Releases](https://github.com/DaniilKirillovK/Simple-Game-Engine/releases) откройте нужный тег. В Assets скачайте `GameEngine-win64.zip`. Архив с символами нужен только разработчику.
2. Распакуйте ZIP целиком в пустую папку с правом записи, например `C:\Games\Evacuation`. Для каждой версии используйте отдельную папку. Нужны Windows 10/11 x64, драйвер с поддержкой Direct3D 12 и Shader Model 6.0, Microsoft Visual C++ Redistributable x64 для Visual Studio 2022 или новее. Python 3.12 и компилятор шейдеров включены.
3. Откройте `GameEngine.exe` из этой папки. При запуске из PowerShell сначала перейдите в неё. Переменная окружения `ENGINE_SCENE` должна быть пустой. В журнале появится строка `Scene loaded successfully from: assets\scenes\ai_evacuation.json`.
4. Нажмите **Play**, затем **1** или **2**, чтобы отправить агентов к северной или южной площадке. **G** перемещает оранжевую стену, если проход свободен. Нажмите **Stop** и закройте окно. После штатного выхода останется `engine.log`, новый отчёт не появится.

## Интеграционный тест релизного пакета

Откройте PowerShell в корне репозитория. Нужен игровой ZIP, собранный с поддержкой `--release-test`.
Для архива из GitHub Releases укажите путь к скачанному файлу.

```powershell
.\scripts\test_release.ps1 -ZipPath "$env:USERPROFILE\Downloads\GameEngine-win64.zip"
$LASTEXITCODE
```

Для локальной сборки откройте PowerShell в корне проекта (обычный Windows PowerShell
подойдёт). `build_release.ps1` сам находит Visual Studio 2022, поднимает его окружение и
собирает движок; buildId задаётся автоматически, SHA берётся из git. Выполняйте команды
по очереди, переходя к следующей только после успешного завершения предыдущей.

```powershell
.\scripts\build_release.ps1            # buildId = local-<дата-время>, можно -BuildId demo-1
.\scripts\package_release.ps1
```

По умолчанию тест берёт `out/build/x64-relwithdebinfo/packages/GameEngine-win64.zip`.
Для двух прогонов на демо выполните следующие команды.

```powershell
.\scripts\test_release.ps1
$LASTEXITCODE
.\scripts\test_release.ps1 -RemoveAgentScript
$LASTEXITCODE
```

1. В первом прогоне ожидайте `Release test PASSED: north field 50/50` и код `0`.
2. Во втором прогоне скрипт удаляет `scripts/evacuation_agent.py` только во временной копии. Ожидайте `Release test FAILED: missing resource: scripts/evacuation_agent.py` и код `1`. Ключ можно сочетать с `-ZipPath`. Исходный ZIP остаётся целым.

Для каждого прогона скрипт создаёт новую папку в системном каталоге временных файлов,
распаковывает туда архив и запускает оттуда `GameEngine.exe --release-test`.
Движок загружает `assets/scenes/ai_evacuation.json` без графики, запускает Python из пакета и проверяет,
что 50 агентов находятся вне северной площадки. Затем он передаёт нажатие и отпускание клавиши **1**
в систему ввода. За 9000 шагов по 1/60 секунды игрового времени все 50 агентов должны получить
статус `Arrived` и оказаться внутри площадки. Проверка не требует окна или нажатий пользователя.

Скрипт ждёт завершения процесса до 60 секунд реального времени, проверяет код выхода и запись об успехе
в `engine.log`, затем удаляет временную папку. Вывод остаётся в консоли. Чтобы сохранить лог,
распакуйте ZIP вручную и запустите `.\GameEngine.exe --release-test` из этой папки.

В GitHub Actions шаг **Test evacuation from the release ZIP** запускается после упаковки при push
в `main`, `lab5-release` или `release_test`, при push тега `v*` и при ручном запуске, включая пробный.
Если проверка целого пакета завершается ошибкой, шаг публикации пропускается.

## Как получить отчёт

Запустите один экземпляр без отладчика. После загрузки сцены выберите в верхнем меню **Crash test** один из пунктов. Процесс аварийно завершится, несохранённые изменения пропадут. Для повтора сразу после загрузки той же сцены можно использовать команду из таблицы.

| Пункт меню | Команда в PowerShell | Код исключения |
| --- | --- | --- |
| Integer divide by zero | `.\GameEngine.exe --crash-test divide` | `0xC0000094` |
| Access violation | `.\GameEngine.exe --crash-test access` | `0xC0000005` |
| Assertion failure (отсутствует в v0.1.0) | `.\GameEngine.exe --crash-test assert` | `0xC0000420` |

Дождитесь завершения процесса. Рядом с EXE откройте `CrashReports\<reportId>\`. Передайте разработчику **всю папку** по закрытому каналу. Дамп может содержать данные из памяти процесса.

- `crash.dmp` содержит контекст исключения и потока.
- `engine.log` хранит журнал этого запуска, включая сцену и последнее действие.
- `report.txt` содержит идентификаторы отчёта и сборки, время UTC, SHA, код исключения и номер потока. Нулевые `dumpError` и `logError` означают успешную запись.

Для показа сначала проверьте штатный выход в новом релизе. Затем дважды вызовите один и тот же сбой в [v0.1.0](https://github.com/DaniilKirillovK/Simple-Game-Engine/releases/tag/v0.1.0). Для обоих дампов используйте EXE и PDB от v0.1.0.

## Как найти строку сбоя

1. Найдите релиз по значению `buildId` из `report.txt` в описании релиза. Первая часть ID до дефиса также соответствует номеру прогона в URL `https://github.com/DaniilKirillovK/Simple-Game-Engine/actions/runs/<run_id>`. Сверьте полный ID вместе с номером попытки и SHA.
2. Из этого релиза скачайте оба ZIP. Распакуйте их в отдельные каталоги `C:\Demo\bin` и `C:\Demo\symbols`. Сверьте `build.txt` в обоих каталогах с отчётом. Из корня клона выполните `git fetch --tags` и `git worktree add --detach C:\Demo\src <SHA>`, подставив SHA из отчёта.
3. Скопируйте полученный отчёт в `C:\Demo\report`. В PowerShell запустите CDB x64 из Debugging Tools for Windows (компонент Windows SDK).

```powershell
& "${env:ProgramFiles(x86)}\Windows Kits\10\Debuggers\x64\cdb.exe" `
    -z C:\Demo\report\crash.dmp -i C:\Demo\bin -y C:\Demo\symbols -srcpath C:\Demo\src `
    -lines -c ".reload /f GameEngine.exe; .exr -1; ~#s; ~#; .ecxr; kn; q"
```

4. В `.exr -1` смотрите `ExceptionCode`, в `~#` — аварийный поток (вторая часть `Id` после точки, в шестнадцатеричной записи). Команда `.ecxr` выбирает контекст исключения. В стеке `kn` найдите первый кадр `GameEngine!CrashReporter::` с именем функции, файлом `src/CrashReporter.cpp` и номером строки. Если видны только адреса, проверьте соответствие PDB и EXE.
5. Сверьте сцену и строку `Crash test:` в конце журнала. В той же версии повторите действие из таблицы. Сохраните оба каталога отчётов, откройте новый дамп той же командой с другим путём и сравните код, функцию и строку. Идентификаторы отчётов должны отличаться, номера потоков могут различаться.

## Как выпустить новую версию

1. Откройте [Actions → Windows build and release](https://github.com/DaniilKirillovK/Simple-Game-Engine/actions/workflows/windows.yml) и нажмите **Run workflow**.
2. Выберите ветку, например `main`, и введите свободную версию, например `0.1.1`. Префикс `v` добавляется автоматически.
3. Для пробного запуска отметьте **Только проверка**. В этом режиме сборка, упаковка и smoke-тест пакета выполняются без создания тега и публикации.
4. Нажмите **Run workflow**. Если проверочный режим выключен, после успешной упаковки GitHub создаст тег на выбранном коммите и опубликует оба ZIP в Releases.

Публикация через `git push origin vX.Y.Z` для локально созданного тега также сохраняется. Используйте один способ для каждой версии.

## Smoke-тест пакета

Сразу после упаковки workflow запускает `scripts/smoke_test.ps1` на `GameEngine-win64.zip` — до публикации релиза. Шаг называется **Smoke test release package**. Если пакет не запускается, сцена не загрузилась, процесс завершился аварийно или появился краш-репорт, шаг падает и релиз не публикуется.

Скрипты тестов работают и в Windows PowerShell 5.1, и в pwsh 7 (файлы в UTF-8 с BOM, упаковка/распаковка без зависящих от редакции конструкций).

Тест распаковывает ZIP во временную папку вне репозитория и проверяет:

1. в пакете есть обязательные файлы: `GameEngine.exe`, `build.txt`, модули, `python/python312.zip`, сцена `assets\scenes\ai_evacuation.json`, скрипт сцены и шейдеры;
2. движок запускается и пишет в `engine.log` строки `Scene loaded successfully from: assets\scenes\ai_evacuation.json` и `Entering main loop`;
3. окно закрывается штатно: процесс завершается с кодом `0`, в журнале есть `Main loop finished` и `Engine terminated`;
4. каталог `CrashReports` и файл `report.txt` не появились;
5. `buildId` и `sha` из `engine.log` совпадают с `build.txt` пакета.

Локально тест запускается после упаковки:

```powershell
.\scripts\package_release.ps1
.\scripts\smoke_test.ps1
```

Для разбора распакованную папку можно сохранить: `.\scripts\smoke_test.ps1 -KeepTemp`. При ошибке папка остаётся на месте, а скрипт печатает её путь и последние строки `engine.log`. Как и для ручного запуска, нужны Windows 10/11 x64, Direct3D 12 и Microsoft Visual C++ Redistributable x64.

## Интеграционный тест сбора краш-репорта

После smoke-теста workflow запускает `scripts/crash_report_test.ps1` на том же ZIP. Тест
распаковывает пакет во временную папку, запускает `GameEngine.exe --crash-test divide` и
проверяет: процесс завершился с кодом `0xC0000094`, появился свежий отчёт
`CrashReports\<reportId>`, `crash.dmp` — minidump с сигнатурой `MDMP`, `report.txt` содержит
reportId/buildId/sha/код исключения/поток, `buildId` совпадает с `build.txt` пакета, а копия
`engine.log` в отчёте хранит загрузку сцены и строку `Crash test: Integer divide by zero`.
Затем тест повторяется с `-DisableDump`: движок получает `ENGINE_NO_DUMP=1` и не пишет дамп —
проверка обязана завершиться с кодом 1, иначе шаг падает.

Локально после упаковки:

```powershell
.\scripts\crash_report_test.ps1                 # ожидаемый код 0
.\scripts\crash_report_test.ps1 -CrashKind access
.\scripts\crash_report_test.ps1 -DisableDump    # ожидаемый код 1
```

Полезные ключи: `-ZipPath <zip>` — проверить скачанный архив, `-KeepTemp` — сохранить
распакованную папку с отчётом.
