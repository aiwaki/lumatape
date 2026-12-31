# LumaTape для игр на Direct3D 11

Русский · [English](README.en.md)

Игра вызывает LumaTape после отрисовки кадра, перед `Present`. Эффект попадает
в тот же буфер, который игра выводит на экран. Для подключения библиотеки
нужен доступ к циклу отрисовки игры. Обычный захват окна работает без неё.

## Подключение

В проекте на CMake добавьте каталог `native/d3d11` через `add_subdirectory`
и свяжите игру с целью `lumatape_d3d11`. Это статическая библиотека для
Windows x64, C++17 и MSVC с `/MT` (`/MTd` в Debug). Заголовок
[`lumatape_d3d11.h`](lumatape_d3d11.h) доступен через эту цель. CMake
встраивает HLSL в библиотеку.

Создайте один `LT11Effect` на окно и цепочку буферов (swap chain). Все вызовы,
включая освобождение, выполняйте в одном потоке рендеринга. Пример ниже показывает, как управлять эффектом
из LumaTape при выводе в SDR.

```cpp
#include "lumatape_d3d11.h"

LT11Effect* fx = nullptr;

HRESULT onDeviceCreated(ID3D11Device* device) {
    return LT11Create(device, &fx);
}

HRESULT presentFrame(IDXGISwapChain* chain, UINT syncInterval, UINT flags, float seconds) {
    if (!fx || (flags & DXGI_PRESENT_TEST))
        return chain->Present(syncInterval, flags);

    HRESULT effect = LT11RenderAuto(fx, chain, seconds);
    if (FAILED(effect)) OutputDebugStringW(L"LumaTape render failed");
    HRESULT shown = chain->Present(syncInterval, flags);
    LT11Presented(fx, chain, shown);
    return shown;
}

void onDeviceShutdown() {
    LT11Destroy(fx);
    fx = nullptr;
}
```

- `S_OK` означает, что движок обработал кадр. `S_FALSE` оставляет исходную
  картинку, например при потере фокуса или отсутствии команды. При ошибке
  запишите `HRESULT`. Всегда вызывайте `Present` и передавайте его результат
  в `LT11Presented` с той же цепочкой, даже при сбое.
- Для самостоятельной работы замените `LT11RenderAuto` на
  `LT11Render(fx, chain, &settings)`. Подтверждение через `LT11Presented`
  тогда не требуется. `LT11Settings{}` задаёт VHS Tape с плоским экраном.
  Для анимации обновляйте `seconds` каждый кадр.
- При `ResizeBuffers` освободите ссылки игры на старые буферы. Эффект можно
  сохранить. Вызовите `onDeviceShutdown` до уничтожения окна. Если меняете устройство, пересоздайте эффект.

## Ограничения

Нужны D3D11 с feature level 11.0 или выше и поддержка deferred context.
Флаг `D3D11_CREATE_DEVICE_SINGLETHREADED` несовместим с библиотекой.
Выходной буфер должен быть обычной незащищённой 2D-текстурой с одним уровнем,
одним слоем и флагом `D3D11_BIND_RENDER_TARGET`. Если используете MSAA, до обработки сведите выборки в один пиксель (resolve).

Укажите фактическую кодировку в `settings.color` или четвёртом аргументе
`LT11RenderAuto`. В частности, десятибитный буфер может содержать и SDR, и HDR.

| Кодировка | Формат DXGI без префикса `DXGI_FORMAT_` |
|---|---|
| `LT11_SDR` | `R8G8B8A8_UNORM`, `B8G8R8A8_UNORM`, `B8G8R8X8_UNORM`, `R10G10B10A2_UNORM` |
| `LT11_SCRGB` | `R16G16B16A16_FLOAT` |
| `LT11_HDR10` (PQ) | `R10G10B10A2_UNORM` |

Опорный белый `whiteNits` по умолчанию равен 203 нитам. Цветовое пространство
вывода и полноэкранный режим выбирает игра. Для управления из LumaTape нужны
активное окно игры, режим «В игре» и встроенный пресет на 100%.
Протокол управления v2 поддерживает три формы экрана, в том числе выпуклый
CRT, вписывание в 4:3, обрезку и растяжение. Системный курсор остаётся
в координатах окна. Пользовательские шейдеры требуют явного выбора захвата.

## Сборка и проверка

Понадобятся Visual Studio 2022, Windows SDK и CMake 3.24 или новее.
Выполните команды из корня репозитория в Windows.

```powershell
cmake -S . -B build/d3d11 -G "Visual Studio 17 2022" -A x64 -DLUMATAPE_BUILD_CAPTURE=OFF -DBUILD_TESTING=ON
cmake --build build/d3d11 --config Release --target lumatape_d3d11_testcard
ctest --test-dir build/d3d11 -C Release -R d3d11_windowed_smoke --output-on-failure
```

В ZIP есть [тестовая сцена](../../scripts/d3d11-testcard/main.cpp) в виде
`tools\lumatape_d3d11_testcard.exe`. Для подключения к игре возьмите исходники
из репозитория. После распаковки запустите сцену из папки LumaTape.

```powershell
.\tools\lumatape_d3d11_testcard.exe --smoke
.\tools\lumatape_d3d11_testcard.exe --controlled --seconds 45
.\tools\lumatape_d3d11_testcard.exe --exclusive
```

`--smoke` проверяет пять пресетов, пиксели, состояние рендера, ошибки параметров
и смену размера. Проверки scRGB и HDR10 идут вне экрана. Для `--controlled`
запустите LumaTape и вернитесь в сцену. Хотя бы один кадр должен пройти с эффектом.

Параметр `--exclusive` запрашивает [полноэкранный режим DXGI](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-setfullscreenstate).
Его можно сочетать с `--controlled`. Сцена проверяет состояние DXGI до и после
показа кадра и возвращается в окно по Esc или через 15 секунд. Код выхода
`77` означает, что проверка недоступна. Статус `d3d11-fullscreen` отражает
ответ `GetFullscreenState`. При [полноэкранной оптимизации Windows](https://devblogs.microsoft.com/directx/demystifying-full-screen-optimizations/)
игра может занимать весь экран без исключительного доступа к дисплею.
