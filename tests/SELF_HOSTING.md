# Проверка самокомпиляции

Используется только Veyra selfhost. Старый Python/Cargo orchestration удалён.

```sh
bin/veyra build tools/bootstrap.ve --release -o /tmp/veyra-bootstrap
/tmp/veyra-bootstrap --seed "$PWD/bin/veyra" --root "$PWD" --work /tmp/veyra-two-generations-new
```

Инструмент замораживает исходники, последовательно строит два поколения и требует побайтово одинаковый LLVM. Функциональные runners на Veyra и платформенные ограничения перечислены в [toolchains.md](../docs/toolchains.md). Уникальные ещё не перенесённые проверки перечислены через `tests/legacy-test-origins.json` и [backlog](../docs/unfinished-work.md).
