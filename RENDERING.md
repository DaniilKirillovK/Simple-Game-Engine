# Рендер Simple Game Engine и реализация RHI

Движок использует общий код отрисовки сцены для DirectX 12 и Vulkan. `RenderSystem` выбирает объекты и подготавливает данные, `GpuRenderer` записывает команды через NVRHI, а `DeviceManager` из Donut создаёт устройство и управляет главным окном. В оконном режиме 3D-сцена рисуется в отдельную текстуру, которую ImGui выводит в панель Viewport.

```mermaid
flowchart TD
    ECS["World: камера, трансформы, свет и меши"] --> RS["RenderSystem: видимость и подготовка draw calls"]
    RS --> RA["IRenderAdapter → NvrhiRenderAdapter"]
    RA --> GPU["GpuRenderer: буферы, привязки и команды"]
    GPU --> RHI["NVRHI: IDevice, ICommandList, graphics pipeline"]
    RHI --> DX["Бэкенд D3D12"]
    RHI --> VK["Бэкенд Vulkan"]
    DX --> RT["Цветовая текстура и глубина сцены"]
    VK --> RT
    RT --> GUI["ImGui Viewport → swap chain"]
    RT --> TEST["Headless render test → сравнение с PNG"]
```

## 1. Где проходит граница RHI

RHI (Rendering Hardware Interface) предоставляет единый интерфейс к графическому устройству. В этом проекте реализацию RHI предоставляет **NVRHI**. Код движка определяет, что рисовать и какие ресурсы использовать. Реализации NVRHI выполняют операции через выбранный графический API.

| Слой | Ответственность |
|---|---|
| `World` и `RenderSystem` | Активная камера, источники света, список видимых мешей, сортировка и группировка команд. |
| `IRenderAdapter` | Интерфейс движка для передачи камеры, материала, света, мешей и отладочной геометрии. |
| `NvrhiRenderAdapter` | Хранит текущее состояние отрисовки, передаёт его в `GpuRenderer`, обслуживает ввод и интерфейс редактора. |
| `GpuRenderer` | Превращает данные сцены в ресурсы, привязки, состояние пайплайна и команды NVRHI. |
| NVRHI | Реализует фабрику ресурсов и пайплайнов, запись команд и привязку ресурсов для D3D12 и Vulkan. |
| Donut | Создаёт устройство и swap chain главного окна, ведёт оконный цикл и показывает готовый кадр. |

CMake подтягивает Donut с подмодулем NVRHI. Цель `engine_device` компилирует реализации `DeviceManager` для D3D12 и Vulkan и линкуется с обоими бэкендами NVRHI. Поэтому один `GameEngine.exe` поддерживает оба API. Флаги `--d3d12` и `--vulkan` выбирают бэкенд при запуске. [Конфигурация графики](cmake/Graphics.cmake) · [Выбор API](GameEngine.cpp)

Смена API доходит до `GpuRenderer::State::vulkan` через `Application` и `NvrhiRenderAdapter`. При инициализации Donut создаёт нужное устройство и возвращает `nvrhi::IDevice`. Выбор активной камеры, отсечение и подготовка draw calls в `RenderSystem` работают через один и тот же интерфейс. Отличия API остаются в создании устройства, компиляции шейдеров, бэкендах NVRHI и обслуживании swap chain. Для отделённых окон ImGui в проекте есть собственные реализации вывода через Vulkan и DXGI. [GpuRenderer](src/GpuRenderer.cpp) · [ViewportSwapChain](src/ViewportSwapChain.cpp)

### Какие операции выполняет RHI

| Операция в `GpuRenderer` | D3D12 | Vulkan |
|---|---|---|
| `IDevice::createBuffer()`, `createTexture()` | GPU-ресурсы D3D12 | Буферы и изображения Vulkan |
| `createGraphicsPipeline()` | Графический PSO, использующий root signature | Графический пайплайн с pipeline layout |
| `BindingLayout` и `BindingSet` | Описание доступных слотов и привязка ресурсов через механизмы D3D12 | Layout и наборы дескрипторов |
| `ICommandList::drawIndexed()` | `DrawIndexedInstanced()` с числом экземпляров из аргументов | `vkCmdDrawIndexed` |
| `ICommandList::drawIndexedIndirect()` | `ExecuteIndirect()` | `vkCmdDrawIndexedIndirect` |

