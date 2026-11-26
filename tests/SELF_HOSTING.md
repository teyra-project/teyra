# Проверка самокомпиляции

Используется только Teyra selfhost. Старый Python/Cargo orchestration удалён.

```sh
bin/teyra build tools/bootstrap.te --release -o /tmp/teyra-bootstrap
/tmp/teyra-bootstrap --seed "$PWD/bin/teyra" --root "$PWD" --work /tmp/teyra-two-generations-new
```

Инструмент замораживает исходники, последовательно строит два поколения и требует побайтово одинаковый LLVM. Функциональные runners на Teyra и платформенные ограничения перечислены в [toolchains.md](../docs/toolchains.md). Уникальные ещё не перенесённые проверки перечислены через `tests/legacy-test-origins.json` и [backlog](../docs/unfinished-work.md).
