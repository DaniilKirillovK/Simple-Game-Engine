# ЛР 5: smoke-тест релизного пакета и интеграционный тест краш-репорта

Документ описывает, как устроены тесты релизного пакета, как их прогонять локально и в CI,
как вручную проверить пакет перед приёмкой и как выглядит сценарий демо.

---

## 1. Что уже есть в репозитории (статус)

| Часть ТЗ | Где |
|---|---|
| CI: сборка, упаковка, публикация релизов | [.github/workflows/windows.yml](<../.github/workflows/windows.yml>) |
| Упаковка пакета и символов (два ZIP, buildId/SHA) | [scripts/package_release.ps1](<../scripts/package_release.ps1>) |
| Краш-репорт: minidump + лог + report.txt (reportId, buildId, sha, код исключения, поток) | [src/CrashReporter.cpp](<../src/CrashReporter.cpp>) |
| Кнопки и CLI тестовых сбоев | меню **Crash test**; `--crash-test divide\|access\|assert` |
| Инструкция для тестировщика | [CRASH_REPORTS.md](<../CRASH_REPORTS.md>) |
| **Smoke-тест релизного пакета (доп, 1 балл)** | [scripts/smoke_test.ps1](<../scripts/smoke_test.ps1>), шаг CI «Smoke test release package» |
| Интеграционный тест релизного пакета (доп, 1 балл) | [scripts/test_release.ps1](<../scripts/test_release.ps1>) + `--release-test` |
| **Интеграционный тест сбора краш-репорта (доп, 1 балл)** | [scripts/crash_report_test.ps1](<../scripts/crash_report_test.ps1>), шаг CI «Crash report integration test» |

Не закрыты (см. раздел 8): рендер-регрессия релизного пакета, автоматическая символизация,
индексированное хранилище символов, реплей игрового сбоя, Tracy в краш-репорте.

---

## 2. Локальный прогон всех тестов пакета

Все команды — из корня репозитория в любом PowerShell (Windows PowerShell 5.1 или pwsh 7).
Сборку делает [scripts/build_release.ps1](<../scripts/build_release.ps1>): сам находит
Visual Studio 2022, поднимает его окружение (cl.exe/ninja/cmake), подставляет buildId и
SHA из git и собирает пресет `x64-relwithdebinfo`.

### 2.1. Сборка релиза с идентификатором

```powershell
.\scripts\build_release.ps1                 # buildId = local-<дата-время>
.\scripts\build_release.ps1 -BuildId demo-1 # свой идентификатор
```

`buildId` и `sha` попадают в `build.txt`, в лог движка (`buildId=… sha=…`) и в каждый
краш-репорт. Сборка без них завершится ошибкой упаковки.

### 2.2. Упаковка

```powershell
.\scripts\package_release.ps1
```

Создаёт `out/build/x64-relwithdebinfo/packages/GameEngine-win64.zip` (пакет для запуска)
и `GameEngine-symbols.zip` (`GameEngine.pdb` + `build.txt`).

### 2.3. Smoke-тест пакета

```powershell
.\scripts\smoke_test.ps1
```

Что проверяет (по [smoke_test.ps1](<../scripts/smoke_test.ps1>)):
1. состав пакета: EXE, `build.txt`, DLL, `python/python312.zip`, сцена
   `assets\scenes\ai_evacuation.json`, скрипт сцены, шейдеры, есть `python/*.pyd`;
2. `build.txt` содержит `buildId` и `sha`;
3. движок запускается **из распакованной папки вне репозитория**, в `engine.log` появляются
   `Scene loaded successfully from: assets\scenes\ai_evacuation.json` и `Entering main loop`;
4. окно закрывается штатно: код `0`, в логе `Main loop finished` и `Engine terminated`;
5. каталог `CrashReports` и файл `report.txt` не появились;
6. `buildId`/`sha` в логе совпадают с `build.txt`.

