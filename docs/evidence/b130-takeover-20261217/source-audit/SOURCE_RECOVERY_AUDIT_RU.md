# Сверка восстановленных исходников B130

## Результат

Проверены все 16 файлов исходников из двух незакоммиченных worktree snapshot. Девять файлов совпадают с B130 побайтно. Для остальных семи файлов проверены изменения относительно исходной базы и B130: функциональность RTC и ABI2 уже интегрирована, большинство различий обусловлено последующим развитием кода. Единственный выявленный полезный фрагмент, отсутствующий в B130, — подключение ABI2/layout/C++ regression-тестов к общим `make check` и `make check-aarch64` из старого ABI2 Makefile.

Восстановленные файлы нельзя копировать поверх B130 целиком: это откатит общий timebase, UART, дополнительные тесты, shared replay runtime и последующую работу Profile16.

## Зафиксированные источники

- B130: `704b7117047be380b02634d2673022a04a2b4084` в `/workspace/scratch/cab492c50379/skrillex-b130`.
- `skrillex-exodus`: база `0df159ac71fd90e3a88581de5e3a6ceb4fe497a2`, snapshot `/workspace/scratch/cab492c50379/handoff/snapshots/skrillex-exodus`.
- `skrillex-profile16-abi2`: база `b2c3679d124a88580b80bf7f8c24caf9e90614c6`, snapshot `/workspace/scratch/cab492c50379/handoff/snapshots/skrillex-profile16-abi2`.
- Обе базы являются предками B130; проверено `git merge-base --is-ancestor`.
- В `worktree-index.json` вне `build*` и `__pycache__` перечислено ровно 16 файлов, все находятся в этих двух snapshot. Удалений/переименований среди указанных исходников нет.
- Совокупный размер 16 исходников: 298 101 байт. Это не размер полного архива: receipt полного снимка сообщает 2 968 файлов в 22 деревьях и 1 044 571 429 байт.

Для сравнения использованы `git show <фиксированный SHA>:<путь>` и реальные байты snapshot, а не изменяемое рабочее дерево B130. Исходные репозитории не изменялись; сборки и тесты в рамках этой сверки не запускались. Все выводы о наличии кода относятся к сравнению исходников, не к успешности runtime-проверок.

## Каждый файл: exodus

| Файл | Относительно исходной базы | Относительно B130 | Решение |
| --- | --- | --- | --- |
| `include/skrillex/x64_rtc.h` | Новый файл | Побайтное совпадение | Уже сохранён в B130 |
| `source/x64_rtc.c` | Новый файл | Побайтное совпадение | Уже сохранён в B130 |
| `tests/x64_rtc_regression.c` | Новый файл | Побайтное совпадение | Уже сохранён в B130 |
| `Makefile` | Источники RTC, RTC host/AArch64 tests и зависимости replay/HLT | Все добавления RTC сохранены; B130 дополнительно подключает UART, общий replay и последующие Profile16 targets | Не переносить старый файл |
| `tests/linux_replay_cli.py` | CMOS read/write/status/century, NMI/index, delay port и fault cases | Все новые RTC cases сохранены; helper обобщён с `rtc_guest` до `io_guest`; B130 добавляет последующие проверки | Оставить B130 |
| `tests/x64_pit_hlt_wake_regression.c` | Дополнительный аргумент `rtc = NULL` у wake | RTC-аргумент сохранён, добавлены UART и проверки timebase/приоритетов/лимитов | Оставить B130 |
| `tools/linux/replay.c` | RTC state/init/port routing, продвижение времени, RTC wake counters | Устройства и исполнение вынесены в `replay_system.c`; CLI вызывает `replay_devices_init` и `replay_execute`; RTC сохранён | Оставить общую реализацию B130 |
| `tools/linux/replay_clock.h` | RTC deadline вместе с PIT, счётчик RTC wake | Заменено более полной общей моделью PIT/RTC/UART с 8:1 Profile16 clock | Не восстанавливать старый timebase |

## RTC и timebase: что именно сохранено и развито

В B130 RTC header, implementation и самостоятельный regression test совпадают со snapshot побайтно. RTC включён в обе общие матрицы через `EXODUS_TESTS` (`Makefile`, строки 87–90 фиксированного B130). Код впервые появился в истории B130 в `c865af9`, чей commit message прямо указывает на сохранённый RTC.

Старый snapshot продвигает PIT после runner slice и отдельно RTC на `result.instructions`. Его wake рассматривает два срока: PIT и RTC. Это ранняя реализация, а не пропущенная новая работа.

B130 сохраняет и расширяет её:

1. `ReplayBus.clock` объединяет PIT, PIC, RTC и UART. В `replay_system.c:25–35` время предыдущих инструкций учитывается перед каждым port I/O, в том числе перед ошибочной операцией. На конце slice учитывается лишь ещё не учтённый остаток.
2. Источник прошедшего времени — retired instructions, не доступный гостю для записи TSC. `elapsed` сбрасывается на новом вызове runner, дробная `phase` сохраняется.
3. Для Profile16 устройство получает один tick на восемь retired/core cycles с reset (`SKR_LD16_CYCLES_PER_TICK = 8`, `.divided = profile16`). Исходный lab-режим остаётся 1:1.
4. HLT проверяет отсортированные сроки PIT/RTC/UART, соблюдает IRQ masks и приоритет PIC, сохраняет UART callbacks. На совпадающем сроке категория wake определяется реально выбранным IRQ.
5. При исчерпанном лимите вызовов/инструкций проверка возможности wake является наблюдением: `idle == NULL` не меняет живые часы, PIC, RTC или UART. Pending IRQ не расходует время и сохраняет дробную фазу.
6. При реальном idle advance TSC продвигается на `ticks * 8 - phase` в Profile16, а фаза сбрасывается на границе peripheral edge.
7. Срок PIT берётся через `skr_x64_pit8254_deadline`, а не непосредственно из `pit->counter`, что сохраняет последующую поддержку software strobe/trailing edge.

