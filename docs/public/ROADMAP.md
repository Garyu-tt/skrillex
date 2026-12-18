# Roadmap / План развития

[English README](../../README.md) · [Русский README](../../README.ru.md) · [Status / Статус](STATUS.md)

## English

This is the founder's technical direction, with acceptance gates rather than
release dates. The [18 December 2026 status ledger](STATUS.md) distinguishes
completed experiments from work on integration branches.

| Stage | Direction | Acceptance |
| --- | --- | --- |
| Foundation — implemented subsets | Keep the CPU core, reference executor and platform contracts independently inspectable. | Exact instruction/fault tests, independent x86 oracles and native AArch64 execution for each supported family. |
| P0 — recorded milestone | Preserve the physical Switch Lite diagnostic shell and its reproducible inputs. | S27 `/init`, fresh command response, returned guest prompt and framebuffer evidence. [P0 #1668](https://github.com/Garyu-tt/skrillex/pull/1668). |
| P1 CPU — active | Finish the instruction, floating-point, state and exception semantics required by a normal x86-64 distribution. | Truthful CPUID; original kernel and glibc proceed without bypassing their CPU requirements. [Continuation #1704](https://github.com/Garyu-tt/skrillex/pull/1704). |
| P1 devices — active | Connect standard storage, network, input and graphics devices to existing native host backends. | Unchanged guest drivers exercise complete paths with original logs, state and exact runtime identities. [Integration #1696](https://github.com/Garyu-tt/skrillex/pull/1696). |
| P1 desktop — next | Boot unchanged userspace into KDE Plasma and connect real input and presentation. | Actual guest session and composited frames on the physical Switch, then hardware acceleration distinguished from software rendering. |
| Performance and reliability — subsequent | Reduce translation, memory and device overhead while retaining semantic correctness. | Repeatable workload timings, sustained behavior and bounded resource use against the same inputs; no projected speedup treated as a measurement. |
| Exodus — long term | Bring boot, translation and native platform services into a coherent cross-architecture environment; investigate further guest systems, including Windows. | Separate guest/ISA/ABI acceptance, documented host dependencies and reproducible system behavior. No release or compatibility promise is implied. |

### Constraints that carry through every stage

- Keep the guest distribution's original kernel, libc, systemd, KDE, Mesa and applications.
- Fix incompatibilities in Skrillex, the virtual machine contract or native backends.
- Preserve the working Exoboot slot A, common IPL, rollback and historical evidence.
- Reuse native hardware services where suitable; justify additional layers with a concrete need.
- Give a component's build, host test and physical execution separate records.
- Coordinate through the active PRs before opening overlapping implementation work.

The current physical results still use an ARM64 RAM host. Freestanding execution
is separately implemented in bounded profiles. Eliminating host dependencies is
an architectural direction to qualify, not a prerequisite to reporting useful
progress from the current setup.

## Русский

Это техническое направление основателя с критериями приёмки, а не календарь
релизов. [Реестр от 18 декабря 2026 года](STATUS.md) отделяет завершённые
эксперименты от изменений интеграционных веток.

| Этап | Направление | Приёмка |
| --- | --- | --- |
| Основа — подмножества реализованы | Сохранять независимую проверяемость CPU, эталонного исполнителя и платформенных контрактов. | Точные тесты инструкций/исключений, независимые проверки на x86 и нативное исполнение AArch64 для каждого семейства. |
| P0 — результат зафиксирован | Сохранить диагностическую оболочку на физическом Switch Lite и воспроизводимые входные данные. | S27: `/init`, ответ на новую команду, возврат к приглашению гостя и фреймбуфер. [P0 #1668](https://github.com/Garyu-tt/skrillex/pull/1668). |
| CPU для P1 — в работе | Завершить инструкции, арифметику, состояние и исключения, необходимые стандартному дистрибутиву x86-64. | Честный CPUID; оригинальные ядро и glibc проходят свои проверки CPU без обходов. [#1704](https://github.com/Garyu-tt/skrillex/pull/1704). |
| Устройства P1 — в работе | Связать стандартные storage, network, input и graphics с существующими нативными бэкендами. | Неизменённые драйверы гостя проходят полный путь с оригинальными логами, состоянием и идентичностью среды. [#1696](https://github.com/Garyu-tt/skrillex/pull/1696). |
| Рабочий стол P1 — следующий рубеж | Загрузить неизменённую пользовательскую среду в KDE Plasma, подключить реальный ввод и вывод. | Гостевой сеанс и композиция кадров на физическом Switch, затем подтверждение аппаратного ускорения отдельно от программного рендеринга. |
| Производительность и надёжность — далее | Уменьшать расходы трансляции, памяти и устройств, сохраняя корректную семантику. | Повторяемые замеры на тех же входных данных, длительная работа и ограниченное потребление ресурсов; прогноз ускорения не выдаётся за измерение. |
| Exodus — долгосрочно | Объединить загрузку, трансляцию и нативные службы в межархитектурную среду; исследовать дальнейшие гостевые системы, включая Windows. | Отдельная приёмка гостя/ISA/ABI, документированные зависимости хоста и воспроизводимое поведение. Обещание релиза или совместимости не подразумевается. |

### Постоянные ограничения

- Сохранять оригинальные ядро, libc, systemd, KDE, Mesa и приложения гостевого дистрибутива.
- Исправлять несовместимости в Skrillex, контракте виртуальной машины или нативных бэкендах.
- Беречь рабочий слот A Exoboot, общий IPL, откат и прежние доказательства.
- Переиспользовать нативные аппаратные службы; обосновывать каждый дополнительный слой конкретной задачей.
- Отдельно фиксировать сборку, хостовый тест и физическое исполнение компонента.
- Сверяться с активными PR до начала пересекающейся разработки.

Текущие физические результаты используют ARM64-хост в RAM. Freestanding-исполнение
реализовано отдельно в ограниченных профилях. Устранение зависимостей от хоста —
направление для дальнейшей приёмки, а текущая конфигурация уже позволяет получать
проверяемые инженерные результаты.
