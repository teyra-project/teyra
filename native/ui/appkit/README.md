# Оконный сервис Veyra для macOS

Сервис реализует оконный ABI 5 для `std/ui`. AppKit открывает окно, принимает события и предоставляет доступность и буфер обмена. CoreGraphics рисует геометрию, CoreText формирует строки и считает позиции текста. Оконный цикл работает на главном потоке и вызывает планировщик приложения через существующий ABI.

Готовые JSX-драйвер и библиотека для macOS ARM64 лежат в `bin`. Из корня проекта:

```sh
VEYRA_JSX_MACRO=examples/contour/jsx.ve \
  bin/veyra-jsx build examples/contour/main.ve -o /tmp/veyra-contour/app
/tmp/veyra-contour/app /path/to/project http://127.0.0.1:4310
```

Компилятор копирует `libveyra_ui_native.dylib` из своего каталога рядом с приложением. Для явного выбора библиотеки задайте `VEYRA_UI_LIBRARY` при сборке и запуске. Для сборки нужны Clang и инструменты Xcode. Rust, Cargo и Skia этому пути не нужны.

Чтобы пересобрать комплект из исходников, создайте новый каталог и выполните из корня проекта:

```sh
mkdir -p /tmp/veyra-appkit
bin/veyra-jsx build compiler/main.ve --release -o /tmp/veyra-appkit/veyra
/tmp/veyra-appkit/veyra build extensions/jsx/compiler.ve --release -o /tmp/veyra-appkit/veyra-jsx
/tmp/veyra-appkit/veyra build native/ui/appkit/service.ve --lib --release \
  -o /tmp/veyra-appkit/libveyra_ui_native.dylib
```

Оконные проверки запускаются по одной. Например, проба «Контура» создаёт временный Git-проект и проверяет правку и сохранение файла в настоящем окне:

```sh
VEYRA_UI_TEST_COMPILER="$PWD/bin/veyra-jsx" \
VEYRA_UI_TEST_LIBRARY="$PWD/bin/libveyra_ui_native.dylib" \
  python3 native/ui/tests/veyra_contour_probe.py
```

AppKit может удерживать объекты доступности после закрытия окна. Зарегистрированные реализации Objective-C остаются в памяти процесса, а данные окна и указатели на callback приложения доступны только во время синхронного `vr_ui_run`. Элементы доступности сохраняют идентичность по ключам между кадрами. Все координаты окна и событий остаются в логических пикселях, а геометрия доступности преобразуется AppKit в экранные координаты.