Ожидаемый результат: `SMOKE TEST PASSED`, код `0`. Полезные ключи:
`-ZipPath <zip>` — проверить скачанный из Releases архив; `-KeepTemp` — сохранить распакованную
папку (по умолчанию удаляется); при ошибке папка остаётся и печатается хвост `engine.log`.

### 2.4. Интеграционный тест игрового сценария

```powershell
.\scripts\test_release.ps1
.\scripts\test_release.ps1 -RemoveAgentScript
```

Первый прогон: `Release test PASSED: north field 50/50`, код `0` — движок из ZIP без окна
гонится 9000 шагов по 1/60 с и все 50 агентов доходят до северной площадки.
Второй прогон: скрипт удаляет `scripts/evacuation_agent.py` из временной копии —
ожидается `Release test FAILED: missing resource: scripts/evacuation_agent.py`, код `1`.

### 2.5. Интеграционный тест сбора краш-репорта

```powershell
.\scripts\crash_report_test.ps1                 # PASS
.\scripts\crash_report_test.ps1 -CrashKind access
.\scripts\crash_report_test.ps1 -DisableDump    # ожидаемый FAIL (демо)
```

Что проверяет (по [crash_report_test.ps1](<../scripts/crash_report_test.ps1>)):
1. движок из распакованного ZIP запускается с `--crash-test divide` и **аварийно
   завершается** с ожидаемым кодом исключения (`0xC0000094` для divide, `0xC0000005` для
   access, `0xC0000420` для assert);
2. появляется **свежий** отчёт `CrashReports\<reportId>` (сравнивается со списком до запуска);
3. `crash.dmp` — настоящий minidump (сигнатура `MDMP`, размер > 1 КБ);
4. `report.txt` содержит `reportId`, `timeUtc`, `buildId`, `sha`, код исключения, аварийный
   поток и нулевые `dumpError`/`logError`;
5. `buildId` и `sha` отчёта совпадают с `build.txt` пакета;
6. копия `engine.log` в отчёте содержит загрузку сцены и строку последнего действия
   (`Crash test: Integer divide by zero` и т. п.).

`-DisableDump` выставляет дочернему процессу `ENGINE_NO_DUMP=1` ([CrashReporter.cpp](<../src/CrashReporter.cpp>)
пропускает запись дампа): отчёт и лог сохраняются, но `crash.dmp` отсутствует — тест
честно падает с кодом `1`. Это демо «провала проверки при отключённом сохранении дампа».

---

## 3. CI (GitHub Actions)

Workflow `Windows build and release` ([windows.yml](<../.github/workflows/windows.yml>))
запускается при push в `main`/`lab5-release`/`release_test`, при push тега `v*` и вручную
(`workflow_dispatch`, включая пробный режим «Только сборка, упаковка и тест»).

Шаги: сборка MSVC+Ninja (RelWithDebInfo, `BUILD_ID = run_id-run_attempt`) →
**Package scene and symbols** → **Smoke test release package** →
**Crash report integration test** (положительный прогон должен дать `0`, прогон с
`-DisableDump` — `1`, иначе шаг падает) → **Publish both archives** (только для тега или
ручного запуска без dry-run). Если любой тест упал — публикации не будет.

Два релиза из разных коммитов с изменением в компилируемом коде обязательны по ТЗ:
`v0.1.0` (две кнопки сбоя) и более новый (добавлена `Assertion failure`).

---

## 4. Гайд ручной проверки пакета (перед приёмкой)

### 4.1. Штатный запуск (обязательный критерий «запуск из чистой папки»)

