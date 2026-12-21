# Media provenance / Происхождение изображений

[Documentation](../README.md) · [Gallery](GALLERY.md) · [Credits](CREDITS.md)

## Evidence, kept intact

The screenshots in this presentation are byte-for-byte copies of previously
published repository evidence. The presentation work did not rerun or relabel
those hardware or application tests. Exact SHA-256 values, source commits and
paths are in [provenance.json](../assets/screenshots/provenance.json).

| Asset | What it is | Capture conditions | Source |
|---|---|---|---|
| [switch-linux-s27.png](../assets/screenshots/switch-linux-s27.png) | Physical framebuffer capture | S27 guest UART mirrored to the ARM64 host console; not guest GPU output | [Pinned source](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/evidence/p0-physical-linux-20261217/first-physical/fb27-shell-landscape.png) |

### Physical S27 framebuffer

The [independent pixel-chain review](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/evidence/p0-physical-linux-20261217/first-physical/fb27-independent-pixels-review.json)
verifies the exported physical `fb0` bytes and their conversion to the published
1280 × 720 landscape PNG. Guest serial output was mirrored onto the ARM64 host's
console. The image records the diagnostic guest shell and command response;
it is neither a camera photograph nor evidence of a guest display driver,
KDE, or guest GPU acceleration. The existing landscape conversion is an exact
90-degree rotation; the source image is not cropped or retouched here.

## Newly drawn assets

The new logos, banners, architecture drawings and social previews are editable
SVGs with their generator and typography license in
[design/public-identity](../../design/public-identity/). Architecture images are
schematics, not measured performance plots or captured machine traces. Their
solid/dashed styles identify existing code/recorded experiments and integration
direction. Source-linked qualifications remain in [Status](STATUS.md).

The Exoboot mark keeps the two original chevron paths from
[the R01 vector source](https://github.com/Garyu-tt/exoboot/blob/cf9ff9b9ada756b3314d289116637a037e3af9f6/design/exoboot-vector-r01/svg/brand/exoboot.svg).
The Skrillex mark is a new drawing for this presentation. Design and rendering
were prepared with ChatGPT agents under Mirbi's direction; this does not change
the authorship of the software, original assets or captured applications.

## Русский

Скриншоты перенесены из опубликованных доказательств **без изменения байтов**.
Эта работа по оформлению не является повторным запуском аппаратных или
прикладных испытаний. Хеши SHA-256, коммиты и исходные пути приведены в
[машиночитаемом реестре](../assets/screenshots/provenance.json).

Кадр S27 получен из `fb0` физической Switch Lite: последовательный вывод
диагностической x86-64 Linux передавался в консоль ARM64-хоста. Он подтверждает
наблюдавшуюся оболочку и ответ на команду, но не гостевой графический драйвер,
KDE или GPU-ускорение. Это захват памяти framebuffer, а не фотография дисплея.
Опубликованный горизонтальный кадр — точный поворот исходных пикселей на 90°;
при подготовке оформления он не обрезался и не ретушировался.

Новые логотипы, баннеры, схемы и Social Preview имеют SVG-исходники и генератор.
Схемы объясняют архитектуру, а не выдают иллюстрацию за замер производительности
или машинную трассу. Два шеврона Exoboot сохранены из R01, знак Skrillex нарисован
для этого оформления. Материалы подготовлены агентами ChatGPT под руководством
Mirbi; авторство исходного кода, прежних ресурсов и изображённых приложений
остаётся за их авторами.
