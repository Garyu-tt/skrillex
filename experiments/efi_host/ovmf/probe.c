#include <efi.h>
#include <efilib.h>

#ifdef CHILD
EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    InitializeLib(image, st);
    Print(L"CHILD ENTERED\r\n");
    return EFI_SUCCESS;
}
#else
static UINT32 read32(const UINT8 *bytes) {
    return (UINT32)bytes[0] | ((UINT32)bytes[1]<<8) |
           ((UINT32)bytes[2]<<16) | ((UINT32)bytes[3]<<24);
}

/* All EFI_SIGNATURE_LIST records must be structurally complete, including
 * those following a match. Each entry starts with its owner's 16-byte GUID. */
static BOOLEAN contains_certificate(UINT8 *db, UINTN size, EFI_GUID *x509,
                                    UINT8 *expected, UINTN cert_size) {
    UINTN lists=0, matches=0;
    while (size) {
        if (size<28) return FALSE;
        UINTN list=read32(db+16), header=read32(db+20), entry=read32(db+24);
        Print(L"dbx list offset-index=%d remaining=%d length=%d header=%d entry=%d\r\n",lists,size,list,header,entry);
        if (list<28 || list>size || header>list-28 || entry<=16) return FALSE;
        UINTN pos=28+header;
        if ((list-pos)%entry) return FALSE;
        if (!CompareMem(db,x509,16)) {
            if (header) return FALSE;
            for (;pos<list;pos+=entry)
                if (entry-16==cert_size && !CompareMem(db+pos+16,expected,cert_size)) ++matches;
        }
        ++lists;
        db+=list;
        size-=list;
    }
    Print(L"dbx validated lists=%d certificate matches=%d\r\n",lists,matches);
    return matches!=0;
}

EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    EFI_LOADED_IMAGE *self;
    EFI_HANDLE child = NULL;
    EFI_GUID global = EFI_GLOBAL_VARIABLE;
    UINT8 secure = 0, setup = 1;
    UINTN len = 1;
    InitializeLib(image, st);
    UINT32 attributes = 0xffffffff;
    secure = 0xa5;
    len = 0;
    EFI_STATUS rc = uefi_call_wrapper(RT->GetVariable,5,L"SecureBoot",&global,NULL,&len,NULL);
    Print(L"SecureBoot query status=%lx size=%d attributes=NULL data=NULL\r\n", (UINT64)rc, len);
    if (rc != EFI_BUFFER_TOO_SMALL || len != sizeof secure) return EFI_ABORTED;
    rc = uefi_call_wrapper(RT->GetVariable,5,L"SecureBoot",&global,&attributes,&len,&secure);
    Print(L"SecureBoot result status=%lx size=%d attributes=%x byte=%d\r\n", (UINT64)rc, len, attributes, (UINTN)secure);
    if (rc != EFI_SUCCESS || secure != 1 || len != sizeof secure ||
        attributes != (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)) return EFI_ABORTED;
    len = 1;
    rc = uefi_call_wrapper(RT->GetVariable,5,L"SetupMode",&global,NULL,&len,&setup);
    Print(L"SetupMode read status=%lx value=%d size=%d\r\n", (UINT64)rc, (UINTN)setup, len);
    if (EFI_ERROR(rc) || setup != 0 || len != 1) return EFI_ABORTED;
    Print(L"SecureBoot=1 SetupMode=0\r\n");
    rc = uefi_call_wrapper(BS->HandleProtocol,3,image,&LoadedImageProtocol,(VOID **)&self);
    if (EFI_ERROR(rc)) return rc;
    EFI_FILE_HANDLE root = LibOpenRoot(self->DeviceHandle), update = NULL;
    if (!root) return EFI_ABORTED;
    rc = uefi_call_wrapper(root->Open,5,root,&update,L"\\DBX.AUTH",EFI_FILE_MODE_READ,0);
    if (rc == EFI_SUCCESS) {
        UINT8 blob[8192];
        EFI_FILE_INFO *info = LibFileInfo(update);
        if (!info || !info->FileSize || info->FileSize > sizeof blob) return EFI_ABORTED;
        UINTN n = info->FileSize;
        rc = uefi_call_wrapper(update->Read,3,update,&n,blob);
        if (EFI_ERROR(rc) || n != info->FileSize) return EFI_ABORTED;
        EFI_GUID db_guid = {0xd719b2cb,0x3d3a,0x4596,{0xa3,0xbc,0xda,0xd0,0x0e,0x67,0x65,0x6f}};
        static UINT8 store[32768], signer[4096];
        EFI_FILE_HANDLE cert;
        UINTN certlen = sizeof signer, stored = sizeof store;
        rc = uefi_call_wrapper(root->Open,5,root,&cert,L"\\KEK.DER",EFI_FILE_MODE_READ,0);
        if (EFI_ERROR(rc)) return rc;
        rc = uefi_call_wrapper(cert->Read,3,cert,&certlen,signer);
        if (EFI_ERROR(rc) || !certlen || certlen == sizeof signer) return EFI_ABORTED;
        uefi_call_wrapper(cert->Close,1,cert);
        rc = uefi_call_wrapper(RT->GetVariable,5,L"KEK",&global,NULL,&stored,store);
        if (EFI_ERROR(rc)) return rc;
        /* The isolated fixture enrolls a single X509 ESL, without a header. */
        EFI_GUID x509 = {0xa5c059a1,0x94e4,0x4aa7,{0x87,0xb5,0xab,0x15,0x5c,0x2b,0xf0,0x72}};
        if (stored != 44+certlen || CompareMem(store,&x509,16) ||
            *(UINT32 *)(store+16)!=stored || *(UINT32 *)(store+20)!=0 ||
            *(UINT32 *)(store+24)!=16+certlen || CompareMem(store+44,signer,certlen)) return EFI_ABORTED;
        Print(L"Installed KEK matches CMS signer\r\n");
        rc = uefi_call_wrapper(RT->SetVariable,5,L"dbx",&db_guid,
             EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
             EFI_VARIABLE_RUNTIME_ACCESS | EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS |
             EFI_VARIABLE_APPEND_WRITE,n,blob);
        Print(L"Authenticated dbx append=%lx\r\n",(UINT64)rc);
        if (EFI_ERROR(rc)) return rc;
        stored=0;
        rc=uefi_call_wrapper(RT->GetVariable,5,L"dbx",&db_guid,NULL,&stored,NULL);
        Print(L"dbx size query status=%lx bytes=%d\r\n",(UINT64)rc,stored);
        if (rc!=EFI_BUFFER_TOO_SMALL || !stored || stored>1024*1024) return EFI_ABORTED;
        UINTN capacity=stored;
        UINT8 *db=AllocatePool(capacity);
        if (!db) return EFI_OUT_OF_RESOURCES;
        rc=uefi_call_wrapper(RT->GetVariable,5,L"dbx",&db_guid,NULL,&stored,db);
        Print(L"dbx read status=%lx bytes=%d\r\n",(UINT64)rc,stored);
        if (EFI_ERROR(rc) || stored>capacity) { FreePool(db); return EFI_ABORTED; }
        /* Compare to the independent DER used to sign the accepted child.
         * The input update buffer is no longer needed after SetVariable. */
        certlen=sizeof signer;
        rc=uefi_call_wrapper(root->Open,5,root,&cert,L"\\CHILD.DER",EFI_FILE_MODE_READ,0);
        if (EFI_ERROR(rc)) { FreePool(db); return rc; }
        rc=uefi_call_wrapper(cert->Read,3,cert,&certlen,signer);
        uefi_call_wrapper(cert->Close,1,cert);
        Print(L"child DER read status=%lx bytes=%d\r\n",(UINT64)rc,certlen);
        BOOLEAN found=rc==EFI_SUCCESS && certlen && certlen<sizeof signer &&
            contains_certificate(db,stored,&x509,signer,certlen);
        FreePool(db);
        if (!found) return EFI_ABORTED;
        Print(L"dbx ESL readback matched\r\n");
        len = 1;
        rc = uefi_call_wrapper(RT->GetVariable,5,L"SecureBoot",&global,NULL,&len,&secure);
        if (EFI_ERROR(rc) || len != 1 || secure != 1) return EFI_ABORTED;
        len = 1;
        rc = uefi_call_wrapper(RT->GetVariable,5,L"SetupMode",&global,NULL,&len,&setup);
        if (EFI_ERROR(rc) || len != 1 || setup != 0) return EFI_ABORTED;
        Print(L"After append SecureBoot=%d SetupMode=%d\r\n",(UINTN)secure,(UINTN)setup);
        uefi_call_wrapper(update->Close,1,update);
        FreePool(info);
    } else if (rc != EFI_NOT_FOUND) return rc;
    uefi_call_wrapper(root->Close,1,root);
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
