#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Invoke under the console's two-second timeout. Never evaluate input as code.
. /p0/guest-state.sh
IFS= read -r p0_line || exit 2
[ "${#p0_line}" -le 512 ] || exit 2
p0_guest_live || exit 3
# O_RDWR prevents a writer-open hang if the keeper/guest exits in this window.
exec 9<>"$D/input" || exit 3
p0_guest_live || exit 3
printf '%s\n' "$p0_line" >&9 || exit 4
exec 9>&-
# A successful write is not a guest acknowledgement. Report uncertain
# delivery if exit raced with it; the once-only run forbids a future consumer.
p0_guest_live || exit 3
exit 0
