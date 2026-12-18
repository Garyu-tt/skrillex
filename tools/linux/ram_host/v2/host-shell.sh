#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
export PATH=/p0/bin HOME=/root TERM=linux LC_ALL=C
export PS1='HOST-ARM64-p0# '
printf '\nHOST ARM64 recovery shell on the physical Linux host.\n'
printf 'This is NOT the Skrillex x86 guest shell. RAM evidence: /run/p0/guest-v2\n'
printf 'The bounded guest starts once. Attach with /p0/guest-console.sh; ~. returns here.\n'
printf 'Only guest serial output can establish a guest response; host echo cannot.\n'
cd /root || cd /
exec /p0/busybox sh -i
