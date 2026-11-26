# Native UI service

Проектный код UI развивается на Teyra. Rust/Cargo backend удалён. На macOS используется [AppKit service](appkit/README.md):

```sh
bin/teyra build native/ui/appkit/service.te --lib --release -o bin/libteyra_ui_native.dylib
```

Команда выполняется из корня Teyra. В [настольном сервисе](desktop/window.te) на Teyra окна и события Linux и Windows обслуживает SDL3, а рисование выполняет Cairo. Ранее собранные библиотеки сохранены в исторических артефактах. Изолированные старые GUI probes в `tests/` также требуют переноса runners на Teyra. Полный IME/accessibility, мобильный host и device validation не объявлены готовыми. См. [единый backlog](../../docs/unfinished-work.md) и [UI contract](../../docs/ui.md).
