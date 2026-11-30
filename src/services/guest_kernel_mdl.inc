/* MDL、IRP 及頁框陣列均使用客體 DDK 的型別。物理頁框從來源 MDL 複製。 */
__declspec(dllimport) __declspec(noreturn) void NTAPI RtlRaiseStatus(NTSTATUS);

static const ULONG mdl_pool_tag=0x206c644d;
static SIZE_T mdl_pages(uintptr_t address,SIZE_T length) {
    SIZE_T whole=length>>12;
    return whole+(((address&4095)+(length&4095)+4095)>>12);
}

SIZE_T API guest_MmSizeOfMdl(void *base,SIZE_T length) {
    return sizeof(MDL)+mdl_pages((uintptr_t)base,length)*sizeof(PFN_NUMBER);
}

PMDL API guest_MmCreateMdl(PMDL storage,void *base,SIZE_T length) {
    if (length>UINT32_MAX || (length && (uintptr_t)base>UINTPTR_MAX-(length-1))) return NULL;
    SIZE_T size=guest_MmSizeOfMdl(base,length);
    if (!storage) {
        storage=ExAllocatePoolWithTag(NonPagedPool,size,mdl_pool_tag);
        if (!storage) return NULL;
    }
    MmInitializeMdl(storage,base,length);
    storage->Size=(CSHORT)size;
    return storage;
}

PMDL API guest_IoAllocateMdl(void *base,ULONG length,BOOLEAN secondary,BOOLEAN charge_quota,PIRP irp) {
    (void)charge_quota; /* DDK 保留參數。 */
    if (!length || length>UINT32_MAX-4095) return NULL;
    PMDL mdl=guest_MmCreateMdl(NULL,base,length);
    if (mdl && irp) {
        PMDL *link=&irp->MdlAddress;
        if (secondary) while (*link) link=&(*link)->Next;
        *link=mdl;
    }
    return mdl;
}

void API guest_IoFreeMdl(PMDL mdl) {
    detach_buffer(mdl);
    if (mdl->MdlFlags&MDL_PARTIAL_HAS_BEEN_MAPPED)
        MmUnmapLockedPages(mdl->MappedSystemVa,mdl);
    ExFreePoolWithTag(mdl,mdl_pool_tag);
}

void API guest_IoBuildPartialMdl(PMDL src,PMDL dst,void *start,ULONG length) {
    uintptr_t base=(uintptr_t)src->StartVa+src->ByteOffset;
    uintptr_t address=(uintptr_t)start;
    if (address<base || address-base>src->ByteCount) RtlRaiseStatus(STATUS_INVALID_PARAMETER);
    ULONG offset=(ULONG)(address-base),remaining=src->ByteCount-offset;
    if (!length) length=remaining;
    if (length>remaining) RtlRaiseStatus(STATUS_INVALID_PARAMETER);

    SIZE_T pages=mdl_pages(address,length);
    SIZE_T first=(address>>12)-((uintptr_t)src->StartVa>>12);
    PFN_NUMBER *out=(PFN_NUMBER *)(dst+1);
    const PFN_NUMBER *in=(const PFN_NUMBER *)(src+1)+first;
    for (SIZE_T i=0;i<pages;++i) out[i]=in[i];

    const USHORT inherited=src->MdlFlags&(MDL_MAPPED_TO_SYSTEM_VA|MDL_SOURCE_IS_NONPAGED_POOL|MDL_IO_PAGE_READ|MDL_IO_SPACE);
    dst->MdlFlags=(dst->MdlFlags&(MDL_ALLOCATED_FIXED_SIZE|MDL_ALLOCATED_MUST_SUCCEED))|inherited|MDL_PARTIAL;
    dst->Process=src->Process;
    dst->StartVa=(void *)(address&~(uintptr_t)4095);
    dst->ByteOffset=(ULONG)(address&4095);
    dst->ByteCount=length;
    dst->MappedSystemVa=(inherited&(MDL_MAPPED_TO_SYSTEM_VA|MDL_SOURCE_IS_NONPAGED_POOL))?
        (UCHAR *)src->MappedSystemVa+offset:NULL;
}

void *API guest_MmMapLockedPages(PMDL mdl,KPROCESSOR_MODE mode) {
    ULONG fatal=mode==KernelMode && !(mdl->MdlFlags&MDL_MAPPING_CAN_FAIL);
    void *base=MmMapLockedPagesSpecifyCache(mdl,mode,MmCached,NULL,fatal,HighPagePriority);
    if (!base && mode==UserMode) RtlRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
    return base;
}
