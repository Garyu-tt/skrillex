#!/p0/busybox sh
# SPDX-License-Identifier: GPL-3.0-or-later
export PATH=/p0/bin HOME=/root TERM=linux LC_ALL=C
export PS1='HOST-ARM64-p0# '
printf '\nHOST ARM64 recovery shell on the physical Linux host.\n'
printf 'This is NOT the Skrillex x86 guest shell. RAM evidence: /run/p0\n'
printf 'The automatic guest sample runs once; no SD filesystems are mounted.\n'
cd /root || cd /
exec /p0/busybox sh -i
