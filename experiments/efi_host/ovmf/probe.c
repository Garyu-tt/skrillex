#include <efi.h>
#include <efilib.h>

#ifdef CHILD
EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    InitializeLib(image, st);
    Print(L"CHILD ENTERED\r\n");
    return EFI_SUCCESS;
}
#else
EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    EFI_LOADED_IMAGE *self;
    EFI_HANDLE child = NULL;
    EFI_GUID global = EFI_GLOBAL_VARIABLE;
    UINT8 secure = 0, setup = 1;
    UINTN len = 1;
    InitializeLib(image, st);
    EFI_STATUS rc = uefi_call_wrapper(RT->GetVariable,5,L"SecureBoot",&global,NULL,&len,&secure);
    Print(L"SecureBoot read status=%lx value=%d size=%d\r\n", (UINT64)rc, (UINTN)secure, len);
    if (EFI_ERROR(rc) || secure != 1 || len != 1) return EFI_ABORTED;
    len = 1;
    rc = uefi_call_wrapper(RT->GetVariable,5,L"SetupMode",&global,NULL,&len,&setup);
    Print(L"SetupMode read status=%lx value=%d size=%d\r\n", (UINT64)rc, (UINTN)setup, len);
    if (EFI_ERROR(rc) || setup != 0 || len != 1) return EFI_ABORTED;
    Print(L"SecureBoot=1 SetupMode=0\r\n");
    rc = uefi_call_wrapper(BS->HandleProtocol,3,image,&LoadedImageProtocol,(VOID **)&self);
    if (EFI_ERROR(rc)) return rc;
    EFI_DEVICE_PATH *path = FileDevicePath(self->DeviceHandle,L"\\CHILD.EFI");
    if (!path) return EFI_OUT_OF_RESOURCES;
    rc = uefi_call_wrapper(BS->LoadImage,6,FALSE,image,path,NULL,0,&child);
    Print(L"LoadImage=%lx\r\n",(UINT64)rc);
    if (EFI_ERROR(rc)) return rc;
    rc = uefi_call_wrapper(BS->StartImage,3,child,NULL,NULL);
    Print(L"StartImage=%lx\r\n",(UINT64)rc);
    return rc;
}
#endif
