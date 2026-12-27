# Documentation / Документация

[English](../README.md) · [Русский](../README.ru.md)

## Start here / Начало

| Need / Задача | Document / Документ |
| --- | --- |
| Project overview / Обзор | [English README](../README.md), [README на русском](../README.ru.md) |
| Current results and limits / Результаты и ограничения | [Status and evidence / Состояние и доказательства](public/STATUS.md) |
| Acceptance sequence / Последовательность развития | [Roadmap / План](public/ROADMAP.md) |
| Human direction and AI methodology / Человек и ИИ в разработке | [Development philosophy](../README.md#development-philosophy), [Философия разработки](../README.ru.md#философия-разработки) |
| Authors and upstream work / Авторы и сторонние разработки | [Credits / Авторство](public/CREDITS.md), [Third-party notices / Уведомления](public/THIRD_PARTY_NOTICES.md) |
| Graphics and screenshot origins / Происхождение графики | [Gallery / Галерея](public/GALLERY.md), [Media provenance / Источники изображений](public/MEDIA_PROVENANCE.md) |
| Public settings / Публичное оформление GitHub | [Presentation settings / Настройки](public/GITHUB_PRESENTATION.md) |

The public overview pages above are bilingual. Detailed engineering references
below retain their original language and revision-specific scope.

Публичные обзорные документы выше двуязычны. Подробные инженерные материалы
ниже сохраняют исходный язык и ограничения описываемой ревизии.

## CPU and machine / CPU и модель машины

| Area / Область | Reference / Справочник |
| --- | --- |
| Translation semantics / Семантика трансляции | [USIR](usir.md) |
| AMD64, fixtures, native execution / AMD64, примеры, нативное исполнение | [AMD64 runner](x64.md) |
| Paging, interrupts, devices / Память, прерывания, устройства | [Skrillex Machine](machine.md) |
| Legacy baseline and migration / Историческая основа и переход | [Architecture](architecture.md) — dated audit and later foundation, not a current release status / исторический аудит и последующая основа, не статус релиза |
| Instruction coverage / Покрытие инструкций | [Manual inventory](isa-coverage.md), [pinned importer](isa-import.md) |
| Verified rewrite experiments / Проверки преобразований | [Bitwise rewrites](bitwise-rewrites.md) |
| Freestanding archive and handoff / Автономное ядро и handoff | [AMD64 A57 archive](amd64-a57-archive.md), [Exoboot handoff terms](exoboot-handoff-license.md) |
| Linux boot work / Загрузка Linux | [Direct ELF4 profile](linux-direct-elf4.md), [Switch boot study](switch-arch-boot.md) |

## Physical evidence and active integration / Физические доказательства и интеграция

- [P0 #1668](https://github.com/Garyu-tt/skrillex/pull/1668) and [Exoboot #284](https://github.com/Garyu-tt/exoboot/pull/284): accepted diagnostic S27 shell / принятая диагностическая оболочка S27.
- [Exact S27 report / Точный отчёт S27](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/P0-PHYSICAL-LINUX-20261217.md).
- [P1 #1696](https://github.com/Garyu-tt/skrillex/pull/1696): integrated native services / интеграция нативных служб.
- [P1 #1704](https://github.com/Garyu-tt/skrillex/pull/1704): unchanged Ubuntu and qualified CPU components / неизменённая Ubuntu и проверенные компоненты CPU.
- [Frozen P1 continuation / Закреплённое продолжение P1](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/P1-CONTINUATION-20261218.md).
- [Exoboot / Экосистема загрузчика](https://github.com/Garyu-tt/exoboot).

The linked draft branches are not merged by this documentation change. Hardware
experiments require their exact source and input identities.

Это оформление не объединяет указанные черновые ветки. Аппаратные эксперименты
требуют точной идентификации исходников и входных данных.

## Graphics research / Исследования графики

- [SPIR-V import / Импорт SPIR-V](spirv-import.md).
- [Bounded compute translation / Ограниченная трансляция compute](spirv-compute.md).
- [Switch deko3d experiments / Эксперименты deko3d](../experiments/switch_gpu/README.md).
- [P1 standard VirtIO-GPU / Стандартный VirtIO-GPU](https://github.com/Garyu-tt/skrillex/pull/1693).

## Licensing / Лицензирование

- [Original notices / Оригинальные уведомления](../third_party/README.md).
- [Compatibility transition / Переход совместимости](license-compatibility.md).
- [AMD64 scoped grant / Ограниченное разрешение AMD64](amd64-license-grant.md).
- [Exoboot handoff scoped grant / Разрешение handoff](exoboot-handoff-license.md).

[Releases / Релизы](https://github.com/Garyu-tt/skrillex/releases) ·
[Actions / Сборки](https://github.com/Garyu-tt/skrillex/actions) ·
[Issues / Задачи](https://github.com/Garyu-tt/skrillex/issues) ·
[Pull requests](https://github.com/Garyu-tt/skrillex/pulls)

## Presentation kit / Комплект оформления

- [Gallery / Галерея](public/GALLERY.md) — identity, diagrams and attributed captures.
- [GitHub About, Topics and Social Preview](public/GITHUB_PRESENTATION.md) — applied values and verification status / применённые значения и статус проверки.
- [Visual source and reproduction / Исходники и пересборка](../design/public-identity/README.md).

[Earlier experiment log](https://github.com/Garyu-tt/skrillex/blob/eb5cd79e192554eef3b8a71f49257730c673d2d2/README.md)
retains the previous README as an immutable historical source; use the status
ledger above for the current scoped claims.

## Focused acceptance contracts

[System-mode 16-bit memory SAR](system-sar-acceptance.md) records the supported encoding, atomic fault behavior and host/AArch64/Switch evidence gates. It does not claim Linux boot.

## Ukrainian documentation

[Українська версія README](../README.uk.md) · [English](../README.md) · [Русский](../README.ru.md).
