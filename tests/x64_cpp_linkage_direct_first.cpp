/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"
#include "skrillex/x64_run.h"

decltype(&skr_x64_run_system) volatile x64_run_link = &skr_x64_run_system;
decltype(&skr_linux_direct_elf4) volatile linux_direct_link =
    &skr_linux_direct_elf4;

int main() {
    return !x64_run_link || !linux_direct_link;
}