`BindingLayout` описывает, **что шейдер может получить и в каком слоте**. `BindingSet` указывает, **какие конкретные ресурсы использовать**. `GraphicsPipeline` объединяет шейдеры, формат вершин, layout ресурсов, топологию, тест глубины, отсечение граней и blending. На draw call `GraphicsState` добавляет к этому framebuffer, наборы ресурсов, геометрию, viewport и scissor. [Создание привязок и пайплайна](src/GpuRenderer.cpp)

Для текстур, вершинных, индексных и indirect-буферов движок включает автоматический трекинг состояний NVRHI. Например, цветовая текстура участвует в записи как render target, а затем читается ImGui как shader resource. NVRHI отслеживает состояния и выдаёт необходимые переходы для выбранного API. [Настройка ресурсов](src/GpuRenderer.cpp)

## 2. Инициализация

1. `main()` разбирает аргументы и вызывает `Application::initialize()`. По умолчанию используется D3D12.
2. `Application` создаёт `NvrhiRenderAdapter`, который владеет `GpuRenderer`. В оконном режиме `GpuRenderer::initialize()` получает от Donut устройство, окно и swap chain.
3. `setupCommonResources()` создаёт command list, binding layout, volatile constant buffer, сэмплеры, белую запасную текстуру и буфер единичных матриц экземпляров. Также компилируются шейдеры `Overlay.vert` и `Overlay.frag`.
4. `resizeScene()` создаёт framebuffer сцены. Цветовая текстура имеет формат `RGBA8_UNORM`, глубина — `D32`. Цветовое вложение доступно ImGui как текстура.
5. Адаптер подключает GLFW и ImGui. Приложение регистрирует загрузчики мешей, текстур и шейдеров.
6. `GameplayState::onEnter()` создаёт `World` и регистрирует системы в порядке `Physics → Camera → Movement → Script → Transform → Render`. Конструктор `RenderSystem` сохраняет указатель на уже готовый адаптер.
7. `SceneSerializer` загружает стартовую сцену и её компоненты. По умолчанию это `assets/scenes/lava_platformer.json`. Переменная окружения `ENGINE_SCENE` переопределяет путь.

Меши-примитивы создаются по описанию в сцене. Для файловых мешей и текстур `AssetLoader` делегирует загрузку данных фоновым задачам, а основной поток обрабатывает готовые результаты через `pump()`. Пока меш помечен как неготовый, отрисовка его пропускает. [Инициализация приложения](src/Application.cpp) · [Создание мира](src/GameplayState.cpp) · [Загрузка сцены](src/Utils/Serialization/SceneSerializer.cpp) · [AssetLoader](src/Resources/AssetLoader.cpp)

## 3. Как проходит оконный кадр

1. `Application::run()` один раз передаёт функцию кадра в `NvrhiRenderAdapter::runFrames()`. В обычном режиме `GpuRenderer::run()` запускает цикл Donut до закрытия окна.
2. Donut вызывает `beforeFrame` в начале итерации. Колбэк разрешает продолжать рисовать видимое окно без фокуса. После успешного `BeginFrame()` Donut вызывает `beforeRender`.
3. `beforeRender` открывает command list, сбрасывает статистику и курсоры пулов буферов, очищает цвет и выставляет глубину `1.0`.
4. Колбэк вызывает переданную функцию `frame()`. Она обрабатывает ввод, обновляет мир и собирает интерфейс. **3D-отрисовка записывается внутри `World::update()`**, когда доходит очередь до `RenderSystem::update()`.
5. `Application::render()` вызывает отрисовку интерфейса. Viewport добавляет `ImGui::Image()` с текстурой сцены. `GpuRenderer::drawGui()` записывает отрисовку ImGui в framebuffer главного или отделённого окна.
6. `beforeRender` закрывает command list и отправляет его через `executeCommandList()`. Отделённые окна показываются через свои swap chain. Главное окно вызывает `Present()` в цикле Donut после возврата из колбэка.

