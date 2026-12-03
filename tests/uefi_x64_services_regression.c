/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_x64_services.h"
#include "skrillex/x64_run.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { PAGE=4096, CODE=0x300000, DATA=CODE+PAGE, STACK=DATA+PAGE,
       TABLE=0x100000, RETURN_OFFSET=0x300, SERVICE_OFFSET=0x100 };

static void put(uint8_t *p, uint64_t value, unsigned n) {
    for (unsigned i=0;i<n;++i,value>>=8) p[i]=(uint8_t)value;
}

static void call_service(SkrX64RunMode mode, unsigned slot, unsigned length,
                         uint64_t expected_efi, uint32_t expected_crc) {
    uint8_t code[PAGE]={0}, data[PAGE]={0}, stack[PAGE]={0}, levels[4*PAGE]={0};
    const uint8_t call[]={
        0x4c,0x8b,0x5a,0x60,       /* mov r11,[rdx+96]: EFI_SYSTEM_TABLE.BootServices */
        0x4d,0x8b,0x9b,0,0,0,0,    /* mov r11,[r11+slot*8+24] */
        0xb9,0,0,0,0,              /* mov ecx,input address */
        0xba,0,0,0,0,              /* mov edx,length */
        0x41,0xb8,0,0,0,0,         /* mov r8d,output address */
        0x48,0x83,0xec,0x28,       /* sub rsp,40: 32-byte home space and alignment */
        0x41,0xff,0xd3,            /* call r11 */
        0x48,0x83,0xc4,0x28,       /* add rsp,40 */
        0xc3                       /* ret to the first guest caller */
    };
    memcpy(code,call,sizeof call);
    code[RETURN_OFFSET]=0xf4;
    put(code+7,SKR_UEFI_X64_HEADER_BYTES+slot*8,4);
    put(code+12,DATA+0x400,4);
    put(code+17,length,4);
    put(code+23,DATA+0x440,4);
    memcpy(data+0x400,"123456789",9);
    put(data+0x440,0x11223344,4);

    uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT];
    assert(!skr_uefi_x64_prepare_services(CODE+SERVICE_OFFSET+1,
                                         code+SERVICE_OFFSET,slots));
    assert(skr_uefi_x64_prepare_services(CODE+SERVICE_OFFSET,code+SERVICE_OFFSET,slots));
    assert(skr_uefi_x64_boot_table(slots,data+0x200));
    const SkrUefiX64SystemPointers pointers={.vendor=DATA+0x460,
            .runtime_services=DATA+0x480,.boot_services=DATA+0x200};
    assert(skr_uefi_x64_system_table(&pointers,data));
    SkrUefiX64Entry entry;
    assert(skr_uefi_x64_prepare_entry(DATA+0x500,DATA,STACK+PAGE,CODE+RETURN_OFFSET,&entry));
    memcpy(stack+PAGE-sizeof entry.stack,entry.stack,sizeof entry.stack);

    const uint64_t nx=UINT64_C(1)<<63;
    put(levels,TABLE+PAGE+3,8);
    put(levels+PAGE,TABLE+2*PAGE+3,8);
    put(levels+2*PAGE+8,TABLE+3*PAGE+3,8); /* 2 MiB interval covering CODE..STACK. */
    const size_t leaf=3*PAGE+((CODE>>12)&511u)*8;
    put(levels+leaf,CODE+1,8);
    put(levels+leaf+8,(DATA+3)|nx,8);
    put(levels+leaf+16,(STACK+3)|nx,8);
    SkrMachine machine={0}; SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine,TABLE,levels,sizeof levels,
                               SKR_MACHINE_READ|SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine,CODE,code,sizeof code,
                               SKR_MACHINE_READ|SKR_MACHINE_EXECUTE)==SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine,DATA,data,sizeof data,
                               SKR_MACHINE_READ|SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine,STACK,stack,sizeof stack,
                               SKR_MACHINE_READ|SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    const SkrX64MmuConfig pg={.cr3=TABLE,.physical_address_bits=48,.write_protect=1,.nx_enabled=1};
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    SkrX64SystemState state={.rip=CODE,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED};
    memcpy(state.registers,entry.registers,sizeof entry.registers);
    SkrX64RunResult result;
    SkrX64RunStatus status=skr_x64_run_system(&machine,&pg,&config,CODE,PAGE,
                                               &state,2000,mode,&result);
    if(status!=SKR_X64_RUN_HALTED)
        fprintf(stderr,"unexpected service status: %s @%llx opcode %x\n",
               skr_x64_run_status_name(status),(unsigned long long)state.rip,result.stop_opcode);
    assert(status==SKR_X64_RUN_HALTED && state.rip==CODE+RETURN_OFFSET+1);
    assert(state.registers[0]==expected_efi);
    assert(state.registers[4]==STACK+PAGE-32);
    uint64_t answer=0;
    assert(skr_machine_read_le(&machine,DATA+0x440,4,&answer)==SKR_MACHINE_OK);
    assert(answer==expected_crc);
    if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks>0);
}

static void check(SkrX64RunMode mode) {
    call_service(mode,SKR_UEFI_X64_BS_CALCULATE_CRC32,9,0,0xcbf43926);
    call_service(mode,SKR_UEFI_X64_BS_CALCULATE_CRC32,0,UINT64_C(0x8000000000000002),0x11223344);
    call_service(mode,SKR_UEFI_X64_BS_CALCULATE_CRC32,65537,UINT64_C(0x8000000000000002),0x11223344);
    call_service(mode,SKR_UEFI_X64_BS_HANDLE_PROTOCOL,9,UINT64_C(0x8000000000000003),0x11223344);
}
int main(void) {
    check(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        check(SKR_X64_RUN_NATIVE);
    puts("EFI guest indirect call/RET and bounded CalculateCrc32: PASS");
    return 0;
}
