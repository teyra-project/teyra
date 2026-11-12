# Native UI service

Проектный код UI развивается на Veyra. Rust/Cargo backend удалён. На macOS используется [AppKit service](appkit/README.md):

```sh
bin/veyra build native/ui/appkit/service.ve --lib --release -o bin/libveyra_ui_native.dylib
```

Команда выполняется из корня Veyra. Ранее собранные Linux/Windows UI библиотеки остаются историческими артефактами; собственный renderer и системные adapters для этих ОС ещё требуют переноса на Veyra. Изолированные старые GUI probes в `tests/` также требуют переноса runners на Veyra. Полный IME/accessibility, мобильный host и device validation не объявлены готовыми. См. [единый backlog](../../docs/unfinished-work.md) и [UI contract](../../docs/ui.md).
