// ExtraData 區塊的所有權與檔案持久化一致，未知但格式有效的區塊也可往返。
static DWORD extra_offset(const LinkBlock *extras,DWORD signature) {
    for (DWORD at=0;at<extras->size;at+=link_u32(extras->bytes+at))
        if (link_u32(extras->bytes+at+4)==signature)
            return at;
    return extras->size;
}

static DWORD extra_flag(DWORD signature) {
    switch (signature) {
    case EXP_SZ_LINK_SIG: return SLDF_HAS_EXP_SZ;
    case EXP_DARWIN_ID_SIG: return SLDF_HAS_DARWINID;
    case EXP_SZ_ICON_SIG: return SLDF_HAS_EXP_ICON_SZ;
    default: return 0;
    }
}

static HRESULT change_extra(ShellLink *link,DWORD signature,const BYTE *block,DWORD count) {
    AcquireSRWLockExclusive(&link->lock);
    LinkData *data=&link->data;
    const DWORD at=extra_offset(&data->extras,signature);
    const DWORD previous=at<data->extras.size?link_u32(data->extras.bytes+at):0;
    HRESULT hr=S_OK;
    if (!previous && !count) hr=HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    else if (count>LINK_MAX_BYTES-(data->extras.size-previous)) hr=STG_E_MEDIUMFULL;
    LinkBlock replacement={0};
    WCHAR *environment_path=NULL;
    if (SUCCEEDED(hr)) {
        replacement.size=data->extras.size-previous+count;
        if (replacement.size && !(replacement.bytes=link_alloc(replacement.size))) hr=E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr) && signature==EXP_SZ_LINK_SIG) {
        if (count)
            hr=link_decode_environment(&environment_path,block);
        else if (data->info.size && !(link_u32(data->header+20)&LINK_SKIP_INFO))
            hr=link_decode_info(&environment_path,data->info.bytes,data->info.size);
        else if (data->target)
            hr=link_expand_path(data->target,&environment_path);
    }
    if (SUCCEEDED(hr)) {
        if (at) memcpy(replacement.bytes,data->extras.bytes,at);
        if (count) memcpy(replacement.bytes+at,block,count);
        const DWORD suffix=data->extras.size-at-previous;
        if (suffix) memcpy(replacement.bytes+at+count,data->extras.bytes+at+previous,suffix);
        link_free(data->extras.bytes);
        data->extras=replacement;
        replacement.bytes=NULL;
        if (signature==EXP_SZ_LINK_SIG) {
            link_free(data->target);
            data->target=environment_path;
            environment_path=NULL;
        }
        const DWORD flag=extra_flag(signature), flags=link_u32(data->header+20);
        link_put32(data->header+20,count?flags|flag:flags&~flag);
        mark_dirty(link);
    }
    link_free(environment_path);
    link_free(replacement.bytes);
    ReleaseSRWLockExclusive(&link->lock);
    return hr;
}

static HRESULT WINAPI list_add(IShellLinkDataList *self,void *input) {
    if (!input) return E_POINTER;
    const BYTE *block=input;
    const DWORD size=link_u32(block);
    if (size<8 || size>LINK_MAX_BYTES) return E_INVALIDARG;
    const DWORD signature=link_u32(block+4);
    if (signature==EXP_SZ_LINK_SIG && size!=788) return E_INVALIDARG;
    return change_extra(LINK_OWNER(self,list),signature,block,size);
}

static HRESULT WINAPI list_copy(IShellLinkDataList *self,DWORD signature,void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    ShellLink *link=LINK_OWNER(self,list);
    AcquireSRWLockShared(&link->lock);
    const LinkBlock *extras=&link->data.extras;
    const DWORD at=extra_offset(extras,signature);
    HRESULT hr=HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (at<extras->size) {
        const DWORD size=link_u32(extras->bytes+at);
        *out=LocalAlloc(LMEM_FIXED,size);
        if (*out) {
            memcpy(*out,extras->bytes+at,size);
            hr=S_OK;
        } else hr=E_OUTOFMEMORY;
    }
    ReleaseSRWLockShared(&link->lock);
    return hr;
}

static HRESULT WINAPI list_remove(IShellLinkDataList *self,DWORD signature) {
    return change_extra(LINK_OWNER(self,list),signature,NULL,0);
}

static HRESULT WINAPI list_get_flags(IShellLinkDataList *self,DWORD *out) {
    if (!out) return E_POINTER;
    ShellLink *link=LINK_OWNER(self,list);
    AcquireSRWLockShared(&link->lock);
    LinkBlock info=link->data.info;
    LinkBlock generated={0};
    HRESULT hr=S_OK;
    if (!info.size) {
        hr=link_build_info(&link->data,&generated);
        info=generated;
    }
    if (SUCCEEDED(hr)) *out=link_storage_flags(&link->data,&info);
    ReleaseSRWLockShared(&link->lock);
    link_free(generated.bytes);
    return hr;
}

static HRESULT WINAPI list_set_flags(IShellLinkDataList *self,DWORD flags) {
    ShellLink *link=LINK_OWNER(self,list);
    AcquireSRWLockExclusive(&link->lock);
    link_put32(link->data.header+20,flags);
    mark_dirty(link);
    ReleaseSRWLockExclusive(&link->lock);
    return S_OK;
}

static const IShellLinkDataListVtbl list_vtable={list_query,list_retain,list_release,list_add,list_copy,
                                                 list_remove,list_get_flags,list_set_flags};
