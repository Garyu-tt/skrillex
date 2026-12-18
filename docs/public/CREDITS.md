# Credits and acknowledgements / Авторство и благодарности

[English README](../../README.md) · [Русский README](../../README.ru.md) · [Third-party notices](THIRD_PARTY_NOTICES.md)

## English

### Project authorship

**Mirbi (Garyu-tt)** is the founder, author of the project concept and its
architectural direction. This attribution follows the founder's explicit
statement for the public presentation. He defines requirements and acceptance
criteria and invests personal funds, computing resources and time in the work.

### Recorded development contributions

The table gives inspectable examples, not an exhaustive allocation of every
line. A Git author or committer field identifies a recorded contribution; it
does not, on its own, establish copyright ownership or identify who supplied
every idea. Work published through Garyu-tt can include agent-assisted work.

| Recorded identity | Confirmed contribution examples |
| --- | --- |
| **Garyu-tt / Mirbi** | Project direction and public integration history. The [main history](https://github.com/Garyu-tt/skrillex/commits/eb5cd79e192554eef3b8a71f49257730c673d2d2/) and [P1 continuation](https://github.com/Garyu-tt/skrillex/pull/1704) preserve the associated changes and review context. |
| **Codex** | AMD64 lifting, AArch64 emission and regression work in [3108507b](https://github.com/Garyu-tt/skrillex/commit/3108507b9b8fb0ed509d58e1fac4aae19e58e013); translation/cache foundation in [fd0b022c](https://github.com/Garyu-tt/skrillex/commit/fd0b022c390d9a6a187417288f32c39745ea4b77). |
| **ChatGPT** | Bounded RAM-host guest console and its tests/evidence in [c61856a4](https://github.com/Garyu-tt/skrillex/commit/c61856a43240729904faa382dbe24ade746b3324); B130 recovery and handoff documentation in [366337e5](https://github.com/Garyu-tt/skrillex/commit/366337e59c799df2ec7b2c2d0fc3b1fbcde3dc68). The console commit records ChatGPT as author and Codex as committer. |
| **Yukine / Юкине** | Checked flat qword-memory ADD translation in [4072a632](https://github.com/Garyu-tt/skrillex/commit/4072a632b1e109c8c92f534438a3c0b5069ca601), plus ISA regression and checkpoint work in the preserved history. |
| **Mechanicus Chat QA** | Ring-alias and metadata preservation regression in [74b558ed](https://github.com/Garyu-tt/skrillex/commit/74b558edd9486e3c53678cc6f2d06eb4972c0f24). |

Large language models and autonomous agents are an active part of the development
method: implementation, research, optimization, debugging and testing under human
direction, with independent agents checking one another's work. Their assistance
does not replace the authorship of imported code, specifications or research.
See the founder's [development philosophy](../../README.md#development-philosophy).

### Никс (Nix): attribution boundary

The founder explicitly requested credit for **Никс (Nix)** and for the materials
he authored. The 18 December 2026 audit of the accessible Skrillex source,
full local Git history, P0/P1 records and GitHub searches did not establish a
file, commit or original material that can be reliably assigned to that identity.
No code, design or research contribution is assigned by inference. This remains
an unresolved provenance item to complete when an attributable source is available.
**Nix is not silently equated with Hekate's Nyx interface.**

### Acknowledgements

Thanks to the upstream authors and communities whose work makes this research
possible. Their exact notices remain authoritative:

- **Intel Corporation and Intel XED contributors** for encoding data and x86 documentation; [pinned provenance](../../third_party/intel-xed.md).
- **The Khronos Group and SPIRV-Headers contributors** for the SPIR-V grammar; [pinned provenance](../../third_party/spirv-headers.md).
- **libnx Authors / switchbrew**, **devkitPro** and **fincs** for Switch development tools, libnx, deko3d and UAM; [retained notices](../../third_party/README.md).
- **Brian Paul and the Mesa/Nouveau contributors** for the graphics work whose notices are retained in UAM and whose native stack informs the graphics experiments; [UAM's full inventory](../../third_party/uam-1.1.0.LICENSE.txt).
- **John R. Hauser**, **The Regents of the University of California**, and **Bochs contributors** for the pinned SoftFloat/Bochs arithmetic used in P1; [upstream files and notices](https://github.com/Garyu-tt/skrillex/tree/b3a033fa20ade974e2ad7276a0cd155670b989cc/third_party/bochs-softfloat3e).
- **Linux, BusyBox, musl, glibc, Ubuntu/Debian and Switchroot contributors** for the guest and native-host foundations used in the recorded experiments; [physical input provenance](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/P0-PHYSICAL-LINUX-20261217.md).
- **QEMU, GCC, Clang/LLVM, Python, SPIRV-Tools, libslirp, libevdev, virglrenderer and Zstandard contributors** for build, verification or optional native services. Their roles differ; a reference is not a claim that their code is vendored in the core. [Dependency map](THIRD_PARTY_NOTICES.md).
- **Work Sans Project Authors** for the presentation typeface, under SIL OFL 1.1; [bundled font license](../../design/public-identity/FONT-LICENSE.txt).

The 2026 public presentation—bilingual README, new vector identity and explanatory
diagrams—was developed with ChatGPT under Mirbi's direction. Recorded screenshots
retain their original provenance; new diagrams and device compositions are
identified as such. Existing code and notices are not relicensed by this work.

## Русский

### Авторство проекта

**Mirbi (Garyu-tt)** — основатель, автор концепции и архитектурного направления.
Атрибуция основана на его прямом указании для публичного оформления. Он задаёт
требования и критерии приёмки, вкладывает личные средства, вычислительные ресурсы
и время.

### Подтверждённые вклады

Таблица выше содержит проверяемые примеры, а не исчерпывающий список авторов каждой
строки. Поле Git author/committer фиксирует участие в записи изменения и само по
себе не доказывает владение авторскими правами или происхождение каждой идеи.
Изменения от Garyu-tt могут включать работу с агентами.

| Записанная идентичность | Подтверждённый вклад |
| --- | --- |
| **Garyu-tt / Mirbi** | Направление проекта и публичная история интеграции; ссылки на main и P1 сохранены выше. |
| **Codex** | Поднятие AMD64, генерация AArch64 и регрессии `3108507b`; основа трансляции и кэша `fd0b022c`. |
| **ChatGPT** | Ограниченная консоль гостя в RAM-хосте, тесты и доказательства `c61856a4`; восстановление и handoff B130 `366337e5`. Для консоли автором записан ChatGPT, коммиттером — Codex. |
| **Yukine / Юкине** | Трансляция проверяемого ADD в qword-памяти `4072a632`, регрессии ISA и работа с контрольными точками. |
| **Mechanicus Chat QA** | Регрессия алиасов кольца и сохранения метаданных `74b558ed`. |

LLM и автономные агенты активно участвуют в реализации, исследованиях,
оптимизации, отладке и тестировании под руководством человека; независимые
агенты проверяют работу друг друга. Этот вклад не заменяет авторство стороннего
кода, спецификаций или исследований. См. [философию разработки](../../README.ru.md#философия-разработки).

### Никс (Nix): границы атрибуции

Основатель прямо попросил указать **Никса (Nix)** и авторство его материалов.
Аудит доступных исходников Skrillex, полной локальной истории Git, записей P0/P1
и поиска GitHub от 18 декабря 2026 года не установил файл, коммит или первичный
материал, надёжно связанный с этой идентичностью. Вклад в код, дизайн или
исследования не приписан по догадке. Происхождение остаётся открытым пунктом
до появления атрибутируемого источника. **Nix не отождествлён с интерфейсом Nyx из Hekate.**

### Благодарности

Список первичных источников и уведомлений выше относится к тем же авторам:
Intel Corporation/XED; Khronos/SPIRV-Headers; libnx Authors, switchbrew,
devkitPro и fincs; Brian Paul и участники Mesa/Nouveau; John R. Hauser,
The Regents of the University of California и участники Bochs; сообщества
Linux, BusyBox, musl, glibc, Ubuntu/Debian и Switchroot; разработчики QEMU,
GCC, Clang/LLVM, Python, SPIRV-Tools, libslirp, libevdev, virglrenderer и Zstandard;
Work Sans Project Authors. Их роли — данные спецификаций, код, инструменты,
гостевые/хостовые компоненты или шрифт — разделены в лицензионном реестре.

Публичное оформление 2026 года — двуязычные README, новая векторная айдентика
и поясняющие схемы — подготовлено с помощью ChatGPT под руководством Mirbi.
Снимки сохраняют исходное происхождение; схемы и композиции устройства
помечены отдельно. Лицензии существующего кода и уведомлений не изменены.
