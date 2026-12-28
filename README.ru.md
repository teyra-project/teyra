<p align="center">
  <img src=".github/assets/teyra.svg" width="88" height="88" alt="">
</p>

<h1 align="center">Teyra</h1>

<p align="center">
  Язык программирования <b>общего назначения</b> с компиляцией в машинный код.<br>
  Статическая типизация, проверка владения и асинхронный ввод-вывод.
</p>

<p align="center">
  <a href="https://github.com/teyra-project/teyra/releases"><img src="https://img.shields.io/badge/Release%20Preview-0.106.0-8054CF" alt="Release Preview 0.106.0"></a>
  <a href="#установка"><img src="https://img.shields.io/badge/CLI-macOS%20%7C%20Linux%20%7C%20Windows-8054CF" alt="CLI для macOS, Linux и Windows"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-8054CF" alt="Лицензия MIT"></a>
</p>

<p align="center">
  <a href="https://movpushmov.dev/teyra-language/"><b>Сайт</b></a> ·
  <a href="https://movpushmov.dev/teyra-language/book/"><b>Книга Teyra</b></a> ·
  <a href="https://movpushmov.dev/teyra-language/sdk/" title="Руководства SDK">SDK</a> ·
  <a href="CONTRIBUTING.md">Как участвовать</a> ·
  <a href="CHANGELOG.md">Что&nbsp;нового</a>
</p>

<p align="center">
  <a href="README.md">English</a> · <b>Русский</b>
</p>

<p align="center">
  <img src=".github/assets/orbit.svg" width="900"
       alt="Программа на Teyra определяет готовность к запуску по уровню топлива. Команда teyra run выводит Fueling, затем Ready.">
</p>

<p align="center">
  <sub>При 40% топлива программа выводит <code>Fueling</code>, а после заправки до 100% — <code>Ready</code>.
  <a href="#быстрый-старт">Запустить пример →</a></sub>
</p>

[Компилятор Teyra](compiler/) написан на самой Teyra. Одной и той же командой `teyra` можно
запустить отдельный файл `.te` и собрать компилятор из исходников.

## Оглавление

