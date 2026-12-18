# GitHub presentation settings / Публичное оформление GitHub

[README](../../README.md) · [Gallery](GALLERY.md) · [Machine-readable settings](github-settings.json)

## Prepared values

| Field | Value |
|---|---|
| Description / About | Experimental x86-64 to ARM64 binary translator. Explicit machine semantics, Nintendo Switch Linux experiments, and Exoboot integration. |
| Website | https://github.com/Garyu-tt/exoboot |
| Topics | `dynamic-binary-translation`, `binary-translation`, `x86-64`, `aarch64`, `jit`, `linux`, `nintendo-switch`, `systems-programming`, `exoboot`, `skrillex` |
| Social Preview | [`skrillex-social.png`](../assets/brand/skrillex-social.png) — 1280 × 640 PNG |
| Editable Social Preview source | [`skrillex-social.svg`](../assets/brand/skrillex-social.svg) |

The Website points to the companion project: neither repository has a separate
project website established by this documentation change. No new release or
version is announced by this presentation.

## Application status

**Prepared; not applied.** The connected GitHub tool supports repository content
and PR publication but does not expose repository-description, topic, or social-
preview writes. The available browser session is signed out of GitHub. No
repository access settings or credentials were changed.

An authenticated maintainer can apply About and Topics with this command. It adds
the listed topics without removing unrelated topics:

```sh
gh repo edit Garyu-tt/skrillex \
  --description 'Experimental x86-64 to ARM64 binary translator. Explicit machine semantics, Nintendo Switch Linux experiments, and Exoboot integration.' \
  --homepage https://github.com/Garyu-tt/exoboot \
  --add-topic dynamic-binary-translation,binary-translation,x86-64,aarch64,jit,linux,nintendo-switch,systems-programming,exoboot,skrillex
```

Then use **Settings → General → Social preview → Edit → Upload an image** and
select the PNG above. Repository settings are separate from the PR's file changes;
merging the PR alone does not apply them.

## Русский

Все значения подготовлены: описание, ссылка на соседний проект экосистемы,
тематические метки и Social Preview 1280 × 640 с SVG-исходником. В поле Website
используется существующий репозиторий; отдельный сайт или новый релиз не заявляется.

**На GitHub эти настройки пока не применены.** Подключённый инструмент позволяет
публиковать файлы и PR, но не предоставляет изменение About, Topics и Social
Preview. Доступный браузер не авторизован в GitHub. Права доступа и учётные данные
не изменялись.

Приведённая команда добавляет описание, ссылку и метки через авторизованный
GitHub CLI, сохраняя остальные метки. PNG загружается через **Settings → General →
Social preview → Edit → Upload an image**. Слияние PR само по себе настройки
репозитория не применяет.
