# Оконный сервис Veyra для macOS

Сервис сохраняет оконный ABI 5 для `std/ui`. Additive API 6 exposes the typed AppKit checkbox primitive; optional API 7 exposes keyed RadioGroup/RadioButton accessibility metadata. Neither capability changes the required ABI 5 entry points, and older applications continue to use ABI 5. Applications using core `Checkbox` require both `vr_ui_api6_version` and `vr_ui_checkbox`; radio accessibility additionally requires `vr_ui_api7_version`, `vr_ui_radio_group`, and `vr_ui_radio_option`. AppKit opens the window, receives events, and provides accessibility and clipboard access. CoreGraphics draws geometry, CoreText shapes and measures text. The event loop runs on the main thread and invokes the application scheduler through the existing ABI.

Компилятор и оконная библиотека для macOS ARM64 находятся в `bin`. JSX поддерживается в обычных `.ve`; пользователю не нужен отдельный файл макроса. Из корня проекта:

```sh
bin/veyra build examples/contour/main.ve -o /tmp/veyra-contour/app
/tmp/veyra-contour/app /path/to/project http://127.0.0.1:4310
```

Компилятор копирует `libveyra_ui_native.dylib` из своего каталога рядом с приложением. Для явного выбора библиотеки задайте `VEYRA_UI_LIBRARY` при сборке и запуске. Для сборки нужны Clang и инструменты Xcode. Rust, Cargo и Skia этому пути не нужны.

Чтобы пересобрать комплект из исходников, создайте новый каталог и выполните из корня проекта:

```sh
bin/veyra run tools/bootstrap.ve -- --work /tmp/veyra-selfhost
mkdir -p /tmp/veyra-appkit
/tmp/veyra-selfhost/generation-2 build native/ui/appkit/service.ve --lib --release \
  -o /tmp/veyra-appkit/libveyra_ui_native.dylib
```

Публичный lifecycle `mountWithBounds` проверяется Veyra-сервисом ABI 5: он посылает события рисования и активации, проверяет смену обработчиков после успешного кадра и их очистку при ошибке. Для такого прогона дисплей не требуется:

```sh
mkdir -p /tmp/veyra-ui-test
bin/veyra build tests/data/ui_mount_lifecycle_service.ve --lib \
  -o /tmp/veyra-ui-test/libmount_lifecycle.dylib
VEYRA_UI_LIBRARY=/tmp/veyra-ui-test/libmount_lifecycle.dylib \
  bin/veyra test tests/layout/public_mount_lifecycle.ve \
    tests/layout/appkit_bounds_hit_test.ve --jobs 1 --memory-check
```

Геометрия решателя, обход дерева, границы рисования и hit testing проверяются отдельно в `tests/layout`. Прогон настоящего окна и системной кадровой частоты требует активного дисплея; headless-проверки не подтверждают эти свойства. Старые Python/Objective-C пробы в `native/ui/tests` сохранены как исторические источники сценариев.

AppKit может удерживать объекты доступности после закрытия окна. Зарегистрированные реализации Objective-C остаются в памяти процесса, а данные окна и указатели на callback приложения доступны только во время синхронного `vr_ui_run`. Элементы доступности сохраняют идентичность по ключам между кадрами. Все координаты окна и событий остаются в логических пикселях, а геометрия доступности преобразуется AppKit в экранные координаты.

On macOS 14 and later, a window with an available NSView display link delivers
requested Frame events from the display containing that view. The link stays
paused while the application has no outstanding frame request. Its callback
posts a coalesced wake to the AppKit event loop. Application code receives the
Frame after the Cocoa callback returns. Older systems use the existing
monotonic timer. Bit 32 in the event flags indicates Frame scheduling; bit 64
identifies display-linked delivery.

The executable probe `native/ui/tests/veyra_display_link_probe.ve` requests
eight frames and closes the window. An interactive macOS run delivered all
eight frames. The observed interval from the first to the eighth was
0.165388042 s. This is a delivery and cleanup test. Refresh-rate benchmarks
require separate workload runs. [Apple NSView display link](https://developer.apple.com/documentation/appkit/nsview/displaylink(target:selector:))