[Цикл приложения](src/Application.cpp) · [Кадр GPU и колбэки](src/GpuRenderer.cpp) · [Панель Viewport](src/NvrhiRenderAdapter.cpp)

### Камера, трансформы и отсечение

`TransformSystem` обходит иерархию от родителей к детям и вычисляет `worldMatrix = parentWorldMatrix × localMatrix`. Локальная матрица составляется из переноса, вращения и масштаба. `RenderSystem` выбирает первую активную камеру, вычисляет `view` и `projection` с aspect ratio области сцены и собирает включённые источники света.

Затем система обходит пул `MeshRenderer`. Кандидату нужны включённая видимость, готовый меш, материал и трансформ. Для CPU frustum culling система вычисляет мировой AABB меша и проверяет его против шести плоскостей камеры. Если коробка полностью снаружи хотя бы одной плоскости, объект отбрасывается. Оставшиеся индексы сохраняются в `m_visibleRenderers`. Перекрытие поверхностей определяет depth test на GPU. [RenderSystem](src/Systems/RenderSystem.cpp) · [TransformSystem](src/Systems/TransformSystem.cpp) · [Frustum](src/Utils/Frustum.h)

### Сортировка, instancing и indirect draw

| Режим | Что записывается |
|---|---|
| Обычная отрисовка с выключенным instancing | По одному draw call на объект. В обычном режиме соседние непрозрачные объекты со стандартным `Default.frag` сортируются по паре шейдеров и материалу. Прозрачные объекты и объекты с нестандартным пиксельным шейдером сохраняют позиции в очереди. |
| Direct instancing | Совместимые объекты с одинаковым ключом меша и материала объединяются. CPU записывает один draw call на группу и передаёт `instanceCount` напрямую. |
| Indirect instancing | Группа та же. CPU записывает число индексов или вершин и число экземпляров в буфер аргументов. GPU читает его в `drawIndexedIndirect()` или `drawIndirect()`. |

У экземпляров общая геометрия и материал, а матрицы модели и нормалей лежат в отдельном structured buffer. Вершинный шейдер выбирает пару матриц по `SV_InstanceID`. Indirect-буфер хранит параметры самой команды. В текущем коде оба буфера заполняет CPU.

Instancing и indirect включены по умолчанию. **F2** переключает instancing, **F4** меняет способ передачи аргументов при включённом instancing, **F5** в режиме редактирования загружает демосцену. В `Statistics` доступны число отсечённых объектов, количество отправленных объектов и число команд каждого типа. [Подготовка draw calls](src/Systems/RenderSystem.cpp) · [Вызовы GPU](src/GpuRenderer.cpp) · [Настройки редактора](src/NvrhiRenderAdapter.cpp)

## 4. Что происходит с одним мешем на GPU

1. `ensureMesh()` при первом использовании создаёт GPU-буфер вершин `position / normal / uv` и при наличии индексов создаёт index buffer. Буферы кешируются по адресу меша.
2. Движок заполняет `DrawConstants` матрицами, положением камеры, цветами материала и параметрами света. В стандартный шейдер передаётся до восьми источников. Матрица нормалей вычисляется как `transpose(inverse(model))`, чтобы нормали преобразовывались корректно при неравномерном масштабе.
3. Рендерер выбирает пайплайн из кеша по типу прохода, паре шейдеров и формату цветового framebuffer. Для мешей используются треугольники, отсечение обратных граней, depth test `LessOrEqual`, запись глубины и alpha blending.
4. `Default.vert` переводит вершину из локальных координат в мировые, затем в clip-координаты. Позиция, нормаль и UV передаются дальше и интерполируются при растеризации.
5. `Default.frag` вычисляет цвет поверхности. Он берёт базовый цвет из текстуры или материала и прибавляет диффузный и зеркальный вклад от направленных, точечных и прожекторных источников. Результат с учётом depth test и blending попадает в цветовую текстуру сцены.

Это forward-рендер. Цвет вычисляется при отрисовке самой геометрии. У стандартной сцены нет отдельного прохода теней. Кроме мешей, есть проход отладочных линий в framebuffer сцены и проход ImGui в framebuffer окна. [Рендерер](src/GpuRenderer.cpp) · [Вершинный шейдер](Shaders/Default.vert) · [Пиксельный шейдер](Shaders/Default.frag)

