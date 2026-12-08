/* MFPlat 的 ISequentialStream 內容以 16 位元 VARTYPE 開頭，長度欄位使用 DWORD。 */
static unsigned mf_variant_scalar_bytes(VARTYPE type)
{
    switch(type){
    case VT_I1:case VT_UI1:return 1;
    case VT_I2:case VT_UI2:case VT_BOOL:return 2;
    case VT_I4:case VT_UI4:case VT_INT:case VT_UINT:case VT_R4:case VT_ERROR:return 4;
    case VT_I8:case VT_UI8:case VT_R8:case VT_CY:case VT_DATE:return 8;
    default:return 0;
    }
}

static HRESULT mf_variant_read(IStream *stream,void *buffer,ULONG bytes)
{
    ULONG received=0;
    const HRESULT status=IStream_Read(stream,buffer,bytes,&received);
    if(status!=S_OK)return status;
    return received==bytes?S_OK:STG_E_READFAULT;
}

static HRESULT mf_variant_write(IStream *stream,const void *buffer,ULONG bytes)
{
    ULONG written=0;
    const HRESULT status=IStream_Write(stream,buffer,bytes,&written);
    if(status!=S_OK)return status;
    return written==bytes?S_OK:STG_E_WRITEFAULT;
}

__declspec(dllexport) HRESULT WINAPI GuestMFPropVariantToStream(IStream *stream,const PROPVARIANT *value)
{
    if(!stream || !value)return E_INVALIDARG;
    HRESULT status=mf_variant_write(stream,&value->vt,sizeof value->vt);
    if(status!=S_OK)return status;

    ULONG bytes=mf_variant_scalar_bytes(value->vt);
    if(bytes)return mf_variant_write(stream,&value->uhVal,bytes);
    const void *payload=NULL;
    switch(value->vt){
    case VT_CLSID:
        return value->puuid?mf_variant_write(stream,value->puuid,sizeof *value->puuid):E_INVALIDARG;
    case VT_BSTR:
        payload=value->bstrVal;
        bytes=SysStringByteLen(value->bstrVal);
        break;
    case VT_LPSTR:
        payload=value->pszVal;
        if(!payload)return E_INVALIDARG;
        while(value->pszVal[bytes]){if(bytes==MAXDWORD-1)return E_OUTOFMEMORY;++bytes;}
        ++bytes;
        break;
    case VT_LPWSTR:
        payload=value->pwszVal;
        if(!payload)return E_INVALIDARG;
        while(value->pwszVal[bytes]){if(bytes==MAXDWORD/2-1)return E_OUTOFMEMORY;++bytes;}
        bytes=(bytes+1)*2;
        break;
    case VT_BLOB:
        payload=value->blob.pBlobData;
        bytes=value->blob.cbSize;
        break;
    case VT_VECTOR|VT_UI1:
        payload=value->caub.pElems;
        bytes=value->caub.cElems;
        break;
    default:return HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH);
    }
    if(bytes && !payload)return E_INVALIDARG;
    status=mf_variant_write(stream,&bytes,sizeof bytes);
    if(status==S_OK && bytes)status=mf_variant_write(stream,payload,bytes);
    return status;
}

__declspec(dllexport) HRESULT WINAPI GuestMFPropVariantFromStream(IStream *stream,PROPVARIANT *value)
{
    if(!stream || !value)return E_INVALIDARG;
    PROPVARIANT next={0};
    HRESULT status=mf_variant_read(stream,&next.vt,sizeof next.vt);
    if(status!=S_OK)return status;

    ULONG bytes=mf_variant_scalar_bytes(next.vt);
    if(bytes){
        status=mf_variant_read(stream,&next.uhVal,bytes);
        if(status==S_OK)*value=next;
        return status;
    }
    switch(next.vt){
    case VT_CLSID:bytes=sizeof(CLSID);break;
    case VT_BSTR:case VT_LPSTR:case VT_LPWSTR:case VT_BLOB:case VT_VECTOR|VT_UI1:
        status=mf_variant_read(stream,&bytes,sizeof bytes);
        if(status!=S_OK)return status;
        break;
    default:return HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH);
    }
    if(((next.vt==VT_BSTR || next.vt==VT_LPWSTR) && (bytes&1)) ||
       (next.vt==VT_LPSTR && !bytes) || (next.vt==VT_LPWSTR && !bytes))return 0xc00d36bbU;
    void *payload=next.vt==VT_BSTR?(void *)SysAllocStringLen(NULL,bytes/2):CoTaskMemAlloc(bytes);
    if(!payload)return E_OUTOFMEMORY;
    if(bytes)status=mf_variant_read(stream,payload,bytes);
    if(status!=S_OK){
        if(next.vt==VT_BSTR)SysFreeString(payload);else CoTaskMemFree(payload);
        return status;
    }
    switch(next.vt){
    case VT_BSTR:next.bstrVal=payload;break;
    case VT_LPSTR:next.pszVal=payload;next.pszVal[bytes-1]=0;break;
    case VT_LPWSTR:next.pwszVal=payload;next.pwszVal[bytes/2-1]=0;break;
    case VT_BLOB:next.blob.cbSize=bytes;next.blob.pBlobData=payload;break;
    case VT_VECTOR|VT_UI1:next.caub.cElems=bytes;next.caub.pElems=payload;break;
    case VT_CLSID:next.puuid=payload;break;
    }
    *value=next;
    return S_OK;
}