Эти изменения прослеживаются через `58af283` (учёт времени до I/O), `cc40e41` (HLT у лимитов без продвижения), `a14a661` (8:1 timebase), `31f6838` (8254 strobes/trailing edge). UART и его участие в общей модели развиты в `ff726f8`.

В тесте CLI ожидаемый PIT count изменён с 4 в snapshot на 3 в B130 именно вследствие продвижения времени до I/O. Возвращать старое ожидание нельзя. Проверки CMOS из snapshot сохранены с теми же ожидаемыми значениями.

## Каждый файл: ABI2

| Файл | Относительно исходной базы | Относительно B130 | Решение |
| --- | --- | --- | --- |
| `include/skrillex/linux_direct16.h` | Новый файл | Побайтное совпадение | ABI2 контракт сохранён |
| `source/linux_direct16_abi.c` | Новый файл | Побайтное совпадение | ABI2 encode/decode/validation сохранены |
| `source/linux_direct16_layout.c` | Новый файл | Побайтное совпадение | Layout implementation сохранён |
| `tests/linux_direct16_abi_regression.c` | Новый файл | Побайтное совпадение | ABI regression сохранён |
| `tests/linux_direct16_cpp_linkage_direct_first.cpp` | Новый файл | Побайтное совпадение | Первый порядок include сохранён |
| `tests/linux_direct16_cpp_linkage_machine_first.cpp` | Новый файл | Побайтное совпадение | Второй порядок include сохранён |
| `tests/linux_direct16_layout_regression.c` | Новый файл | B130 содержит исходные проверки и дополнительный VirtIO aperture/DMA regression | Оставить расширенный B130 test |
| `Makefile` | ABI/layout build targets, явные проверки, C++ linkage rules, подключение к общим матрицам | Правила и явные проверки сохранены; общие check-включения отсутствуют | Перенести только полезные зависимости по отдельному решению интегратора |

ABI2 код и C++ tests вошли в историю B130 в `2f46571`. Layout regression B130 дополнительно проверяет, что VirtIO-MMIO aperture `0xf0000000` не перекрывается RAM/e820, MMIO не выдаётся как RAM, доставка сектора работает в последнюю sparse RAM-область, used-ring/IRQ/ack согласованы. Сам `linux_direct16_layout.c` не менялся относительно snapshot.

## Единственная оставшаяся полезная часть snapshot

Старый ABI2 `Makefile` подключал:

- `linux-direct16-abi` и `linux-direct16-layout` к `HOST_TESTS`;
- эти же тесты к `AARCH64_TESTS`;
- `check-linux-direct16-cpp-linkage` к общей цели `check`.

В фиксированном B130 `Makefile:81–85` этих тестов нет в общих списках; `Makefile:915–923` не добавляет явные ABI2/layout/C++ цели в `check`/`check-aarch64`. Следовательно, успешный обычный `make check` сам по себе не означает, что ABI2 regression/layout/C++ linkage были проверены. Это различие в охвате тестов, не потеря ABI2 реализации.

Явные цели присутствуют:

- `check-linux-direct16` (`Makefile:346–351`) запускает ABI, layout, boot, report и оба C++ include-order linkage tests.
- `check-linux-direct16-aarch64` (`Makefile:686–689`) запускает ABI и layout под AArch64.
- `check-linux-direct16-cpp-linkage` (`Makefile:548–563`) исполняет оба теста и проверяет отсутствие C++ name mangling у публичных C функций.
- `check-linux-direct16-large` остаётся отдельной тяжёлой проверкой.

Минимальное восстановление именно отсутствующей части исходного замысла — добавить ABI/layout в обе общие матрицы и C++ linkage в prerequisites общей `check`, сохранив существующие `check-linux-replay`, все новые зависимости, `-UNDEBUG` и текущие реализации. Это рекомендация, а не выполненное изменение; Makefile находится в работе других агентов.

## Что сохранять при recovery

- Не удалять исходные 16 snapshots, их базовые SHA и receipt: это provenance незакоммиченного состояния.
- Дальнейшую разработку вести от B130, а не накладывать старые файлы целиком.
- Сохранить RTC и ABI2 файлы в том виде, в котором они уже находятся в B130; отдельных дублирующих реализаций не требуется.
- Сохранить новый shared clock, per-I/O accounting, UART deadlines, read-only cap probes, 8:1 phase handling и VirtIO sparse DMA checks.
- Зафиксировать вопрос подключения ABI2 тестов к общим матрицам как отдельную небольшую интеграцию.
- Build outputs из полного архива — свидетельства прежних запусков, не основание утверждать, что текущий B130 прошёл тесты. В этой сверке они не исполнялись.

## Машиночитаемые доказательства

В этом же каталоге находятся:

- `inventory.json`: все 16 файлов, размер и SHA-256 snapshot, SHA-256 base/B130, побайтное равенство, классификация и заметки.
- `provenance.json`: фиксированный SHA B130, базы, ancestry и границы проверки.
- `<snapshot-name>/<source-path>.base.diff`: изменение от исходной базы к snapshot.
- `<snapshot-name>/<source-path>.b130.diff`: изменение от B130 к snapshot. Направление важно: удаляемые строки в этих diff относятся к более новому B130.

Всего создано 32 diff-файла, включая пустые diff для девяти побайтных совпадений с B130. Git refs, коммиты, push и PR в рамках этой работы не создавались.
