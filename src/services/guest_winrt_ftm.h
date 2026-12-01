#pragma once
/* -1 表示可依需求聚合 FTM，NULL 表示此物件已經關閉。 */
static HRESULT winrt_query_ftm(IUnknown *identity,IUnknown **slot,REFIID iid,void **out){
    IUnknown *marshal=InterlockedCompareExchangePointer((void *volatile *)slot,NULL,NULL);
    if(marshal==(IUnknown *)(uintptr_t)-1){
        IUnknown *fresh=NULL;
        HRESULT hr=CoCreateFreeThreadedMarshaler(identity,&fresh);
        if(FAILED(hr))return hr;
        marshal=InterlockedCompareExchangePointer((void *volatile *)slot,fresh,(void *)(uintptr_t)-1);
        if(marshal==(IUnknown *)(uintptr_t)-1)marshal=fresh;
        else IUnknown_Release(fresh);
    }
    return marshal?IUnknown_QueryInterface(marshal,iid,out):E_NOINTERFACE;
}
