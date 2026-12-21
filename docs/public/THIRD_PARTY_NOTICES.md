# Third-party notices / Сторонние компоненты

[English README](../../README.md) · [Русский README](../../README.ru.md) · [Credits](CREDITS.md)

## English

This is a navigation and provenance inventory. The original license texts,
copyright notices, scoped grants and per-file terms remain unchanged and take
precedence over this summary. A component used by a host test is not automatically
part of every Skrillex binary. Snapshot: 18 December 2026.

### Project code and scoped grants

| Material | Existing terms and scope |
| --- | --- |
| Original project code | Top-level [LICENSE](../../LICENSE) retains GNU GPL version 3. Source headers record the applicable expressions, including GPL-3.0-or-later. |
| AMD64 source/header closure | [Scoped grant](../amd64-license-grant.md): the stated 34-file original project-owned closure is also offered under GPL-2.0-or-later, retaining earlier GPLv3-or-later grants. This does not relicense the whole repository. |
| Exoboot handoff files | [Scoped grant](../exoboot-handoff-license.md): five explicitly named original handoff/packaging files; earlier GPLv3-or-later grants remain. |
| Compatibility audit | [Transition policy](../license-compatibility.md), [AMD64 inventory scope](../amd64-license-closure.md), retained [GPLv2 text](../../LICENSES/GPL-2.0.txt). Exact combined-build dependencies require their own provenance. |

### Existing default-branch dependencies and tools

