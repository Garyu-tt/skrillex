/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x86_translate.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { GUEST_PC = 0x00400000, STORE_SIZE = 10 };
static const uint8_t store_code[] = {
    0xc7, 0x05, 0x00, 0x00, 0x40, 0x00, 0xbe, 0xa5, 0xcc, 0xef
};
static const uint8_t stored_bytes[] = {0xbe, 0xa5, 0xcc, 0xef};
static SkrNativeCodeStatus simulated_status;
static unsigned calls;
static const uint8_t *guest_storage;

SkrNativeCodeCapability skr_native_code_capability(void) {
    return SKR_NATIVE_CODE_CAPABILITY_LINUX_AARCH64_MPROTECT;
}

/* Inject failures after the hypothetical native write, before publication. */
SkrNativeCodeStatus skr_native_code_execute_machine(const uint8_t *code, size_t size,
                                                    UsirMachine *machine,
                                                    SkrNativeCodeResult *result) {
    assert(code && size && size % 4 == 0);
    assert(machine->memory && machine->memory != guest_storage &&
           machine->memory_base == GUEST_PC && machine->memory_size == 4);
    assert(memcmp(guest_storage, store_code, sizeof store_code) == 0);
    memcpy(machine->memory, stored_bytes, sizeof stored_bytes);
    machine->next_pc = GUEST_PC + STORE_SIZE;
    machine->registers[0] = 9;
    machine->exited = 1;
    *result = (SkrNativeCodeResult){0};
    result->status = simulated_status;
    result->machine_status = USIR_STATUS_OK;
    result->executed = 1;
    ++calls;
    return simulated_status;
}

static void check_store(SkrNativeCodeStatus status) {
    uint8_t memory[sizeof store_code];
    memcpy(memory, store_code, sizeof memory);
    guest_storage = memory;
    simulated_status = status;
    calls = 0;
    SkrX86Translator translator = {0};
    assert(skr_x86_translator_init(&translator));
    UsirMachine machine = {0};
    machine.memory = memory;
    machine.memory_size = sizeof memory;
    machine.memory_base = GUEST_PC;
    machine.registers[0] = 1;

    size_t count = skr_x86_translator_try(&translator, memory, sizeof memory,
                                           GUEST_PC, 1, &machine);
    assert(calls == 1);
    assert(machine.memory == memory && machine.memory_size == sizeof memory &&
           machine.memory_base == GUEST_PC);
    if (status == SKR_NATIVE_CODE_OK) {
        assert(count == 1 && machine.exited && machine.next_pc == GUEST_PC + STORE_SIZE);
        assert(machine.registers[0] == 9);
        assert(memcmp(memory, stored_bytes, sizeof stored_bytes) == 0);
        assert(translator.native_blocks == 1 && translator.memory_blocks == 1);
        /* The write changed this very fragment's source bytes. */
        assert(translator.invalidated_blocks == 1);
    } else {
        assert(count == 0 && !machine.exited && machine.registers[0] == 1);
        assert(memcmp(memory, store_code, sizeof memory) == 0);
        assert(!translator.native_blocks && !translator.memory_blocks &&
               !translator.invalidated_blocks && translator.native_failures == 1);
        if (status == SKR_NATIVE_CODE_CLEANUP_FAILED) assert(translator.native_disabled);
    }
    assert(skr_block_cache_entry_count(&translator.cache) == 0);
    skr_x86_translator_destroy(&translator);
}

int main(void) {
    check_store(SKR_NATIVE_CODE_OK);
    check_store(SKR_NATIVE_CODE_CLEANUP_FAILED);
    check_store(SKR_NATIVE_CODE_INVALID_RETURN);
    puts("IA-32 native memory commit and injected failure: PASS");
    return 0;
}
