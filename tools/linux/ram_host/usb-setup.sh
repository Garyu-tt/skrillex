#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Descriptor/configuration shape follows the recovered L4T ACM-only script.
B=/p0/busybox
"$B" mount -t configfs configfs /sys/kernel/config || exit 1
udc=700d0000.xudc
attempt=0
while [ ! -e "/sys/class/udc/$udc" ] && [ "$attempt" -lt 50 ]; do
    "$B" sleep 0.1
    attempt=$((attempt + 1))
done
[ -e "/sys/class/udc/$udc" ] || { printf 'Known XUDC absent\n'; exit 1; }
base=/sys/kernel/config/usb_gadget
gadget=$base/exoboot-p0
# Refuse any existing binding. Never tear down or reuse somebody else's gadget.
for binding in "$base"/*/UDC; do
    [ -f "$binding" ] || continue
    bound=$("$B" cat "$binding") || exit 1
    [ -z "$bound" ] || { printf 'An existing gadget is bound\n'; exit 1; }
done
"$B" mkdir "$gadget" || exit 1
printf '0x0955\n' > "$gadget/idVendor" || exit 1
printf '0x7020\n' > "$gadget/idProduct" || exit 1
printf '0x0002\n' > "$gadget/bcdDevice" || exit 1
printf '0xEF\n' > "$gadget/bDeviceClass" || exit 1
printf '0x02\n' > "$gadget/bDeviceSubClass" || exit 1
printf '0x01\n' > "$gadget/bDeviceProtocol" || exit 1
"$B" mkdir "$gadget/strings/0x409" || exit 1
serial=exoboot-p0-ram
if [ -f /proc/device-tree/serial-number ]; then
    serial=$("$B" tr -d '\000' < /proc/device-tree/serial-number) || exit 1
fi
printf '%s\n' "$serial" > "$gadget/strings/0x409/serialnumber" || exit 1
printf 'Exoboot\n' > "$gadget/strings/0x409/manufacturer" || exit 1
printf 'Exoboot P0 RAM host\n' > "$gadget/strings/0x409/product" || exit 1
"$B" mkdir "$gadget/configs/c.2" "$gadget/functions/acm.GS0" || exit 1
"$B" ln -s "$gadget/functions/acm.GS0" "$gadget/configs/c.2/acm.GS0" || exit 1
"$B" mkdir "$gadget/configs/c.2/strings/0x409" || exit 1
printf 'ACM\n' > "$gadget/configs/c.2/strings/0x409/configuration" || exit 1
printf '%s\n' "$udc" > "$gadget/UDC" || exit 1
printf 'Bound Exoboot P0 ACM to %s\n' "$udc"