| Component / authors | Role | Original terms and source |
| --- | --- | --- |
| Intel XED — Intel Corporation and contributors | Pinned host encoding-data importer and compact generated summary; not the runtime's executable semantics. | [Attribution and pin](../../third_party/intel-xed.md), [Apache-2.0 text](../../third_party/intel-xed.LICENSE.txt). |
| SPIRV-Headers — The Khronos Group and contributors | Pinned grammar importer and summary. | [Attribution and pin](../../third_party/spirv-headers.md), [MIT/per-file inventory](../../third_party/spirv-headers.LICENSE.txt). |
| libnx — libnx Authors | Switch homebrew runtime, version 4.12.0 in the recorded build. | [ISC notice](../../third_party/libnx-4.12.0.LICENSE.txt), [upstream](https://github.com/switchbrew/libnx). |
| deko3d — fincs and contributors | Separate Switch GPU experiment, version 0.5.0. | [Zlib notice](../../third_party/deko3d-0.5.0.LICENSE.txt), [upstream](https://github.com/devkitPro/deko3d). |
| UAM — fincs; imported Mesa authors including Brian Paul | External GLSL-to-DKSH compiler, version 1.1.0. | [Full original/imported license inventory](../../third_party/uam-1.1.0.LICENSE.txt), [upstream](https://github.com/devkitPro/uam). |
| GCC runtime / Newlib — respective upstream authors | Target toolchain/runtime archives in devkitPro builds. | [GCC runtime exception](../../third_party/gcc-16.1-runtime.LICENSE.txt), [Newlib per-component notices](../../third_party/newlib-4.6.0.20260123.LICENSE.txt). |
| QEMU, GitHub Actions, C/Python toolchains, SPIRV-Tools | External build and verification tools; not bundled as tools in the core repository. | [Existing inventory and upstream links](../../third_party/README.md). |
| Work Sans — Work Sans Project Authors | Bundled Regular/Bold font sources used to outline the new SVG typography. | [SIL OFL 1.1](../../design/public-identity/FONT-LICENSE.txt), [upstream](https://github.com/weiweihuanghuang/Work-Sans). Copyright 2019 Work Sans Project Authors. |

### Integration-branch material

The following links point to the inspected P0/P1 revisions. This documentation
does not import their implementation into the default branch.

| Component | Provenance and role |
| --- | --- |
| Berkeley SoftFloat Release 3e with Bochs adaptations | Pinned Bochs `0fa85971024ed751d9660a3c9fdc56df07e6984b`. John R. Hauser / The Regents of the University of California; retained BSD 3-clause terms and Bochs source provenance. [Pinned vendor directory](https://github.com/Garyu-tt/skrillex/tree/b3a033fa20ade974e2ad7276a0cd155670b989cc/third_party/bochs-softfloat3e), [COPYING](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/third_party/bochs-softfloat3e/upstream/COPYING.txt). Wrapper code has its own GPLv3-or-later terms. |
| virglrenderer and native graphics stack | Optional unchanged upstream renderer, pinned 1.3.0 source in [GPU #1693](https://github.com/Garyu-tt/skrillex/pull/1693). [Adapter/transport documentation](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/virtio-gpu.md); host driver and linked dependencies retain their own notices. |
| libslirp | Optional native networking through upstream host sockets. [Host adapter and source/evidence references](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/host-user-network.md). This is not a new TCP/IP implementation. |
| libevdev | Optional native input backend. [Runner and dependency instructions](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/replay-input.md). |
| Zstandard | Optional original-kernel payload loader and compressed disk experiments. [Loader source/dependency contract](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/linux-native-kernel-loader.md). |
| Linux, BusyBox and distribution inputs | Separate experimental input packages. Retained [kernel/toolchain notices](https://github.com/Garyu-tt/skrillex/tree/4bc036c889938c3a5ec9628d3bb9ba8c9d6b86c7/docs/evidence/p0-physical-linux-shell-20261217/minimal-kernel/licenses), [BusyBox input notices](https://github.com/Garyu-tt/skrillex/tree/4bc036c889938c3a5ec9628d3bb9ba8c9d6b86c7/docs/evidence/p0-physical-linux-shell-20261217/shell-asset/licenses), [S27 musl build provenance](https://github.com/Garyu-tt/exoboot/tree/711f21f972383b73df945f0c9f72648e64b15332/docs/evidence/p0-musl-shell-20261218). |
| Exoboot, Hekate/Nyx and L4T/Switchroot | Boot and ARM64 host side of the physical experiment, outside the CPU-core build. [Exoboot repository](https://github.com/Garyu-tt/exoboot), [exact physical path](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/P0-PHYSICAL-LINUX-20261217.md). Original upstream authorship remains with its authors. |

The original [third_party inventory](../../third_party/README.md) is retained.
Its research-candidate section describes an earlier scope; P1's linked evidence
records subsequent optional integrations. LLVM/Ghidra/Remill references in the
architecture notes are research references, not an assertion that those runtimes
are bundled. No third-party authorship is transferred to project contributors or
AI agents by this presentation.

## Русский

Это навигационный реестр происхождения. Оригинальные лицензии, уведомления,
ограниченные разрешения и условия отдельных файлов сохранены и имеют приоритет
над кратким описанием. Компонент хостового теста не обязательно входит в каждую
сборку Skrillex. Срез: 18 декабря 2026 года.

В корне сохранён GPLv3; заголовки исходников уточняют применимые выражения.
Отдельное разрешение GPL-2.0-or-later охватывает указанное ядро из 34 файлов AMD64,
ещё одно — пять файлов handoff/упаковки. Прежние разрешения GPLv3-or-later
сохраняются. Эти документы не перелицензируют репозиторий целиком; GPLv2 и
правила аудита оставлены на месте.

Таблицы выше связывают каждый компонент с оригинальными условиями и источником:

- Intel XED — импорт данных кодировок, Apache-2.0; SPIRV-Headers — грамматика с MIT и исключениями отдельных файлов. Метаданные не выдаются за реализованную семантику.
- libnx Authors / switchbrew — ISC; deko3d от fincs — Zlib; UAM от fincs включает отдельные уведомления Mesa, в том числе Brian Paul.
- GCC runtime и Newlib — соответствующие исключения и условия компонентов; QEMU, Actions, компиляторы, Python и SPIRV-Tools — внешние инструменты.
- Work Sans Project Authors — шрифты Regular/Bold для векторной типографики, copyright 2019, SIL OFL 1.1; текст лицензии включён в исходники оформления.
- В P1 используется закреплённый SoftFloat 3e с адаптациями Bochs: John R. Hauser, The Regents of the University of California и авторы Bochs; исходные BSD 3-clause уведомления сохранены, обёртка имеет собственные GPLv3-or-later условия.
- virglrenderer, libslirp, libevdev и Zstandard относятся к опциональным интеграциям P1. Ссылки указывают точную ревизию и роль; их код не импортирован этим оформлением в main.
- Linux, BusyBox, musl и пакеты дистрибутивов — отдельные входные данные экспериментов; Hekate/Nyx, Exoboot и L4T/Switchroot — загрузочная и хостовая сторона физического пути.

Существующий `third_party/README.md` сохранён. Его раздел исследовательских
кандидатов отражает более ранний этап, последующие интеграции описаны в P1.
Упоминание LLVM/Ghidra/Remill в архитектуре не означает поставку этих сред
в составе ядра. Авторство сторонних разработок не присваивается участникам
проекта или ИИ-агентам.

## Shared presentation artwork

The original Exoboot geometry and Work Sans notices are recorded in
[ASSET_NOTICES.md](../../design/public-identity/ASSET_NOTICES.md). Reused geometry
retains its original GPL-2.0-only provenance; the new Skrillex mark is a distinct
drawing. This presentation does not relicense runtime code.
