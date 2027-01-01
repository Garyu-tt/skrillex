# Status and evidence / Состояние и доказательства

[English README](../../README.md) · [Русский README](../../README.ru.md) · [Roadmap / План](ROADMAP.md)

## English

**Audit snapshot: 18 December 2026.** The default branch, integration branches,
host tests and physical experiments are distinct scopes. The publication work
changes documentation and artwork; it does not merge the P0/P1 implementation.

### Revisions inspected

| Scope | Revision and review |
| --- | --- |
| Default `main` | [`eb5cd79e192554eef3b8a71f49257730c673d2d2`](https://github.com/Garyu-tt/skrillex/commit/eb5cd79e192554eef3b8a71f49257730c673d2d2), 13 December: profile15 native arena mapping. |
| Accepted physical S27 source | [`e1bda71c0515d03f6f1f3f421e4a15189058e3b3`](https://github.com/Garyu-tt/skrillex/commit/e1bda71c0515d03f6f1f3f421e4a15189058e3b3), published equivalent of local `19f53a8d2926f6ae1d70a9bd503b45d6a2170ce8`; tree `3503f5a647ef346e73b9ddd15f6d0115e3b50fb0`. |
| P0 draft #1668 | [`4bc036c889938c3a5ec9628d3bb9ba8c9d6b86c7`](https://github.com/Garyu-tt/skrillex/commit/4bc036c889938c3a5ec9628d3bb9ba8c9d6b86c7). Later than the accepted S27 executable. |
| P1 integrated runtime #1696 | [`4348d94fb02d98e84c28ff6bdbc4f1d80adb6d24`](https://github.com/Garyu-tt/skrillex/commit/4348d94fb02d98e84c28ff6bdbc4f1d80adb6d24). Stacked on GPU draft #1693. |
| P1 continuation #1704 | [`b3a033fa20ade974e2ad7276a0cd155670b989cc`](https://github.com/Garyu-tt/skrillex/commit/b3a033fa20ade974e2ad7276a0cd155670b989cc). CPU component/evidence work follows the frozen physical binaries. |

### What the observations establish

| Observation | Confirmed boundary | Still outside this evidence |
| --- | --- | --- |
| Main translation foundation | AMD64/IA-32 lifters, scalar USIR, conservative optimization, AArch64 emitter, native-code boundary and bounded cache; RAM/MMIO and a single-vCPU system model. [Source guide](../usir.md), [Machine](../machine.md). | Complete x86 ISA, arbitrary guest compatibility, general Windows application support. |
| S27 physical Switch Lite | Diagnostic Linux 6.12.117, musl BusyBox `/init`, interactive guest response, `uname -m = x86_64`. Guest UART was mirrored to the ARM64 host console and captured from real `/dev/fb0`. [Immutable acceptance](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/P0-PHYSICAL-LINUX-20261217.md). | Stock Ubuntu acceptance, persistent installation, direct bare-metal ownership, guest graphics or optical camera evidence. |
| P1 virtual/native device components | Standard net/input/GPU endpoint work; upstream native backends; physical VirGL transport tests with checked pixels. [GPU #1693](https://github.com/Garyu-tt/skrillex/pull/1693), [runtime #1696](https://github.com/Garyu-tt/skrillex/pull/1696). | Completed guest display stack, interactive KDE, sustained performance measurements. |
| Recovered physical S30 | Original Ubuntu kernel loaded its `virtio_gpu` driver and reported a framebuffer, one scanout and two capsets. Diagnostic init reported `driver-load-only`. [Frozen continuation report](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/P1-CONTINUATION-20261218.md). | Guest composition or a full stock rootfs desktop. |
| Physical S31 | Unchanged Ubuntu kernel reached `/init`; original glibc rejected the incomplete AMD64 baseline and init exited, producing a kernel panic. Final logs and COW state are preserved in [Exoboot #290](https://github.com/Garyu-tt/exoboot/pull/290). | A successful distribution boot. Later CPU changes were not part of this frozen run. |
| Hosted honest-CPU control | With partial-FPU advertising removed, the unchanged kernel reported no FPU before `/init`. Original logs and external stop identity are retained in [the sealed packet](https://github.com/Garyu-tt/skrillex/tree/26d89539e2534dd3d090b450769e9be7e5982cf9/docs/evidence/p1-stock-honest-cpu-20261218). | Physical Switch acceptance or a successful userland launch. |

S27 used an ARM64 L4T RAM host. A native AArch64 executable is not by itself a
proof of direct bare-metal operation or of native emission for every guest
instruction. The accepted bundle binds the actual implementation and inputs.

### Tests and reproducibility

The README quickstart was executed against the audited main source during this
presentation change: `make -j2 host x64-fixtures check-x64-cli` passed. It checked
the PE32+/ELF64 return value, memory fixtures, denied store and deterministic
140-byte AOT entry artifact. This is a local host check, not a new hardware run.

The latest five Actions runs inspected for P1 head `b3a033fa` were successful:

| Workflow | Run |
| --- | --- |
| X86 software floating-point foundation | [50388857907](https://github.com/Garyu-tt/skrillex/actions/runs/50388857907) |
| X87 extended-precision numerical foundation | [50388857774](https://github.com/Garyu-tt/skrillex/actions/runs/50388857774) |
| SSE and SSE2 guest arithmetic | [50388857718](https://github.com/Garyu-tt/skrillex/actions/runs/50388857718) |
| AMD64 baseline component integration | [50388857669](https://github.com/Garyu-tt/skrillex/actions/runs/50388857669) |
| Factory evidence intake | [50388857648](https://github.com/Garyu-tt/skrillex/actions/runs/50388857648) |

These are component/CI observations at a particular revision, not acceptance
of a complete x86 CPU contract. The [CPU integration note](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/P1-CPU-INTEGRATION-20261218.md)
and [x87 coverage](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/P1-X87-COVERAGE-20261218.md)
retain detailed scope. The releases endpoint returned no published releases at
this audit; [the release page](https://github.com/Garyu-tt/skrillex/releases)
is the current authority for later distributions.

## Русский

**Срез аудита: 18 декабря 2026 года.** Основная ветка, интеграционные ветки,
хостовые тесты и физические эксперименты — отдельные области доказательств.
Оформление меняет документацию и графику, не объединяя реализацию P0/P1.

В таблице ревизий выше закреплены main `eb5cd79e`, принятый исходный код S27
`e1bda71c` (эквивалент локального `19f53a8d` с тем же деревом), более поздняя
голова P0 `4bc036c8`, интеграция P1 `4348d94f` и продолжение P1 `b3a033fa`.
Более поздние коммиты не меняют идентичность ранее испытанного бинарного файла.

| Наблюдение | Что подтверждено | Что остаётся за границами |
| --- | --- | --- |
| Основа main | Поднятие AMD64/IA-32, скалярная USIR, консервативная оптимизация, генератор AArch64, исполняемая память и ограниченный кэш; RAM/MMIO и модель одного vCPU. | Полная ISA x86, произвольные гости и общая совместимость с Windows. |
| Физический S27 | Диагностическое ядро 6.12.117, musl BusyBox `/init`, интерактивный ответ и `uname -m = x86_64`; гостевой UART отражён в консоли ARM64-хоста, пиксели взяты из `/dev/fb0`. | Штатная Ubuntu, постоянная установка, прямое владение аппаратурой без хоста, графика гостя или фотография с камеры. |
| Компоненты P1 | Стандартные net/input/GPU и нативные бэкенды; физические проверки транспорта VirGL с проверенными пикселями. | Полный графический стек гостя, интерактивная KDE и длительные измерения производительности. |
| Физический S30 | Оригинальное ядро Ubuntu загрузило `virtio_gpu` и сообщило о framebuffer, одном scanout и двух capset. Диагностический init указал `driver-load-only`. | Композиция гостя или полный графический сеанс штатного rootfs. |
| Физический S31 | Неизменённое ядро дошло до `/init`; оригинальная glibc отвергла неполный AMD64 baseline, init завершился и вызвал panic. Логи и COW сохранены в Exoboot #290. | Успешная загрузка дистрибутива. Последующие исправления CPU отсутствовали в этом бинарном файле. |
| Честный CPU-контракт на хосте | После отключения объявления частичной FPU неизменённое ядро сообщило об отсутствии FPU до `/init`; логи и идентичность внешнего завершения сохранены. | Приёмка на физическом Switch или успешный запуск пользовательской среды. |

Все первичные источники привязаны к строкам английской таблицы выше. S27 работал
через L4T ARM64 в RAM. Нативный бинарный файл AArch64 сам по себе не доказывает
работу без хостовой ОС или генерацию нативного кода для каждой гостевой инструкции.

При подготовке оформления на проверенной основной ветке выполнен
`make -j2 host x64-fixtures check-x64-cli`: возврат PE32+/ELF64, тесты памяти,
запрещённая запись и детерминированный 140-байтный AOT-артефакт прошли проверку.
Это хостовая проверка, нового аппаратного запуска не было.

Пять проверенных Actions для `b3a033fa` в таблице выше завершились успешно:
программная арифметика x86, extended precision x87, SSE/SSE2, интеграция AMD64
baseline и приём доказательств. Это результаты компонентов для конкретной
ревизии, а не приёмка полного CPU-контракта. Детальные границы остаются в
заметках по интеграции CPU и покрытию x87. На момент аудита опубликованных
релизов не было; актуальное состояние показывает страница релизов.


## Review snapshot — 2 January 2027

This note records the connected GitHub review and workflow state observed for the borrowed-USIR workstream. It is an audit record, not a new acceptance claim.

| Workstream | Observed state | Acceptance boundary |
| --- | --- | --- |
| Borrowed-range overlap, [#2197](https://github.com/Garyu-tt/skrillex/pull/2197) | Open, Draft; Sourcery COMMENTED review exists | That automated review is not independent human approval |
| Initialization boundaries, [#2196](https://github.com/Garyu-tt/skrillex/pull/2196) | Open, Draft | Exact-head checks and independent review remain separate requirements |
| Scratch capacity regressions, [#2193–#2195](https://github.com/Garyu-tt/skrillex/pulls) | Open, Draft | Tests do not imply a change to the default-branch API contract |

For #2197 head `0d229e1622a0c564f3788b1cda3761d9b18e0c64`, the observed pull-request workflows include Universal **success**, Factory Evidence Intake **success**, and Linux direct ELF4 runtime **failure**. The ELF4 failure remains unresolved and must not be attributed to the USIR patch without log-level evidence. No Sourcery action or repeat review was requested for this snapshot.


### ELF4 failure detail for #2197

The failed `freestanding-profile14` job in [Linux direct ELF4 runtime run 121](https://github.com/Garyu-tt/skrillex/actions/runs/53194796702) reached the runtime build and image-inspection step. The three generated 2 MiB images were produced, but their SHA-256 values did not match the workflow's pinned identities:

| Variant | Pinned SHA-256 | Observed SHA-256 |
| --- | --- | --- |
| Standard | `70cfe0f3896bd819ea04165d2196bbe4f6db4b926559a72d920ac00c20a1511f` | `88811c2616b6a7adb21962a9ed10a94e5aa4a14b7aed4b4113f63cdf6ac6406d` |
| Progress | `f14742d0fb014d0a3486f9ed3d4cf4c3136b5c98a6f9d579dc34e2207a52ecb6` | `138d77fc6c6b42866bb9282e97cd6b9a742685cfb4159bfab42282c641348627` |
| Cache-MMU | `fc396a9f7adae01b340dcc32c765ae4bb3ac599532fc4bd2a507ca361226a90e` | `4e974f5d52700dc3cc6b59f8edfda2cccb8f2590ee1b1175cf17c953abf271ee` |

This is a pinned-artifact identity mismatch, not a compiler diagnostic. The log does not establish whether the new USIR source is the sole cause. Do not replace the pinned hashes merely to make CI green: first establish the intended runtime inputs, compare the produced ELF/map and linker layout with the accepted baseline, and obtain a reproducible artifact review.
