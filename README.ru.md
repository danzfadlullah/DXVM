# DXVM

**DirectX в Vulkan для Mali.** ICD Vulkan-on-Vulkan, который позволяет DXVK работать на GPU Mali, для Winlator и Bannerlator.

[![Release](https://img.shields.io/github/v/release/danzfadlullah/DXVM?label=release)](https://github.com/danzfadlullah/DXVM/releases)
[![License](https://img.shields.io/github/license/danzfadlullah/DXVM?label=license)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-Android%20arm64-555)](docs/device-probe.txt)
[![DXVK](https://img.shields.io/badge/DXVK-3.1.1-478AD6)](https://github.com/doitsujin/dxvk)

[English](README.md) · [Bahasa Indonesia](README.id.md) · [中文](README.zh.md) · [العربية](README.ar.md) · **Русский** · [हिन्दी](README.hi.md)

[Что это](#что-это) · [Статус](#статус) · [Быстрый старт](#быстрый-старт) · [Поддержка](#поддержка) · [Что покрывается](#что-покрывается) · [Известные ограничения](#известные-ограничения)

## Что это

DXVM находится между DXVK и настоящим драйвером Mali. Он закрывает функции Vulkan, которые Mali не предоставляет, например блочно-сжатые текстуры, clip и cull distance, dual-source blend и multi-viewport, а остальное передаёт драйверу. Вывод идёт через Mesa X11 WSI (по умолчанию программный путь; нативный AHardwareBuffer включается через `DXVM_WSI_AHB=1`).

DXVM не является Vulkan layer. Loader видит его как ICD, а DXVM передаёт работу настоящему драйверу.

![Вызовы D3D9, D3D11, D3D12 или OpenGL из игры Windows преобразуются в Vulkan, проходят через DXVM ICD и достигают драйвера Mali или PanVK](docs/architecture-final.svg)

## Статус

**v0.6.1**: текущий релиз (линия поддержки DXVK 2.x/3.x).

- **Нативные объекты синхронизации (v0.5.20).** `VkSemaphore` и `VkFence` теперь являются объектами Mesa, принадлежащими DXVM, чья постоянная синхронизация опирается на нижестоящий семафор или забор (этап 1 в `docs/architecture-native-driver.md`). Mesa WSI прикрепляет свой временный объект к собственным объектам DXVM, поэтому acquire-семафор сигнализируется нативно, а ручной сигнал больше не нужен. Преобразование отправки проксирует нижестоящие дескрипторы и отбрасывает ожидания на временных объектах WSI, которые означают «уже просигнализировано». Проверено на PanVK (DX9 32/0, DX11 69/3) и на Mali blob без регрессий по отдельным тестам относительно базы v0.5.15.
- **Поддержка внешнего драйвера (PanVK) остаётся экспериментальной (v0.5.20).** С нижестоящим PanVK DXVM теперь достигает результатов-native baseline (BCnBench DX9 32/0, DX11 69/3, DX12 93/1), но путь остаётся экспериментальным: текстуры BC и создание трубопроводов опираются на нативные пути PanVK через сквозной проход DXVM (шейдерные проходы для Mali, сброс дескрипторов и защита конвейера DX9 остаются привязанными к драйверам, которым они нужны), реклама расширений фильтруется до разрешённого Android набора времени выполнения, чтобы строгие нижестоящие Mesa-драйверы принимали создание устройства, а acquire-семафор WSI сигнализируется нативно через собственные sync-объекты DXVM. Ожидайте шероховатости на путях, специфичных для PanVK (например, медленная первая холодная компиляция в процессе); основной проверяемой целью остаётся Mali blob.
- **Старый путь pure отремонтирован (v0.5.18).** Путь BCn `pure` (декодирование CPU в RGBA8) теперь корректно обрабатывает BC6H/BC7, нечётные размеры и 3D загрузки; представления BC7 sRGB попадают в формат sRGB. Остаются только особенности pure: тесты `lifecycle`/`image_to_image` падают.
- **Селектор путей BCn (v0.5.17).** `DXVM_BCN_PATH=full|pure` выбирает путь эмуляции (по умолчанию `full`). Старые псевдонимы `DXVM_BCN_LEGACY=1` (=pure) и `DXVM_NO_ARRAY_RGBA=1` (=full) продолжают работать.
- **Массивы/3D текстуры BCn по умолчанию маршрутизируются в RGBA8 (v0.5.16).** Выборка из ASTC-изображений с массивами возвращает ноль на Mali blob, а послойная выборка SRV массивов BC остаётся чёрной во всех формах; поэтому массивы/3D текстуры BC теперь декодируются в RGBA8 (отключение: `DXVM_NO_ARRAY_RGBA=1`). Выборка полных массивов SRV работает корректно; 2D текстуры BCn сохраняют полное перекодирование в ASTC.
- **DX9 больше не падает на конвейерах FFP/инстансинга (v0.5.15).** Конвейеры DXVK-D3D9 с фиксированными функциями и множеством фиктивных атрибутов на привязке с частотой экземпляров роняли компилятор Mali; обёртка теперь корректно отклоняет именно эту сигнатуру (отключение: `DXVM_NO_DX9_PIPE_GUARD=1`), поэтому набор DX9 завершается с падением отдельных тестов, а не всего процесса. DX11/DX12 не затронуты.
- **DXVK 3.1.1 работает на Mali.** Игры D3D11 и D3D9 запускаются, рисуются и выводятся на экран. Проверено с [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 (DX11 и DX9) и Need for Speed Most Wanted Black Edition (D3D9).
- **Текстуры BCn теперь корректно сэмплируются на Mali (v0.5.14).** Сквозное сэмплирование BC в ASTC проверено через BCnBench DX11 (BC1/2/3/4/6H/7). Исправление: обёртка заново издаёт отслеживаемые дескрипторы uniform-buffer непосредственно перед графическими bind, компенсируя снимок дескрипторов драйвера Mali при bind.
- **Поддержка BCn сообщается через `vkGetPhysicalDeviceFormatProperties2`**, где DXVK 2.x/3.x спрашивает поддержку блочно-сжатых форматов.
- **sRGB-views для BCn сохраняются.** D3D9 включает sRGB через sampler state на ресурсе UNORM. Перезапись ASTC теперь хранит форматы view UNORM и sRGB и переводит запрошенный view, поэтому декодирование sRGB снова работает.
- **Запросы раскладки maintenance5 эмулируются.** В блобе Mali отсутствует `vkGetDeviceImageSubresourceLayoutKHR`, который DXVK 3.x вызывает без проверки на NULL для DIRECT-текстур; теперь wrapper отвечает на него через временное изображение. Это исправило крэш в Naruto Storm 3 (DX11). Релизный пакет также проходит strip и собирается с `-Os` (около 4.9 MB).
- **Direct3D 12 работает через vkd3d-proton.** Создание устройства FL 12.1 на Mali проходит успешно: wrapper предоставляет поверхность, жёстко требуемую vkd3d-proton (делитель вершинных атрибутов, push-дескрипторы, индексация дескрипторов с лимитом update-after-bind в 1 млн), и эмулирует push-дескрипторы. Проверено набором DX12 в BCnBench; мешейдерные шейдеры и рейтрейсинг на этом ГП не поддерживаются.
- **Хотите проверить сами?** Возьмите [BCnBench](https://github.com/danzfadlullah/BCnBench): бенчмарк BCn-текстур, использованный для проверок DX9/DX11 выше.
- **`VK_KHR_present_wait` отключён по умолчанию**, потому что blob Mali падает в `vkWaitForPresentKHR`. Задайте `NO_PRESENT_WAIT=0`, чтобы включить его снова.
- **Исправление аспекта stencil в `vkCmdPipelineBarrier2`**, а также более широкое перенаправление maintenance5/6, нужное DXVK 2.x/3.x.
- **Чтение загрузок BCn идёт через собственную карту приложения**, а staging-буферы уничтожаются только после опустошения очереди. Это убрало периодическое повреждение текстур под DXVK 3.1.1.
- Проверенный путь DXVK 1.10.3 по-прежнему работает.

### Пути эмуляции BCn

DXVM эмулирует текстуры BCn на Mali, который не поддерживает BC, преобразуя их при загрузке. `DXVM_BCN_PATH` выбирает стратегию (по умолчанию `full`); старые алиасы `DXVM_BCN_LEGACY=1` (= `pure`) и `DXVM_NO_ARRAY_RGBA=1` (= `full`) продолжают работать:

| Путь | Как работает | Преимущества | Недостатки |
|---|---|---|---|
| `full` (по умолчанию) | Каждая текстура BCn перекодируется в ASTC 4x4 при загрузке (BC6H в ASTC HDR). | Наименьший объём памяти (16 байт на блок 4x4, как у BCn); скорость выборки нативного ASTC; выборка полных массивов SRV работает. | Послойная выборка SRV массивов BC и объёмная 3D выборка возвращают чёрный/мусор на Mali blob (см. Известные ограничения). |
| `pure` | Каждая текстура BCn декодируется в RGBA8 на CPU (RGBA16F для BC6H); ASTC нигде не используется. | Точное декодирование без потерь перекодирования (краевой артефакт BC5 исчезает); работает там, где путь ASTC недоступен. | Наибольший объём памяти (64 байта на блок 4x4, 128 для BC6H); остаются особенности старого пути (тесты `lifecycle`/`image_to_image` падают). |

Проверенное устройство: Mali-G615 MC2 (`vendorID 0x13b5`, `deviceID 0xb8a31030`), драйвер `v1.r44p1-01eac0...`, Vulkan 1.3.247 через WineVulkan. DXVK и HUD видят устройство как `DXVM(Mali-G615 MC2) 0.6.1`.

*DXVM в настоящее время протестирован только на устройстве, указанном выше. Результаты на других ГП Mali или версиях драйверов могут отличаться и их следует считать экспериментальными; сообщайте о своих наблюдениях.*

## Быстрый старт

1. Скачайте `dxvm-v0.6.1.tzst` со страницы [Releases](https://github.com/danzfadlullah/DXVM/releases).
2. Импортируйте его в Wrapper Manager приложения или распакуйте `usr/` в корень imagefs контейнера.
3. Выберите **DXVM** как Vulkan wrapper для контейнера или игры.

<details>
<summary>Содержимое пакета</summary>

```text
usr/lib/libvulkan_wrapper.so
usr/lib/libdxvm_wsi_layer.so        # неактивен; переменные layer не нужны
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json
```

</details>

## Поддержка

| DXVK | D3D9 | D3D11 | D3D12 |
|---|---|---|---|
| 3.1.1 | проверено | проверено | проверено (vkd3d) |
| 1.10.3 | проверено | проверено | не поддерживается |

DXVK 3.1.1 проверен с [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 и NFS Most Wanted. DXVK 1.10.3 остаётся на своём проверенном пути.

## Что покрывается

| Область | Стратегия |
|---|---|
| BC1 до BC7 | Перекодирование BCn в ASTC 4x4 через путь basisu; старый путь compute shader включается через `DXVM_BCN_LEGACY=1` |
| Запрос поддержки BCn | `vkGetPhysicalDeviceFormatProperties2` переводится из BCn в ASTC, чтобы DXVK 2.x/3.x видел поддержку |
| sRGB-views для BCn | ASTC sRGB view поверх образа UNORM хранится как совместимый формат view |
| `dualSrcBlend` | Переписывается в single-source факторы с глубоко скопированным состоянием |
| `fillModeNonSolid` | Режимы line и point сводятся к fill |
| `multiViewport` | Количество ограничивается во время команды |
| `shaderClipDistance` / `shaderCullDistance` | Объявляются для DXVK 1.10.3 (обязательно) и понижаются через пропатченный SPIRV-Tools |
| `VK_EXT_robustness2` | Базовая robustness плюс подстановка dummy-ресурса |
| `VK_KHR_load_store_op_none` | `NONE` переводится в `DONT_CARE` |
| `VK_KHR_maintenance5/6` | Перенаправляются в базовые эквиваленты |
| `VK_KHR_present_wait` | Отключён по умолчанию; blob Mali падает в `vkWaitForPresentKHR` |
| Презентация | По умолчанию программный WSI Mesa; нативный AHB WSI включается через `DXVM_WSI_AHB=1` (может зависать NFS MW под DXVK 3.1.1) |
| Depth clip | Эмулируется только для DXVK 3.x; скрыт от DXVK 1.10.3, чтобы совпадать с оригинальным wrapper |

Никогда не скрывайте функции clip/cull от DXVK 1.10.3: он отклоняет FL 11_0, 10_1 и 10_0, когда они false. Решение это понижение, а не удаление функции.

См. [матрицу пробелов](docs/gap-matrix.md) и [проверку устройства](docs/device-probe.txt).

<details>
<summary>Переменные окружения</summary>

Программный WSI Mesa включён по умолчанию; `DXVM_WSI_AHB` не нужен. Устанавливайте `DXVM_WSI_AHB=1` только для нативного пути презентации AHB.

| Переменная | Значения | Назначение |
|---|---|---|
| `DXVM_WSI_AHB` | `1`, `0` (по умолчанию) | `1` принудительно включает нативный путь представления AHB; `0` или пусто использует программный WSI Mesa |
| `DXVM_BCN_PATH` | `full` (по умолчанию), `pure` | `full`: все текстуры BCn перекодируются в ASTC. `pure`: декодирование в RGBA8 на CPU |
| `DXVM_BCN_LEGACY` | `1`, `0` (по умолчанию) | `1` использует старый путь compute shader, то же, что `DXVM_BCN_PATH=pure` |
| `DXVM_NO_ARRAY_RGBA` | `1`, `0` (по умолчанию) | `1` принудительно включает `DXVM_BCN_PATH=full` |
| `DXVM_NO_BINDFLUSH` | `1`, `0` (по умолчанию) | `1` пропускает сброс дескрипторов uniform-buffer перед bind graphics (аварийный выключатель) |
| `DXVM_BCN_ASTC_DIAG` | `1`, `0` (по умолчанию) | `1` печатает маркеры перекодирования `[BCN-ASTC]` |
| `DXVM_BCN_ARTIFACTS` | `1`, `0` (по умолчанию) | `1` записывает artifact перекодирования на диск |
| `ADRENOTOOLS_DRIVER_PATH` | путь к каталогу или файлу | Где находится настоящий драйвер Vulkan: каталог или сам файл драйвера |
| `ADRENOTOOLS_DRIVER_NAME` | имя файла драйвера, например `libvulkan_panvk.so` | Имя драйвера внутри `ADRENOTOOLS_DRIVER_PATH` |
| `ADRENOTOOLS_HOOKS_PATH` | путь к каталогу | Каталог с hook-библиотеками adrenotools |
| `USE_VVL` | `1`, `0` (по умолчанию) | `1` направляет через перехваченный Vulkan Validation Layers |
| `DXVM_LOG_LEVEL` | `error` (по умолчанию), `trace`, `debug`, `verbose`, `all` | Подробность лога wrapper. Пусто означает `error`; любое другое значение отключает лог |
| `DXVM_CMD_LOG_LEVEL` | `none` (по умолчанию), `name`, `all` | Подробность лога команд. `name` пишет имена entrypoint, `all` добавляет аргументы и заметно замедляет кадр |
| `DXVK_HUD` | `0` (по умолчанию), `1` или список HUD DXVK | HUD DXVK. Оставьте пустым для максимального FPS |
| `DXVK_LOG_LEVEL` | уровни DXVK, например `none`, `error`, `warn`, `info`, `debug` | Подробность лога DXVK |
| `MESA_LOG` | флаги отладки Mesa через запятую, например `wsi` | Диагностика Mesa |
| `MESA_LOG_FILE` | путь к файлу | Файл, куда пишется лог Mesa |

Логические переменные читают только `1` и `0`. Любой другой текст или отсутствие значения оставляет значение по умолчанию.

Для чистого запуска оставьте Environment Variables пустыми. Снимите `DXVK_HUD`, `DXVK_LOG_LEVEL`, `DXVM_LOG_LEVEL` и `DXVM_CMD_LOG_LEVEL`.

Не задавайте `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`, `VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE` или `MESA_VK_WSI_DEBUG`. Эта сборка обрабатывает их внутри.

Рекомендуемый `dxvk.conf` для стабильности на Mali:

```ini
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

</details>

<details>
<summary>Сборка из исходников</summary>

Репозиторий содержит модуль ICD DXVM, патчи Mesa, скрипты упаковки и тесты проверки. Примените его поверх ревизии Mesa из `patches/mesa-revision.txt`:

```sh
git clone https://gitlab.freedesktop.org/mesa/mesa
git clone https://github.com/danzfadlullah/DXVM
cd mesa
git checkout 681b4df9a55dd94315f87011ea9a6ec27d3a96bb
git am ../DXVM/patches/mesa-681b4df9/*.patch
# положите пропатченные статические библиотеки SPIRV-Tools в src/vulkan/dxvm/lib/
# (предварительные требования см. в docs/build.md)

meson setup build-dxvm-android --cross-file ../DXVM/scripts/meson-android-aarch64.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true -Dllvm=false \
  -Dplatform-sdk-version=35 -Ddxvm-patched-spirv-tools=true
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 ../DXVM/scripts/package_dxvm.py \
  --so build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so \
  --out dxvm-v0.6.1.tzst
```

Хостовые smoke-сборки и тесты entrypoint, dispatch и contract находятся в `tests/dxvm/` и `scripts/verify_dxvm.sh`.

</details>

## Известные ограничения

- Проверка BC4 и BC5 (ATI1/ATI2) в D3D9 всё ещё сообщает о расхождении. Само перекодирование BCn в ASTC проверено как корректное; разница в пути sampling и чтения обратно в D3D9.
- Представления BCn текстурных массивов и 3D при выборке через послойные SRV по-прежнему чёрные; выборка полных массивов SRV работает на пути ASTC (по умолчанию в v0.5.19) и через маршрут RGBA8 (`DXVM_BCN_PATH=pure`). Выборка 2D BCn корректна.
- Нативная презентация AHB (`DXVM_WSI_AHB=1`) может зависать в Need for Speed Most Wanted под DXVK 3.1.1. Для этой игры оставляйте программный WSI по умолчанию.
- D3D12 требует vkd3d-proton, а не DXVK.

## Ветки и релизы

- `main`: v0.6.1, исходная линия DXVK 2.x/3.x.
- `mesa`: полное дерево Mesa с применёнными патчами DXVM; используется для сборки wrapper.
- Тег релиза `dxvm-v0.6.1` это текущий релиз.

## Благодарности и лицензия

Портировано из [Mesa](https://gitlab.freedesktop.org/mesa/mesa), [leegao/bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper), SPIRV-Tools и Vulkan Loader. DXVM следует лицензиям своих исходных проектов; см. заголовки SPDX в отдельных файлах, [LICENSE](LICENSE) и [NOTICE](NOTICE) о происхождении из апстрима и авторстве ИИ.
