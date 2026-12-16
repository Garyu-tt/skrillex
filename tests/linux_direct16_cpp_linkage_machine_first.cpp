/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/machine.h"
#include "skrillex/linux_direct16.h"

decltype(&skr_linux_direct16_encode_inputs) volatile encode_link =
    &skr_linux_direct16_encode_inputs;
decltype(&skr_linux_direct16_report_valid) volatile report_link =
    &skr_linux_direct16_report_valid;

int main() {
    return !encode_link || !report_link;
}
