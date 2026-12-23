# Проверка сборки GameEngine

## Запуск

1. В [Releases](https://github.com/DaniilKirillovK/Simple-Game-Engine/releases) откройте нужный тег. В Assets скачайте `GameEngine-win64.zip`. Архив с символами нужен только разработчику.
2. Распакуйте ZIP целиком в пустую папку с правом записи, например `C:\Games\Evacuation`. Для каждой версии используйте отдельную папку. Нужны Windows 10/11 x64, драйвер с поддержкой Direct3D 12 и Shader Model 6.0, Microsoft Visual C++ Redistributable x64 для Visual Studio 2022 или новее. Python 3.12 и компилятор шейдеров включены.
3. Откройте `GameEngine.exe` из этой папки. При запуске из PowerShell сначала перейдите в неё. Переменная окружения `ENGINE_SCENE` должна быть пустой. В журнале появится строка `Scene loaded successfully from: assets\scenes\ai_evacuation.json`.
4. Нажмите **Play**, затем **1** или **2**, чтобы отправить агентов к северной или южной площадке. **G** перемещает оранжевую стену, если проход свободен. Нажмите **Stop** и закройте окно. После штатного выхода останется `engine.log`, новый отчёт не появится.

## Как получить отчёт

Запустите один экземпляр без отладчика. После загрузки сцены выберите в верхнем меню **Crash test** один из пунктов. Процесс аварийно завершится, несохранённые изменения пропадут. Для повтора сразу после загрузки той же сцены можно использовать команду из таблицы.

| Пункт меню | Команда в PowerShell | Код исключения |
| --- | --- | --- |
| Integer divide by zero | `.\GameEngine.exe --crash-test divide` | `0xC0000094` |
| Access violation | `.\GameEngine.exe --crash-test access` | `0xC0000005` |
| Assertion failure (с v0.5.1) | `.\GameEngine.exe --crash-test assert` | `0xC0000420` |

Дождитесь завершения процесса. Рядом с EXE откройте `CrashReports\<reportId>\`. Передайте разработчику **всю папку** по закрытому каналу. Дамп может содержать данные из памяти процесса.

- `crash.dmp` содержит контекст исключения и потока.
- `engine.log` хранит журнал этого запуска, включая сцену и последнее действие.
- `report.txt` содержит идентификаторы отчёта и сборки, время UTC, SHA, код исключения и номер потока. Нулевые `dumpError` и `logError` означают успешную запись.

Для показа сначала проверьте штатный выход в [v0.5.1](https://github.com/DaniilKirillovK/Simple-Game-Engine/releases/tag/v0.5.1). Затем дважды вызовите один и тот же сбой в [v0.5.0](https://github.com/DaniilKirillovK/Simple-Game-Engine/releases/tag/v0.5.0). Для обоих дампов используйте EXE и PDB от v0.5.0.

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