## 5. Как работает рефлексия шейдеров

DXC компилирует один HLSL-исходник в **DXIL** для D3D12 или **SPIR-V** для Vulkan. `ID3D12ShaderReflection` читает данные рефлексии DXIL, а SPIRV-Reflect читает метаданные SPIR-V. Результат хранится в памяти рядом с GPU-хэндлом.

При первом создании пайплайна рефлексия сверяет входы вершинного шейдера и привязки VS и PS с описанием из C++. Для ресурса проверяются тип, слот, пространство и число дескрипторов. Для Vulkan учитываются смещения binding, используемые при компиляции DXC и в NVRHI.

| Ресурс сцены | HLSL / D3D12 | Vulkan, set 0 |
|---|---|---|
| `DrawConstants` | `b0` | binding `256` |
| `albedo` | `t0` | binding `0` |
| `instanceData` | `t1` | binding `1` |
| `linearSampler` | `s0` | binding `128` |

Layout и привязка значений заданы в C++. **Текущая рефлексия проверяет совместимость.** Например, если используемая `albedo` переедет с `t0` на `t2`, движок сообщит о несовпадении при создании пайплайна. [Извлечение и проверка метаданных](src/ShaderReflection.cpp) · [Общий HLSL-интерфейс](Shaders/Scene.hlsli) · [Привязки в рендерере](src/GpuRenderer.cpp)

## 6. Валидация, RenderDoc и тесты

**Валидация NVRHI.** Donut подключает штатную validation-обёртку устройства. В оконном режиме она включается с `--verify`, в headless render test включена всегда. Сообщения проходят через колбэк логирования и попадают в `engine.log`. Разметка GPU-команд включает `Scene Clear`, `Scene / Meshes`, `Debug Lines` и `ImGui`. Эти маркеры можно искать в Event Browser после захвата RenderDoc. [Валидация и маркеры](src/GpuRenderer.cpp)

**Оконный `--verify`.** Движок загружает стартовую сцену или сцену из `ENGINE_SCENE`. Первый проход работает с instancing при обычных настройках. Второй переключает instancing и indirect в OFF. Каждый проход захватывает один кадр, начиная с 60-го и после завершения загрузки ресурсов. Затем RGB-кадры сравниваются один раз, с нулевым допуском. Движок сохраняет PPM и сам завершает работу. Сортировка обычных draw calls в этом режиме отключена, чтобы второй проход служил сравнением для instancing. [Запуск двух проходов](src/NvrhiRenderAdapter.cpp) · [Захват и сравнение](src/GpuRenderer.cpp)

**`--render-test`.** Создаёт реальное устройство D3D12 или Vulkan без окна и фиксированный framebuffer 1280 × 720. Загружает `render_test.json`, добавляет шахматную текстуру двум объектам, рисует три кадра и считывает последний через staging texture. RGB сравнивается с отдельным PNG-эталоном выбранного API. Тест допускает максимальное отличие канала до 2 из 255, до 0,1% отличающихся пикселей и среднюю абсолютную ошибку до 0,2. Итог и метрики выводятся в консоль и `engine.log`. [RenderTest](src/RenderTest.cpp) · [Регистрация CTest](CMakeLists.txt)

## 7. Запуск и демонстрация

Из корня проекта в PowerShell:

```powershell
cd .\out\build\x64-release

.\GameEngine.exe --d3d12
.\GameEngine.exe --vulkan

.\GameEngine.exe --vulkan --verify
.\GameEngine.exe --render-test all --golden ..\..\..\tests\render\golden
```

Команды редактора запускаются по очереди. Для демонстрации границы RHI можно открыть одну сцену на D3D12 и Vulkan, затем показать выбор API в `GpuRenderer::initialize()` и общий путь `RenderSystem::update() → GpuRenderer::drawMeshInstanced() → NVRHI`. Этот проект реализует вариант ЛР с **готовым RHI**. В обоих бэкендах есть живой рендер сцены. Headless-тест также использует реальный GPU и проверяет результат через PNG-эталоны.
