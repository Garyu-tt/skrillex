# Presentation validation / Проверка оформления

Snapshot: **18 December 2026**. Scope: documentation and presentation assets.

- 12 presentation documents inspected; 220 local link targets resolved.
- 23 distinct pinned Exoboot/Skrillex source paths verified against Git objects.
- 12 SVG files parse correctly; no scripts, foreignObject or external image dependencies.
- 10 PNG files decode correctly; Social Preview is 1280 × 640.
- The copied capture matches its recorded SHA-256 exactly.
- English/Russian README content, shell examples and source links reviewed for parity.
- Independent agents reviewed the other project's claims, notices and acceptance boundaries.
- `git diff --cached --check` passes for authored files. The two verbatim OFL license copies retain one upstream trailing space each. Existing root licenses and runtime source files are unchanged.

The documented Skrillex quickstart, `make -j2 host x64-fixtures check-x64-cli`, passed locally. No new physical trial was performed.

The [graphics validation manifest](../../design/public-identity/validation.json)
records byte hashes and the independent dark/light/small-size visual review.
The [media manifest](../assets/screenshots/provenance.json) records capture origin
and scope. Device compositions are explicitly labelled illustrations.

This report is local presentation validation. It does not assert a new GitHub
Actions pass, hardware acceptance, software release or successful application
of GitHub repository settings. See [settings status](GITHUB_PRESENTATION.md).

## Русский

Проверены локальные ссылки и закреплённые пути источников, соответствие README
на двух языках, валидность SVG/PNG и хеши перенесённых снимков. Независимые агенты
проверили документацию соседнего проекта. Генератор, шрифты и схемы экосистемы
согласованы между репозиториями; первичные лицензии и функциональный код сохранены.

Это проверка оформления, а не новый аппаратный запуск или релиз. Исторические
испытания сохраняют собственную область применимости, а настройки GitHub имеют
отдельный явно указанный статус.