1. В [Releases](https://github.com/DaniilKirillovK/Simple-Game-Engine/releases) откройте
   нужный тег, скачайте `GameEngine-win64.zip`.
2. Распакуйте **целиком** в пустую папку с правом записи (не в репозиторий!), например
   `C:\Games\Evacuation-v1`. Отдельная папка для каждой версии.
3. Откройте PowerShell в этой папке и запустите `.\GameEngine.exe`. Требования: Windows
   10/11 x64, Direct3D 12 (Shader Model 6.0), VC++ Redistributable x64; Python 3.12 и
   компилятор шейдеров уже внутри пакета.
4. Проверьте в `engine.log` (появится рядом с EXE):
   `Scene loaded successfully from: assets\scenes\ai_evacuation.json` и
   `buildId=… sha=…`.
5. Нажмите **Play**, затем **1** или **2** — агенты идут к площадке; **G** двигает стену,
   если проход свободен. **Stop**, закройте окно (крестик).
6. В логе должны быть `Main loop finished` и `Engine terminated`; каталога `CrashReports`
   быть **не должно**. Нет отчёта — штатный выход подтверждён.

### 4.2. Получение краш-репорта (критерий «отчёт от тестировщика»)

1. Запустите пакет, дождитесь сцены, в меню **Crash test** выберите
   `Integer divide by zero` (или из PowerShell: `.\GameEngine.exe --crash-test divide`).
2. Процесс аварийно завершится. Рядом с EXE появится `CrashReports\<reportId>\`:
   `crash.dmp`, `engine.log` (копия журнала запуска), `report.txt`
   (reportId, время UTC, buildId, sha, код исключения, поток; `dumpError=0`, `logError=0`).
3. Передайте разработчику **всю папку отчёта**. Повторите сбой — получите второй отчёт с
   другим `reportId`; оба сохраняются (критерий стабильности).

### 4.3. Разбор дампа (критерий «найти место сбоя»)

Полные шаги с командой cdb — в [CRASH_REPORTS.md](<../CRASH_REPORTS.md>), раздел
«Как найти строку сбоя». Коротко: найдите релиз по `buildId` из `report.txt` → скачайте из
него оба ZIP → `cdb -z crash.dmp -i <bin> -y <symbols> -srcpath <исходники по SHA> -lines -c "…; .exr -1; .ecxr; kn; q"`
→ ожидаемый кадр: `GameEngine!CrashReporter::divideByZero` с файлом `src/CrashReporter.cpp`
и номером строки.

---

## 5. Сценарий демо на приёмке

1. **Новый релиз**: запуск из чистой папки → сцена реагирует на ввод (Play, 1/2, G) →
   штатный выход без краш-репорта.
2. **Ранний релиз (v0.1.0)**: преподаватель вызывает сбой, передаёт отчёт → команда находит
   релиз по `buildId`, скачивает пакет+символы, показывает `ExceptionCode`, аварийный поток
   и символизированный стек с файлом и строкой.
3. **Повтор сбоя** в том же релизе: второй отчёт с другим `reportId`, тот же код исключения
   и место в коде; оба отчёта лежат рядом.
4. **Допы**: показать зелёные прогоны CI (smoke + краш-интеграция + игровой интеграционный
   тест) и провал краш-теста с `-DisableDump`; провал игрового теста после удаления
   `scripts/evacuation_agent.py` из копии пакета.

---

## 6. Как выпустить второй релиз (для приёмки)

1. [Actions → Windows build and release](https://github.com/DaniilKirillovK/Simple-Game-Engine/actions/workflows/windows.yml) → **Run workflow**.
2. Ветка — `main`, версия — например `0.2.0` (префикс `v` добавляется сам), **Только
   проверка** — выключить.
3. Workflow соберёт коммит, упакует, прогонит все тесты, создаст тег `v0.2.0` и опубликует
   оба ZIP в Releases с описанием (buildId, SHA, ссылка на Actions).
4. Проверьте в Releases: оба Assets, в описании `buildId=…`, `SHA=…`, ссылка на прогон;
   в `v0.2.0` меню Crash test содержит `Assertion failure` (в `v0.1.0` её нет).
   Альтернатива: `git push origin v0.2.0` после локального тега (см. CRASH_REPORTS.md).

---

## 7. Быстрые команды (шпаргалка)

Скрипты работают и в **Windows PowerShell 5.1** (Developer PowerShell for VS 2022), и в
**pwsh 7** — файлы сохранены в UTF-8 с BOM, упаковка и распаковка не используют
тип-литералы, зависящие от редакции. В 5.1 перед первым запуском в сессии может
понадобиться `Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass`.

```powershell
# Полный локальный цикл (любой PowerShell, из корня репозитория):
.\scripts\build_release.ps1
.\scripts\package_release.ps1
.\scripts\smoke_test.ps1
.\scripts\test_release.ps1
.\scripts\test_release.ps1 -RemoveAgentScript   # ожидаемый код 1
.\scripts\crash_report_test.ps1
.\scripts\crash_report_test.ps1 -DisableDump     # ожидаемый код 1
```

## 7.1. Результаты строгой локальной проверки (24.12.2026)

Сборка `x64-relwithdebinfo` (buildId=`local-smoke-20261224`, sha=`b8e6216`), тулчейн
VS 2022, упаковка и все четыре прогона выполнены на этой машине:

| Прогон | Результат |
|---|---|
| `package_release.ps1` | ✅ `GameEngine-win64.zip` (26.7 МБ), `GameEngine-symbols.zip` (19.8 МБ, внутри `GameEngine.pdb` 77.9 МБ + `build.txt`) |
| `smoke_test.ps1` | ✅ `SMOKE TEST PASSED`, код 0: ZIP распакован в `%TEMP%` вне репозитория, сцена загружена (64 сущности), `Main loop finished`/`Engine terminated`, `CrashReports` не появился, buildId/sha совпали. Графика: D3D12, RTX 3080 Laptop |
| `test_release.ps1` | ✅ `Release test PASSED: north field 50/50`, код 0 |
| `test_release.ps1 -RemoveAgentScript` | ✅ ожидаемый провал: `Release test FAILED: missing resource: scripts/evacuation_agent.py`, код 1 |
| `crash_report_test.ps1` | ✅ `CRASH REPORT TEST PASSED`, код 0: код завершения `0xC0000094`, свежий отчёт `CrashReports\…`, `crash.dmp` 163 КБ (сигнатура MDMP), `report.txt` с reportId/exception/threadId/buildId/sha, `dumpError=0`, `logError=0`, buildId совпал с пакетом, в копии лога есть загрузка сцены и `Crash test: Integer divide by zero` |
| `crash_report_test.ps1 -DisableDump` | ✅ ожидаемый провал: `ENGINE_NO_DUMP=1` → отчёт есть, `dumpError=5`, `crash.dmp` отсутствует → тест падает с кодом 1 |

Замечания, исправленные при проверке: `package_release.ps1` не работал в PowerShell 5.1
(сборка `System.IO.Compression` не загружалась и тип `ZipArchive` резолвился на этапе
парсинга) — переписано на `New-Object`/`CreateEntry`; распаковка в трёх тестах заменена
на `Expand-Archive`; все четыре скрипта переведены в UTF-8 с BOM. В CI (pwsh 7) поведение
не изменилось.

---

## 8. Что осталось не закрыто из допов ЛР 5

| Доп | Баллы | Примечание |
|---|---|---|
| Рендер-регрессия релизного пакета | 2 | есть `--render-test` и [run_render_test.ps1](<../scripts/run_render_test.ps1>), но они гоняют x64-debug из репозитория, а не ZIP релиза |
| Автоматическая символизация стека (скрипт 0/1) | 1 | в CRASH_REPORTS.md только ручные команды cdb |
| Индексированное хранилище символов (SymStore) | 2 | не делалось |
| Воспроизведение игрового сбоя (реплей) | 3 | не делалось |
| Tracy в краш-репорте | 1 | не делалось |
