# Teyra

## Release Preview

Скомпилированные пакеты доступны для macOS (Apple Silicon и Intel), Linux
(x86-64 и ARM64) и Windows (x86-64). [Установка и примеры](https://movpushmov.dev/teyra-language/#install)

```sh
curl -fsSL https://movpushmov.dev/teyra-language/install.sh | sh
```

```powershell
irm https://movpushmov.dev/teyra-language/install.ps1 | iex
```

В новом терминале проверьте `teyra --version`. Для обновления используйте
`teyra self-update`, а для проверки канала — `teyra self-update --check`.
Пакет включает стандартную библиотеку, LSP, форматтер и линтер. Для сборки
программ установите Clang и системный SDK. Компилятор Linux собран для
glibc 2.39 или новее. Графический сервис на Linux и Windows использует системные
SDL3 и Cairo, на macOS — AppKit.

GitHub Actions собирает Release Preview по тегу вида
`v<версия-компилятора>-preview.<номер>` и после проверок публикует пакеты на
movpushmov.dev. Preview-архивы проверяются по SHA-256, полученному по HTTPS.
Сборка стартует с Linux x86-64 seed из закрытого технического релиза. Его
контрольная сумма задана переменной `TEYRA_BOOTSTRAP_SHA256` в Actions.
Сведения о выпуске с подписью издателя приведены в [чек-листе релиза](docs/release-checklist.md).

[Факты потока](docs/flow-facts.md): длина и диапазоны индексов, `key in map/set/json`, сужение `get`/`at` без изменения native layout и с явной инвалидацией при мутации.

[Optional chaining и nullish coalescing](docs/optional-chaining.md): `?.`, `??` и `??=` только для явных `T | null`, с однократным вычислением, сужением и нативным codegen.

[Типизированные native API](docs/native-sdk.md): системные SDK через `native/<os>/<package>`, обычные импорты, проверка target и навигация LSP.

[Нативный JSX](docs/jsx.md): `<Component />` прямо в `.te`, обычный `teyra`, без `jsx!`, macro-файла и отдельного драйвера.

[LSP и VS Code](docs/lsp.md): нативный сервер на Teyra, диагностика несохранённых файлов, hover/completion/definitions, JSX и выбор целевой ОС.

Команда `teyra create project-name` создаёт приложение, сервер, низкоуровневую программу или библиотеку. Созданный `project.json` задаёт точку входа и именованные цели сборки. [Создание проекта](docs/create-project.md) · [Манифест проекта](docs/project-json.md)

[Платформенные файлы](docs/platform-modules.md): `.windows.te`/`.linux.te`/`.macos.te`/`.ios.te`/`.android.te`, общий fallback, compiler index и проверка пяти ОС. [Ошибки](docs/errors-result.md): Result/return Err/?, без дублирующего throw; trySort/tryToSorted для callbacks с ошибкой.

Текущие незакрытые задачи и критерии готовности: [единый backlog](docs/unfinished-work.md).

Добавлены [глобальные переменные и прикладные API](docs/app-libraries.md): router, stack/bottom/top tabs, queries/mutations, forms/wizard, MMKV storage и UI bindings. [Пример](examples/app-libraries.te). В руководстве отдельно отмечены текущие ограничения мобильного host и Android-биометрии.

**Самокомпиляция ядра:** основной бинарник для macOS ARM64 — `bin/teyra`. Rust bootstrap и Cargo удалены из рабочего дерева; проверяются два последовательных поколения самохоста. Перенос тестов и C runtime продолжается; полная совместимость ещё не подтверждена. [Подробнее](docs/self-hosting.md).

Экспериментальный Linux UI поддерживает текстовый буфер X11 и Wayland: через data-control или стандартный протокол для окна с фокусом. Обмен с отдельными клиентами и JSX-поле проверены на приватных виртуальных дисплеях. Доступны компилятор и UI-библиотека для ARM64 и x86-64. Реальные рабочие столы и несколько Wayland seat ещё не проверены. [Условия](docs/ui.md).

В 0.105 Windows UI получил экспериментальный текстовый буфер обмена; его системный адаптер проверен под Wine с изолированной подменой буфера. [Подробнее](docs/ui.md).

В 0.104 кросс-сборка Linux UI автоматически упаковывает подходящую `.so` и проверяет её ELF-заголовок и архитектуру. [Подробнее](docs/ui.md).

В 0.103 кросс-сборка Windows-приложения автоматически кладёт подходящую UI DLL рядом с executable и проверяет её архитектуру. [Подробнее](docs/ui.md).

В 0.102 добавлен экспериментальный программный Windows UI: окно, текст, ввод и JSX-кнопка с реактивным store проверены под Wine. Настоящая Windows, полный IME/accessibility и производительность относительно Flutter ещё не проверены. [Подробнее](docs/ui.md).

В 0.101 Windows-аргументы кодируются по правилам Microsoft C с кавычками только там, где они нужны. Это улучшает совместимость с программами, использующими собственный разбор командной строки. [Подробнее](docs/standard-library.md#stdprocess).

В 0.100 `std/process.run` работает на Android API ниже 28 через `fork` и `execve`, не требуя отсутствующего там `posix_spawnp`. Реализация запуска процессов подключается только при её использовании. [Подробнее](docs/standard-library.md#stdprocess).

В 0.98 `@cfg` выбирает объявления и импорты для целевой ОС и архитектуры до связывания модулей. [Синтаксис и ограничения](docs/target-cfg.md), [пример](examples/target-cfg.te).

В 0.97 `std/regex` поддерживает [шаблоны замены с захватывающими группами](docs/regex.md); буквальная замена остаётся отдельным вариантом. [Пример](examples/regex-template.te).

Экспериментальный Linux UI использует программный рендерер Skia с X11/Wayland; текстовый буфер работает на X11 и некоторых композиторах Wayland. Полные IME/accessibility, поддержка остальных композиторов Wayland и сравнение производительности с Flutter ещё впереди. [Подробности](docs/ui.md).

В0.95 `dev` экономнее [отслеживает изменения](docs/incremental.md): неизменённые файлы не перечитываются на каждом опросе, а содержимое периодически перепроверяется. В0.93 появился [начальный форматтер исходников](docs/formatter.md) с проверкой сохранения токенов и безопасной записью.

В0.92 `dev` [переиспользует разбор неизменённых модулей](docs/incremental.md) в ограниченном кэше памяти.

В0.91 добавлен ограниченный [движок регулярных выражений](docs/regex.md) на Teyra с UTF-16 индексами и проверяемым размером программы.

В0.90 начальное поле `TextInput` поддерживает выделение всего текста и системный буфер обмена на macOS; вырезание и вставка участвуют в истории изменений. [Правила и текущие ограничения](docs/ui.md#начальное-jsx-поле-ввода).

В0.89 поле ввода получило ограниченную по памяти историю изменений, отмену и повтор через Cmd-Z/Cmd-Shift-Z или Ctrl-Z/Ctrl-Y. История также доступна в `TextEditor`; подробности и ограничения описаны в [модели редактирования](docs/text-editor.md).

В0.88 JSX-поле ввода поддерживает текстовые диапазоны accessibility для однострочного текста; более сложные случаи и проверка со screen reader остаются в работе.

В0.87 JSX-поле ввода поддерживает замену целого значения через системный accessibility API на macOS; работа с текстовыми диапазонами и проверка со screen reader продолжаются.

В0.86 JSX-поле ввода поддерживает позиционирование каретки и протягивание выделения мышью по геометрии текста; clipboard и редактирование через accessibility ещё не готовы.

В0.85 JSX-поле ввода подсвечивает выделение и поддерживает Delete, Home и End; выбор мышью и редактирование через accessibility ещё не готовы.

В0.84 JSX-поле ввода рисует каретку по геометрии сформированного текста и передаёт её координаты системе ввода; выделение и полноценное редактирование через accessibility ещё не готовы.

В0.83 приложение без полей ввода не включает код редактирования текста и таблицы графем; обработчик подключается при создании `TextInput`.

В0.82 добавлено [начальное JSX-поле `TextInput`](docs/ui.md#начальное-jsx-поле-ввода) с реактивной моделью и нативными событиями ввода; визуальная каретка и ряд других возможностей пока не готовы.

В0.80 добавлена [модель редактирования текста](docs/text-editor.md) с графемными границами и состоянием IME.

В0.79 добавлены [Unicode-преобразования регистра и case folding](docs/unicode.md#регистр-и-case-folding).

В0.78 добавлены [графемные операции](docs/unicode.md#графемы) с границами в UTF-16 и Unicode 16.

В0.77 добавлена [Unicode-нормализация](docs/unicode.md) NFC/NFD/NFKC/NFKD с едиными данными на всех платформах.

В0.76 добавлены проверяемые байтовые кодировки Base64/Base64URL и hex в [std/encoding](docs/encoding.md).

В0.75 поиск обработчика в UI не копирует его на каждом уровне дерева; действие вызывается через заимствование независимого снимка.

В0.74 нажатие в реактивном UI копирует только выбранный обработчик, не копируя всё дерево представления; обработчик запускается после завершения чтения дерева.

В0.73 добавлена [команда `teyra debug`](docs/debugging.md) для запуска LLDB/GDB с исходными символами. Живая проверка GDB прошла на Linux; проверка LLDB на macOS пока ограничена.

В0.72 добавлены [переносимые операции с путями](docs/path.md), включая Windows drive-relative и UNC и лексическую нормализацию без доступа к файловой системе.

В0.71 `std/json` получил доступ к полям и индексам и явное преобразование конечных `float` с независимым от локали round trip.

В0.70 добавлен [std/json](docs/json.md): типизированное JSON-дерево, строгий разбор, сериализация без копирования дерева и сохранение точных записей чисел.

В0.69 диагностика отсутствующих приватных полей конструктора одинаково сообщает об ограничении доступа на поддерживаемых платформах. Нативная UI-библиотека macOS больше не зависит от пути её сборки.

В0.68 `match` разбирает варианты полного enum непосредственно внутри union, включая `null` и разные generic-специализации. Исправлена проверка discriminated unions при совпадающих именах вариантов разных enum. [Контракт](docs/enums.md), [пример](examples/enum-unions.te).

В0.67 `std/fs` дополнен типом файловой записи, проверкой существования и операциями над отдельными каталогами и файлами. Список каталога возвращает независимый снимок; ошибки и ограничения описаны в [контракте](docs/standard-library.md#stdfs).

В0.66 `mount` отслеживает реактивные зависимости и обновляет окно при изменении состояния, в том числе из async-задачи. Оконный цикл запускает готовые задачи и ожидает таймеры через системный event loop; нативные context/scope сохраняются. [Подробнее](docs/ui.md).

В0.65 layout поддерживает фиксированную ширину, `flex` и выравнивание; размеры текста по-прежнему вычисляются один раз за кадр. [Подробнее](docs/ui.md).

В0.64 UI-сервис рядом с компилятором автоматически упаковывается рядом с приложением, когда окно действительно используется. Повторные сборки переиспользуют файл, а существующие чужие библиотеки не перезаписываются. [Подробнее](docs/ui.md).

В0.63 добавлены нативные кнопки с JSX `onClick`, реактивным состоянием, клавиатурным фокусом и действием AppKit. Проверена полная цепочка от системного события до обработчика на Teyra. [Экспериментальный UI](docs/ui.md), [пример](examples/ui.te).

В0.62 появился [экспериментальный нативный UI на macOS](docs/ui.md): окно, Skia/Metal, текст, JSX layout и начальная доступность статического текста. [Пример](examples/ui.te). Остальная UI-архитектура и другие платформы продолжают разрабатываться.


В0.61 добавлены [нативные перегрузки функций и методов](docs/overloads.md): generic bounds, callbacks, интерфейсы и обычная проверка владения. `effect` и `Effect.use` принимают синхронные и асинхронные обработчики под единым именем. [Пример](examples/overloads.te).


В0.60 добавлен [проверяемый JSX adapter](docs/jsx.md): raw Unicode text, properties/children, generic и function components, source diagnostics и раскрытие в обычные native calls/records. [Пример](examples/jsx.te). Полноценный UI/MVVM продолжает реализовываться.

Teyra — экспериментальный нативный язык с расширением `.te`, синтаксисом в духе JS/TypeScript и проверкой передачи владения. Основной `bin/teyra` написан на Teyra: он проверяет программу, генерирует LLVM IR и использует Clang для получения машинного кода. Самосборка подтверждена точным совпадением LLVM двух поколений. Первоначальный Rust-компилятор сохранён для проверки паритета; часть среды выполнения ещё написана на C. Программе не нужна виртуальная машина Teyra.

В репозитории уже есть работающий ограниченный прототип. Полная архитектура языка описана в [docs/architecture.md](docs/architecture.md), а реализованное подмножество и его ограничения — в [docs/prototype.md](docs/prototype.md). Архитектурный план не является перечнем готовых возможностей.

В0.59 добавлены [token grammars и compile-time rest/spread](docs/token-macros.md): импортируемые declarative rules создают обычные checked expressions/items, сохраняют caller context и не требуют runtime unpacking. [Пример](examples/token-macros.te). JSX и native UI продолжают разрабатываться.

В0.58 добавлены [item templates и identifier fragments](docs/macro-items.md): генерация проверяемых деклараций до связывания модулей, обычные exports/imports, hygienic helpers, generic/default/enum/ref/async и native C API. [Пример](examples/macro-items.te). Token grammars, JSX и native UI остаются в работе.

В0.57 добавлены [нативные разнотипные tuple](docs/tuples.md): `[T,U]`, `(a,b)`, generic/default/partial types, ссылки в полях, const-индексы и get/set на Teyra. Оболочка не выделяет heap; сохраняются обычные clone/drop, async-frame и privacy. [Пример](examples/tuples.te).

В0.56 добавлены [defaults параметров generics](docs/generic-defaults.md): типы, const values и constructors, зависимые defaults, обычный вывод с приоритетом над fallback, методы и aliases. Сохраняются нативные layouts, tree shaking и статические владельцы ссылок. [Пример](examples/generic-defaults.te).

Добавлены [defaults параметров функций и именованные аргументы](docs/function-defaults.md): trailing defaults, `serve(host: "…")`, проверка на месте объявления, порядок вычисления и native-инициализаторы без повторного вычисления. Методы, static/dynamic методы и callable values пока явно отклоняют этот синтаксис.

В0.55 добавлена [глобальная reactivity](docs/reactivity-global.md): stores, computed, events и effects работают без внешнего scoped. [Нативные default providers](docs/context-defaults.md) сохраняют masking, owned snapshots и lifecycle shutdown. UI и остальной план продолжают реализовываться. [Пример](examples/reactivity-global.te).

В0.54 добавлены [асинхронные effects](docs/effects.md): typed lifecycle, per-scope pending/inFlight, variants, handler overrides и отмена вместе с дочерними задачами. [CancellationSource/Token](docs/cancellation.md) будят native continuations. Глобальная активация добавлена в0.55; UI и остальные блоки продолжают реализовываться. [Пример](examples/effects.te).

В0.53 добавлены [синхронные события reactivity](docs/events.md): map/filter/filterMap, owner cleanup и нативная FIFO-очередь. [ExecutionContext](docs/execution-context.md) переносит owned context cells, включая пользовательские каналы. Async effects добавлены в0.54; глобальная активация и остальной план ещё выполняются. [Пример](examples/events.te).

В 0.52 добавлены [статические ссылки с выводом владельцев](docs/references.md): ссылки в полях, возвращаемые ссылки, последнее использование, эксклюзивный доступ и зависимости после изменения структуры/массива. Lifetimes не записываются в исходнике; обязательного ARC нет. Локальные ссылки поддержаны через await; внешние task-ссылки, escaping closures и dyn ещё ограничены. [Пример](examples/references.te).

В 0.51 упрощён [match](docs/patterns.md): `expected => ...` сравнивает с существующим значением, `let rest => ...` явно связывает оставшееся. Единственный диапазон `a..b` включает a и исключает b. [Пример границ](examples/match-ranges.te): `teyra run examples/match-ranges.te`.

В0.50 [enum-вариант выбирается как тип или значение по контексту](docs/enums.md): `const text:string=NodeType.Arrow`, `print(NodeType.Arrow)`, scalar-параметры/операции и ключи match. Номинальные типы вариантов и discriminated unions сохранены.

В 0.49 добавлены [break/continue с очисткой областей](docs/for-defaults.md). Строгий тайпгард записывается `value is exactly T`; внешние функции — `export native fn` и `import native fn`. [Контракты](docs/predicate-types.md), [native API](docs/native-api.md).

В 0.48 добавлены [классический for и defaults полей](docs/for-defaults.md), [экспорт C API и импорт динамических библиотек](docs/native-api.md), генерируемый C-заголовок и явные Pointer/UTF-8 helpers. Сохраняемые/возвращаемые ссылки добавлены в0.52; оставшиеся ограничения перечислены в docs/references.md.

В 0.47 добавлены [константные enum и типы вариантов](docs/enums.md), discriminated unions с сужением по `id` и [вычисляемые ключи/диапазоны в match](docs/patterns.md). Проверочный пример: `teyra run examples/enum-patterns.te`.

## Запуск

На macOS ARM64 основной компилятор — самособранный `bin/teyra`; Rust для запуска и пересборки не нужен. Для компиляции программ необходимы современный Clang с поддержкой LLVM IR с непрозрачными указателями (`ptr`) и системный линкер. На macOS нужен также `dsymutil` для сохранения отладочных символов после удаления промежуточных файлов. Можно задать пути через `TEYRA_CLANG` и `TEYRA_DSYMUTIL`. Подробнее — в [документе о toolchains](docs/toolchains.md).

Из корня репозитория:

```sh
./bin/teyra run examples/hello.te
./bin/teyra run examples/ownership.te
./bin/teyra run examples/modules/main.te
./bin/teyra run examples/results.te
./bin/teyra run examples/records.te
./bin/teyra run examples/methods.te
./bin/teyra run examples/interfaces.te
./bin/teyra run examples/dynamic.te
./bin/teyra run examples/numbers.te
./bin/teyra run examples/types.te
./bin/teyra run examples/shared.te
./bin/teyra run examples/scopes.te
./bin/teyra run examples/tasks.te
./bin/teyra run examples/futures.te
./bin/teyra run examples/async.te
./bin/teyra run examples/async-closures.te
./bin/teyra run examples/timers.te
./bin/teyra run examples/task-groups.te
./bin/teyra run examples/fixed-arrays.te
./bin/teyra run examples/maps.te
./bin/teyra run examples/arrays.te
./bin/teyra run examples/nullable.te
./bin/teyra run examples/unions.te
./bin/teyra run examples/text.te
./bin/teyra run examples/read_source.te
./bin/teyra run examples/calculator/main.te -- "(10 + 4) * 3"
./bin/teyra run examples/process.te -- clang --version
```

Компилятор пересобирается командой `./bin/teyra build compiler/main.te --release -o build/teyra` (каталог `build` нужно создать заранее). Для проверки двух поколений используйте `tools/bootstrap.te`. Профиль компилятора и профиль создаваемой им программы — разные вещи. Последняя по умолчанию собирается в debug; для неё используется `teyra build --release` или `teyra run --release`.

```ts
import { print } from "std/io";

fn twice(value: auto) => value + value;

fn main() {
    print(twice(21));
    print(twice(1.25));
    print("😀".length); // 2: длина в единицах UTF-16.
}
```

В подготовленной локальной копии есть `bin/teyra` для macOS ARM64, `bin/teyra-linux-arm64` и `bin/libteyra_ui_native.so` для Linux ARM64, `bin/linux-x86_64/teyra` и `bin/linux-x86_64/libteyra_ui_native.so` для Linux x86-64, а также экспериментальные `bin/teyra.exe` и `bin/teyra_ui_native.dll` для Windows x86-64. Linux ARM64 проверен в контейнере, Linux x86-64 — под эмуляцией, Windows — под Wine; проверки на обычных установках ОС ещё нужны. Необходимые системные библиотеки и другие toolchain-зависимости перечислены в [условиях запуска](docs/toolchains.md). На остальных архитектурах компилятор нужно собрать из исходников.

### Быстрая разработка

Из каталога проекта с `project.json`:

```sh
teyra run --dev
teyra run --dev --watch
teyra build --dev
teyra build --prod
```

`--dev` проверяет готовый исполняемый файл перед загрузкой исходников. На macOS и Linux кэш также хранит отдельные объекты синхронных функций с явно заданной сигнатурой на базовых типах. Если изменилось только тело такой функции, компилятор проверяет её типы и ссылки, собирает один объект и линкует его с кэшированными объектами. Для уже известных прямых вызовов компилятор может воспользоваться сохранённым контрактом вызываемой функции. Когда меняется сигнатура, набор импортов или компилятор не может подтвердить совместимость, запускается полная проверка с переиспользованием подходящих объектов. Кэш находится в `.teyra/build` рядом с входным файлом.

`--watch` следит за файлами и сохраняет разобранные модули между сборками. Процесс приложения перезапускается после успешной сборки. При ошибке предыдущий процесс продолжает работу. В этом режиме стандартный ввод приложения закрыт.

Для приложений со штатным UI-хостом `teyra run --dev` на macOS и Linux применяет поддерживаемые правки JSX, тел функций и глобальных констант прямо в запущенном процессе. Модели, сторы и значения уже инициализированных глобальных `let` сохраняются. Ошибка компиляции, несовместимая сигнатура или ошибка загрузки оставляет предыдущую версию активной. [Как работает нативный HMR](docs/dev-hmr.md#desktop-teyra-run---dev).

Логи разработки показывают время каждого этапа и количество скомпилированных и переиспользованных частей LLVM. Логи идут в stderr. Цвет включён в терминале, `NO_COLOR` отключает его, а `FORCE_COLOR=1` включает в перенаправленном выводе.

### Предвычисление SDK

```sh
TEYRA_SDK_PRECOMPUTE=1 TEYRA_SDK_CACHE_REPORT=1 teyra check /path/to/project
```

Успешная проверка сохраняет объявления SDK, таблицу семантических типов и поддерживаемые проверенные специализации. Пакет привязан к бинарнику компилятора, таргету и выбранным модулям SDK. Teyra читает его из `.teyra-checked` рядом с манифестом SDK. `TEYRA_SDK_CACHE` задаёт другой каталог, а значение `off` отключает пакет. `TEYRA_SDK_CACHE_REPORT=1` показывает, сколько данных удалось переиспользовать.

Независимые задачи анализа ссылок могут выполняться в четырёх процессах. `TEYRA_REFERENCE_JOBS=1` запускает их последовательно.

## Ошибки как значения

Реализованы встроенный `Result<T, E>` и исчерпывающий `match`. Есть `throw error`, эквивалентный `return Err(error)` в функции с явно указанным результатом `Result<T, E>`:

```ve
fn divide(a: int, b: int): Result<int, string> {
    if b == 0 { return Err( "Деление на ноль"); }
    return Ok(a / b);
}

fn main(): int {
    return match divide(84, 2) {
        Ok(value) => value,
        Err(_) => 0,
    };
}
```

`Result` хранит тег и активное значение прямо в агрегате: для числовых вариантов не требуется отдельная heap-аллокация. Поддержаны вложенные результаты, все четыре режима параметров и независимые копии содержимого в образцах. [Семантика и примеры](docs/results.md).

## Массивы и методы

В 0.9 работают методы `push`, `splice`, `move`, `swap`, `slice`, `sort`, `toSorted`, `includes`, `join`, `pop`, `shift`, `at` и другие — всего 48. Алгоритмы написаны на Teyra в `std/collections.te`; в бинарник попадают только используемые специализации и их зависимости.

```ve
let items = [30, 10, 20];
items.push(40);
let removed = items.splice(1, 1);
items.move(0, 2);
let sorted = items.toSorted();
```

Обычные объявленные или импортированные функции также доступны через точку с первым аргументом в роли получателя. Его режим владения определяется сигнатурой. [Контракты и ограничения](docs/collections.md); [исполняемый пример](examples/arrays.te). `pop`, `shift`, `at` возвращают `T | null`; сужение через `match` описано в [nullable.md](docs/nullable.md). В 0.8 добавлены `map`, `filter`, `reduce`, `forEach`, `some`, `every`, `find`, `findIndex`.

## Функции как значения и замыкания

В 0.8 работают нативные функции как значения, стрелочные функции и возвращаемые замыкания. Захваты — независимые неизменяемые снимки значений; для изменения состояния есть явные параметры `&mut`.

```ve
fn makeAdder(base: int): fn(int): int => value => base + value;
// Внутри main:
let add = makeAdder(40);
print(add(2));
print([1, 2, 3].map(value => value * 10));
print([1, 2, 3].reduce((sum, value) => sum + value, 0));
```

[Контракт функций, захватов и стоимости](docs/functions.md); [исполняемый пример](examples/callbacks.te).

## Объединения типов

В 0.7 работают прозрачные `type`-псевдонимы и общие unions с проверяемыми образцами:

```ve
type Value = int | string | null;
fn describe(value: &Value): string {
    return match value {
        number: int => "number",
        text: string => text,
        null => "empty",
    };
}
```

Объединения доступны в массивах, структурах, Result и generic-функциях. [Контракт и ограничения](docs/unions.md). В языке одно значение отсутствия — `null`.

## Обобщённые структуры и enum

В 0.9 работают `struct Box<T>`, `enum Option<T>`, прозрачные `type Alias<T>` и вывод аргументов из полей и контекста. Рекурсивные структуры сохраняют конечный размер через массивы и функции. [Контракт и примеры](docs/generics.md).

Также добавлены пользовательские компараторы `sort`/`toSorted`, `reduceRight`, `findLast`/`findLastIndex`, `flat`/`flatMap`, `pushAllMove` и типизированные `keys`/`values`/`entries`. Итераторы владеют снимком и предоставляют `next()`/`collect()`; [контракты](docs/collections.md).

## Структуры и generics

Поддержаны структуры, массивы всех конкретных типов, именованные параметры типов функций и `std/text` / `std/fs` API. В 0.4 добавлены рекурсивные типы через массивы, `enum` с данными, распространение ошибок через `?` и `std/process`:

```ve
import { push } from "std/collections";
import { clone } from "std/memory";

struct Token { text: string; line: int; }

fn append<T>(values: &mut T[], value: T) { push(values, value); }

fn main() {
    let tokens: Token[] = [];
    append(tokens, new Token { text: "hello", line: 1 });
    let copy = clone(tokens);
    copy[0].text = "independent";
}
```

`clone` создаёт независимую копию массива или структуры; обычное присваивание таких значений передаёт владение. Примитивы и строки копируются. Generic-функции специализируются при компиляции; повторяющийся `T` должен обозначать один тип. Описание синтаксиса и ограничений — в [records.md](docs/records.md), текстовых и файловых API — в [standard-library.md](docs/standard-library.md).

Исходный компилятор на Teyra находится в `compiler/`; для следующей сборки используется сохранённое поколение на Teyra. Rust bootstrap удалён; JSX adapter из `extensions/jsx` подключён к публичному frontend автоматически. Состояние и критерии готовой цепочки — в [self-hosting.md](docs/self-hosting.md).

## Передача параметров

Режим задаётся в сигнатуре, вызов остаётся обычным:

```ts
fn copy(value: string) { /* независимая копия */ }
fn inspect(value: &string) { /* чтение оригинала */ }
fn change(value: &mut string) { value = "changed"; }
fn consume(value: &move string) { /* владение передано */ }

fn main() {
    let text = "hello";
    copy(text);
    inspect(text);
    change(text);
    consume(text);
    // inspect(text); // Ошибка: text уже перемещён.
}
```

Строки и массивы копируются независимо; `let second = first` тоже создаёт копию. `&move` является режимом параметра, а не типом сохраняемой ссылки. Проверяются использование после перемещения, изменение через доступ для чтения и конфликтующие аргументы одного вызова. В0.52 добавлены сохраняемые/возвращаемые ссылки с выводом происхождения и последнего использования; см. [ограничения](docs/references.md).

## Рекурсивный AST и enum

```ve
struct Sum { terms: Expr[]; }
enum Expr { Number(int), Sum(Sum) }

fn evaluate(expression: &Expr): Result<int, string> {
    match expression {
        Expr.Number(value) => { return Ok(value); },
        Expr.Sum(sum) => {
            let total = 0;
            let i = 0;
            while i < sum.terms.length {
                total = total + evaluate(sum.terms[i])?;
                i = i + 1;
            }
            return Ok(total);
        },
    }
}
```

Рекурсивные значения имеют конечный layout через массивы. `?` возвращает ошибку и очищает уже созданные временные значения. Подробности: [enum](docs/enums.md), [Result](docs/results.md), [стандартные API](docs/standard-library.md). В `examples/calculator` lexer, parser, AST и evaluator написаны на Teyra; это проверочный пример, а не полный перенос компилятора.

## Команды

В таблице `teyra` означает собранный исполняемый файл, например `./bin/teyra`.

| Команда | Действие |
|---|---|
| `teyra check examples/hello.te` | Разбор, разрешение импортов, проверка типов и владения без Clang |
| `teyra build examples/hello.te` | Нативная debug-сборка |
| `teyra build examples/hello.te --release` | Нативная сборка с `-O3` |
| `teyra build examples/hello.te -o app` | Сохранение бинарника по указанному пути |
| `teyra run examples/hello.te` | Сборка и запуск |
| `teyra emit-ir examples/hello.te` | Вывод сгенерированного LLVM IR |
| `teyra dev examples/hot.te` | Наблюдение за файлами и замена нативного модуля |
| `teyra dev examples/hot.te --once` | Один успешный запуск dev-модуля без ожидания изменений |

По умолчанию бинарник создаётся в `dist` рядом с входным `.te`-файлом: для `examples/hello.te` это `examples/dist/hello` на macOS/Linux. Кэш находится там же в `.teyra/build`.

`build --target <LLVM-triple>` передаёт цель Clang; `check` и `emit-ir` используют этот флаг для выбора `@cfg`. Поддерживаются только 64-битные семейства `x86_64`, `aarch64` и `arm64`; наличие флага не устанавливает SDK, sysroot или кросс-линкер и не означает проверенную поддержку платформы.

## Dev-обновления и место на диске

`dev` компилирует динамическую библиотеку и вызывает её синхронную `main`. После возврата функции библиотека выгружается. Следующая успешная сборка загружается в тот же хост, который сохраняет именованные целочисленные значения `state`/`setState`.

```sh
./bin/teyra dev examples/hot.te
```

Измените строку или прибавляемое число в примере и сохраните файл. Это уже замена нативного кода с сохранением небольшого состояния, но ещё не HMR произвольного приложения: нет миграции объектов, активных стеков, async-задач и компонентов UI. `std/reactivity` уже предоставляет stores, computed, события, эффекты и scopes; это не означает сохранения их произвольного состояния между заменами кода.

Кэш хранит одну последнюю успешную сборку для каждого профиля `debug`, `release` и `dev`. Устаревшая сборка заменяется автоматически; временные LLVM IR, C и объектные файлы удаляются. Отладочные символы сохраняются, поскольку нужны для работы с готовым бинарником. Временные каталоги после прерывания убираются при следующей сборке, которая дошла до этапа управления кэшем.

Неизменённый проект повторно использует готовый артефакт. При изменении исходников выполняется новая сборка проекта целиком: инкрементального графа функций, отдельного кэширования макросов и общего кэша между проектами пока нет.

## Проверки и границы прототипа

Проверки запускаются компилятором Teyra: `bin/teyra test tests/raw_memory_test.te --jobs 1` и исполнителями `tools/selftests.te`, `tools/corpus.te`, `tools/fixtures.te`, `tools/spec.te`. Точные команды и проверка двух поколений — в [toolchains.md](docs/toolchains.md).

## OTA для приложений

В `runtime/update` добавлен механизм подписанных обновлений. `bin/teyra-updates` создаёт и проверяет пакеты, устанавливает их и запускает desktop-приложение с подтверждением работоспособности и откатом. Полный цикл проверен на macOS ARM64, Linux ARM64 в Docker и Windows x86-64 под Wine.

Мобильный пример для iOS исполняет ограниченный кадр Wasm из подписанного пакета, подтверждает его после показа и восстанавливает предыдущую версию после ошибки. Расширение поддерживаемых операций и проверка на физических устройствах остаются открытыми. [Контракт и команды](docs/ota-updates.md), [проверки desktop](handoff/2026-11-09/ota-platforms/verification.json).