- [Возможности](#возможности)
- [Установка](#установка) — [macOS и Linux](#macos-и-linux) · [Windows](#windows)
- [Быстрый старт](#быстрый-старт)
- [Стандартная библиотека](#стандартная-библиотека) · [Инструменты разработчика](#инструменты-разработчика)
- [Сборка компилятора](#сборка-компилятора) · [Тесты](#тесты)
- [Структура проекта](#структура-проекта)
- [Релизы](#релизы) · [Лицензия](#лицензия)

## Возможности

**Владение видно в сигнатуре.** Функция может заимствовать значение для чтения через `&T`,
изменить его через `&mut T` или забрать во владение через `&move T`. Компилятор проверит,
как вызывающий код использует значение после этого. [Подробнее о владении](https://movpushmov.dev/teyra-language/book/ownership/)

**Системное программирование.** Можно выделять блоки памяти в арене, а затем сбросить
её до контрольной точки и использовать память повторно. Функции из нативных библиотек
подключаются через `import native fn`.

**Численные методы и машинное обучение.** [Стандартная библиотека](#стандартная-библиотека)
умеет перемножать матрицы и решать системы линейных уравнений. При обучении модели
методом стохастического градиентного спуска можно сохранить веса и состояние
оптимизатора, чтобы позже продолжить обучение.

**Реактивность за пределами интерфейса.** Задайте зависимость через `store.map` один раз,
и при изменении исходного значения результат обновится автоматически. В примере выше
статус выводится в терминал. Это же значение можно показать в JSX-компоненте.

**JSX в обычных файлах `.te`.** Объявите компонент как функцию, передайте параметры
через свойства и вложите дочерние элементы прямо в разметку. В редакторе можно
перейти от тега к определению функции.

## Установка

Установщик добавит `teyra` в PATH. Для компиляции программ также понадобятся Clang
и системные инструменты сборки. [Руководство по установке](https://movpushmov.dev/teyra-language/book/getting-started/)

### macOS и Linux

```sh
curl -fsSL https://movpushmov.dev/teyra-language/install.sh | sh
```

### Windows

Выполните команду в PowerShell.

```powershell
irm https://movpushmov.dev/teyra-language/install.ps1 | iex
```

### Проверка и обновление

Откройте новый терминал и выполните `teyra --version`. Для обновления используйте `teyra self-update`.

## Быстрый старт

Создайте консольный проект.

```sh
teyra create orbit --type cli
cd orbit
```

Замените содержимое `src/main.te` кодом с иллюстрации.

```te
import { print } from "std/io";
import { store } from "std/reactivity";

fn main() {
    const fuel = store(40);
    const status = fuel.map(level => level >= 80 ? "Ready" : "Fueling");
    print(status.get());
    const next = match fuel.set(100) {
        Ok(_) => status.get(),
        Err(reason) => reason
    };

    print(next);
}
```

Запустите программу из папки с `project.json`.

```sh
teyra run
```

В терминале появятся две строки.

```text
Fueling
Ready
```

Попробуйте заменить `fuel.set(100)` на `fuel.set(70)`. Теперь в обеих строках будет
`Fueling`, потому что для запуска нужно хотя бы 80% топлива.

## Стандартная библиотека

| Задача | Пакет | Руководство или пример |
| --- | --- | --- |
| Управлять памятью через арену | [`std/mem/arena`](std/mem/arena.te) | [Выделение памяти и сброс арены](tests/mem_arena_test.te) |
| Решить систему линейных уравнений | [`std/math/linalg`](std/math/linalg.te) | [Матрицы и векторы](std/math/tests/math_linalg_test.te) |
| Сгруппировать данные и объединить таблицы | [`std/data/dataframe`](std/data/dataframe.te) | [Анализ данных](std/data/tests/data_dataframe_test.te) |
| Возобновить обучение модели | [`std/ml/train`](std/ml/train.te) | [SGD и сохранение состояния](std/ml/tests/ml_train_test.te) |
| Управлять игровыми сущностями | [`std/game/ecs`](std/game/ecs.te) | [Компоненты и запросы](std/game/tests/game_ecs_test.te) |
| Вычислить значение на основе другого | [`std/reactivity`](std/reactivity/) | [Хранилища и производные значения](https://movpushmov.dev/teyra-language/sdk/std/reactivity/) |
| Собрать форму и проверить поля | [`std/forms`](std/forms/) | [Формы](https://movpushmov.dev/teyra-language/sdk/std/forms/) |
| Отправить HTTP-запрос | [`std/net`](std/net/) | [Fetch](https://movpushmov.dev/teyra-language/sdk/std/net/fetch/) |
| Прочитать ответ в формате JSON | [`std/json`](std/json/) | [JSON](https://movpushmov.dev/teyra-language/sdk/std/json/) |
| Собрать нативный интерфейс | [`std/ui`](std/ui/) | [JSX](https://movpushmov.dev/teyra-language/sdk/std/ui/) · [Анимации](https://movpushmov.dev/teyra-language/sdk/std/ui/animation/) |

Примеры из тестов запускайте из корня репозитория. Для тестов арены нужен флаг
`--memory-check`, чтобы отслеживать выделение памяти.

```sh
teyra test tests/mem_arena_test.te --memory-check
```

### Переход с Preview 7

В `main` подмодули сгруппированы по библиотекам. Например, документация
HTTP-сервиса находится в [`std/app/docs`](std/app/docs.te), а TCP-сервер
подключается через [`std/net/tcp/server`](std/net/tcp/server.te).
Реализация выбирается по целевой платформе.

[Соберите компилятор из main](#сборка-компилятора) и запустите команды
в своём проекте. Выпущенная Preview 7 использует прежние импорты.

```sh
teyra migrate std --check .
teyra migrate std .
teyra check
```

Первая команда покажет замены и вернёт код 1, если они нужны. Вторая
обновит импорты и реэкспорты в файлах `.te`, включая неактивные ветки
`@cfg`. Вместо `.` можно указать один файл или каталог. Перед коммитом
просмотрите изменения.

## Инструменты разработчика

| Команда | Что делает |
| --- | --- |
| `teyra check` | Проверяет типы и владение без сборки исполняемого файла |
| `teyra fmt src/main.te` | Форматирует файл и сохраняет изменения |
| `teyra lint src/main.te` | Проверяет файл по правилам линтера |
| `teyra test tests` | Запускает тесты проекта |
| `teyra run --dev` | Запускает проект в режиме разработки |
| `teyra build --prod` | Собирает оптимизированный исполняемый файл |

[Расширение для VS Code](extensions/vscode/README.md) добавляет автодополнение, подсказки
типов, диагностику, форматирование и переход к определениям символов, импортов и JSX-компонентов.

## Сборка компилятора

Для сборки с нуля нужны Git, Node.js 24, curl, tar и Clang с системными
инструментами разработки. Скрипт скачивает закреплённую версию Teyra,
сверяет SHA-256 архива и распаковывает её в новый каталог `.build/seed`.
Глобальная установка остаётся без изменений.

На macOS и Linux выполните из корня репозитория следующие команды.

```sh
node tools/release/seed.mjs .build/seed
if [ "$(uname -s)" = Linux ]; then ulimit -s 65536; fi
mkdir -p build
.build/seed/bin/teyra build compiler/main.te --prod -o build/teyra
./build/teyra --version
```

Начальный компилятор достаточно скачать один раз. Для быстрой разработки
замените `--prod` на `--dev`. В [руководстве для участников](CONTRIBUTING.md)
есть инструкции для Windows и сборки без доступа к сети.

### Тесты

Укажите путь к собранному компилятору и запустите тесты на соответствие спецификации.

```sh
TEYRA="$PWD/build/teyra" tools/conformance_all.sh
```

## Структура проекта

| Путь | Содержимое |
| --- | --- |
| [`compiler/`](compiler/) | Парсер, проверка типов и владения, генерация кода |
| [`std/`](std/) | Пакеты стандартной библиотеки и их тесты |
| [`native/`](native/) · [`runtime/`](runtime/) | Интеграция с платформами и среда выполнения |
| [`extensions/`](extensions/) | Расширения для редакторов и языковой сервер |
| [`tests/`](tests/) · [`compiler/tests/`](compiler/tests/) | Наборы тестов, включая регрессионные тесты компилятора |
| [`tools/`](tools/) | Скрипты сборки, выпуска версий и проверок |

При импорте `std/text` компилятор открывает [`std/text/index.te`](std/text/index.te).
В манифестах для разработки из [`std/overlays/`](std/overlays/) параметр `sourceRoot` равен `..`,
поэтому пакеты загружаются из локальных исходников стандартной библиотеки.

## Релизы

[Предварительные версии](https://github.com/teyra-project/teyra/releases) включают компилятор и SDK.
Обновления Preview могут потребовать правок в коде. Перед обновлением загляните
в [список изменений](CHANGELOG.md).

## Лицензия

Teyra и расширение для VS Code распространяются по [лицензии MIT](LICENSE).
[Лицензии сторонних компонентов](THIRD_PARTY.md) входят в архивы вместе с SDK.

[Как сообщить об уязвимости приватно](SECURITY.md)
