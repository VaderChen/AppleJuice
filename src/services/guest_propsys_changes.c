/* 客體 COM 屬性變更物件及 STA 容器，保留呼叫者提供的 IPropertyChange。 */
#define COBJMACROS
#define CONST_VTABLE
#define _PROPSYS_
#include <propsys.h>
#include <propvarutil.h>
#include <stdint.h>

static const IID unknown_id = {0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID keyed_id = {0xfc0ca0a7,0xc316,0x4fd2,{0x90,0x31,0x3e,0x62,0x8e,0x6d,0x4f,0x23}};
static const IID change_id = {0xf917bc8a,0x1bba,0x4478,{0xa2,0x45,0x1b,0xde,3,0xeb,0x94,0x31}};
static const IID array_id = {0x380f5cad,0x1b5e,0x42f2,{0x80,0x5d,0x63,0x7f,0xd3,0x92,0xd3,0x1e}};
static BOOL same_guid(REFGUID a, REFGUID b) {
    const BYTE *left=(const BYTE*)a, *right=(const BYTE*)b;
    for (size_t i=0;i<sizeof(GUID);++i) if (left[i]!=right[i]) return FALSE;
    return TRUE;
}

typedef struct {
    IPropertyChange iface;
    LONG refs;
    PROPERTYKEY key;
    PKA_FLAGS operation;
    PROPVARIANT operand;
} Change;

static ULONG WINAPI change_add(IPropertyChange *self) {
    return InterlockedIncrement(&((Change*)self)->refs);
}
static ULONG WINAPI change_release(IPropertyChange *self) {
    Change *change = (Change*)self;
    ULONG count = InterlockedDecrement(&change->refs);
    if (!count) {
        PropVariantClear(&change->operand);
        CoTaskMemFree(change);
    }
    return count;
}
static HRESULT WINAPI change_query(IPropertyChange *self, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_POINTER;
    if (!same_guid(iid,&unknown_id) && !same_guid(iid,&change_id) && !same_guid(iid,&keyed_id))
        return E_NOINTERFACE;
    change_add(self);
    *out = self;
    return S_OK;
}
static HRESULT WINAPI set_key(IPropertyChange *self, REFPROPERTYKEY key) {
    if (!key) return E_POINTER;
    ((Change*)self)->key = *key;
    return S_OK;
}
static HRESULT WINAPI get_key(IPropertyChange *self, PROPERTYKEY *key) {
    if (!key) return E_POINTER;
    *key = ((Change*)self)->key;
    return S_OK;
}

/* 計數向量的描述元有共用的 ABI。先拼接借用的元素，再交給 PropVariantCopy 深複製一次。 */
static size_t element_width(VARTYPE type) {
    switch (type) {
    case VT_I1: case VT_UI1: return 1;
    case VT_I2: case VT_UI2: case VT_BOOL: return 2;
    case VT_I4: case VT_UI4: case VT_R4: case VT_ERROR: return 4;
    case VT_I8: case VT_UI8: case VT_R8: case VT_CY: case VT_DATE: case VT_FILETIME: return 8;
    case VT_LPSTR: case VT_LPWSTR: case VT_BSTR: return sizeof(void*);
    case VT_CLSID: return sizeof(CLSID);
    case VT_CF: return sizeof(CLIPDATA);
    case VT_BSTR_BLOB: return sizeof(BSTRBLOB);
    case VT_VARIANT: return sizeof(PROPVARIANT);
    default: return 0;
    }
}
static const BYTE *scalar_storage(REFPROPVARIANT value) {
    if (value->vt == VT_CLSID) return (const BYTE*)value->puuid;
    if (value->vt == VT_CF) return (const BYTE*)value->pclipdata;
    return (const BYTE*)&value->cVal;
}
static void copy_bytes(BYTE *out, const BYTE *in, size_t length) {
    for (size_t i=0; i<length; ++i) out[i]=in[i];
}
static void borrow_scalar(VARTYPE type, const BYTE *data, size_t width, PROPVARIANT *out) {
    *out = (PROPVARIANT){.vt=type};
    if (type==VT_VARIANT) *out=*(const PROPVARIANT*)data;
    else if (type==VT_CLSID) out->puuid=(CLSID*)data;
    else if (type==VT_CF) out->pclipdata=(CLIPDATA*)data;
    else copy_bytes((BYTE*)&out->cVal,data,width);
}
static HRESULT edit_vector(PKA_FLAGS operation, REFPROPVARIANT input,
                           REFPROPVARIANT operand, PROPVARIANT *out) {
    const BOOL empty = input->vt==VT_EMPTY;
    if (!empty && (input->vt & ~VT_TYPEMASK)!=VT_VECTOR) return DISP_E_TYPEMISMATCH;
    if (operand->vt==VT_EMPTY || (empty && operation==PKA_DELETE)) return PropVariantCopy(out,input);
    VARTYPE type = (empty ? operand->vt : input->vt) & VT_TYPEMASK;
    size_t width = element_width(type);
    if (!width) return DISP_E_TYPEMISMATCH;
    if (operand->vt!=type && operand->vt!=(VT_VECTOR|type) && !(type==VT_VARIANT && !(operand->vt&~VT_TYPEMASK)))
        return DISP_E_TYPEMISMATCH;
    ULONG original = empty ? 0 : input->caub.cElems;
    BOOL vector_operand = (operand->vt&VT_VECTOR)!=0;
    ULONG edits = vector_operand ? operand->caub.cElems : 1;
    const BYTE *before = empty ? NULL : input->caub.pElems;
    const BYTE *items = vector_operand ? operand->caub.pElems :
                        type==VT_VARIANT ? (const BYTE*)operand : scalar_storage(operand);
    if ((edits && !items) || (original && !before)) return E_INVALIDARG;
    if (original>SIZE_MAX/width || edits>SIZE_MAX/width) return E_INVALIDARG;
    ULONG capacity = original;
    if (operation==PKA_APPEND) {
        if (edits>UINT32_MAX-original) return E_OUTOFMEMORY;
        capacity+=edits;
    }
    if (capacity>SIZE_MAX/width) return E_OUTOFMEMORY;
    BYTE *data = capacity ? CoTaskMemAlloc((size_t)capacity*width) : NULL;
    if (capacity && !data) return E_OUTOFMEMORY;
    ULONG used = 0;
    for (ULONG i=0; i<original; ++i) {
        const BYTE *entry=before+(size_t)i*width;
        if (operation==PKA_DELETE) {
            PROPVARIANT left, right;
            borrow_scalar(type,entry,width,&left);
            ULONG j=0;
            for (;j<edits;++j) {
                borrow_scalar(type,items+(size_t)j*width,width,&right);
                if (!PropVariantCompareEx(&left,&right,PVCU_DEFAULT,PVCF_DEFAULT)) break;
            }
            if (j<edits) continue;
        }
        copy_bytes(data+(size_t)used++*width,entry,width);
    }
    if (operation==PKA_APPEND && edits) {
        copy_bytes(data+(size_t)used*width,items,(size_t)edits*width);
        used+=edits;
    }
    PROPVARIANT view={.vt=VT_VECTOR|type};
    view.caub.cElems=used;
    view.caub.pElems=data;
    HRESULT hr=PropVariantCopy(out,&view);
    CoTaskMemFree(data);
    return hr;
}
static HRESULT WINAPI apply_change(IPropertyChange *self, REFPROPVARIANT input, PROPVARIANT *out) {
    Change *change=(Change*)self;
    if (!out) return E_POINTER;
    if (out!=input) *out=(PROPVARIANT){0};
    if (!input) return E_POINTER;
    PROPVARIANT result={0};
    HRESULT hr=change->operation==PKA_SET ? PropVariantCopy(&result,&change->operand) :
        edit_vector(change->operation,input,&change->operand,&result);
    if (SUCCEEDED(hr) && out==input) hr=PropVariantClear(out);
    if (SUCCEEDED(hr)) *out=result;
    else PropVariantClear(&result);
    return hr;
}
static const IPropertyChangeVtbl change_methods={
    change_query,change_add,change_release,set_key,get_key,apply_change
};
__declspec(dllexport) HRESULT WINAPI GuestCreateSimplePropertyChange(PKA_FLAGS operation,
    REFPROPERTYKEY key, REFPROPVARIANT operand, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    if (!key || !operand || !iid) return E_POINTER;
    if ((unsigned)operation>PKA_DELETE) return E_INVALIDARG;
    Change *change=CoTaskMemAlloc(sizeof(*change));
    if (!change) return E_OUTOFMEMORY;
    *change=(Change){.iface={&change_methods},.refs=1,.key=*key,.operation=operation};
    HRESULT hr=PropVariantCopy(&change->operand,operand);
    if (SUCCEEDED(hr)) hr=change_query(&change->iface,iid,out);
    change_release(&change->iface);
    return hr;
}

typedef struct {
    IPropertyChangeArray iface;
    LONG refs;
    UINT count, capacity;
    ULONGLONG revision;
    IPropertyChange **items;
} ChangeArray;

static ULONG WINAPI array_add(IPropertyChangeArray *self) {
    return InterlockedIncrement(&((ChangeArray*)self)->refs);
}
static ULONG WINAPI array_release(IPropertyChangeArray *self) {
    ChangeArray *a=(ChangeArray*)self;
    ULONG refs=InterlockedDecrement(&a->refs);
    if (!refs) {
        while (a->count) {
            IPropertyChange *item=a->items[--a->count];
            IPropertyChange_Release(item);
        }
        CoTaskMemFree(a->items);
        CoTaskMemFree(a);
    }
    return refs;
}
static HRESULT WINAPI array_query(IPropertyChangeArray *self, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    if (!iid) return E_POINTER;
    if (!same_guid(iid,&array_id) && !same_guid(iid,&unknown_id)) return E_NOINTERFACE;
    array_add(self);
    *out=self;
    return S_OK;
}
static HRESULT WINAPI array_count(IPropertyChangeArray *self, UINT *out) {
    if (!out) return E_POINTER;
    *out=((ChangeArray*)self)->count;
    return S_OK;
}
static HRESULT WINAPI array_get(IPropertyChangeArray *self, UINT index, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    if (!iid) return E_POINTER;
    ChangeArray *a=(ChangeArray*)self;
    if (index>=a->count) return E_INVALIDARG;
    IPropertyChange *item=a->items[index];
    IPropertyChange_AddRef(item);
    HRESULT hr=IPropertyChange_QueryInterface(item,iid,out);
    IPropertyChange_Release(item);
    return hr;
}
static HRESULT WINAPI array_insert(IPropertyChangeArray *self, UINT index, IPropertyChange *item) {
    if (!item) return E_POINTER;
    ChangeArray *a=(ChangeArray*)self;
    if (index>a->count) return E_INVALIDARG;
    IPropertyChange_AddRef(item);
    if (index>a->count) { IPropertyChange_Release(item); return E_INVALIDARG; }
    if (a->count==a->capacity) {
        size_t limit=SIZE_MAX/sizeof(*a->items);
        if (limit>UINT32_MAX) limit=UINT32_MAX;
        if (a->capacity==limit) { IPropertyChange_Release(item); return E_OUTOFMEMORY; }
        UINT capacity=a->capacity>(limit/2) ? (UINT)limit : a->capacity ? 2*a->capacity : 4;
        void *larger=CoTaskMemRealloc(a->items,(size_t)capacity*sizeof(*a->items));
        if (!larger) { IPropertyChange_Release(item); return E_OUTOFMEMORY; }
        a->items=larger;
        a->capacity=capacity;
    }
    for (UINT i=a->count; i>index; --i) a->items[i]=a->items[i-1];
    a->items[index]=item;
    ++a->count;
    ++a->revision;
    return S_OK;
}
static HRESULT WINAPI array_append(IPropertyChangeArray *self, IPropertyChange *item) {
    return array_insert(self,((ChangeArray*)self)->count,item);
}
static HRESULT WINAPI array_remove(IPropertyChangeArray *self, UINT index) {
    ChangeArray *a=(ChangeArray*)self;
    if (index>=a->count) return E_INVALIDARG;
    IPropertyChange *removed=a->items[index];
    --a->count;
    for (UINT i=index;i<a->count;++i) a->items[i]=a->items[i+1];
    ++a->revision;
    IPropertyChange_Release(removed);
    return S_OK;
}
/* 鍵可透過 IObjectWithPropertyKey 改寫，搜尋時必須詢問目前的物件。
   第三方 GetPropertyKey 可能重入修改陣列，不能再用先前的位置。 */
static HRESULT find_key(ChangeArray *a, REFPROPERTYKEY key, UINT *index) {
    ULONGLONG revision=a->revision;
    for (UINT i=0;i<a->count;++i) {
        PROPERTYKEY current;
        IPropertyChange *item=a->items[i];
        IPropertyChange_AddRef(item);
        HRESULT hr=IPropertyChange_GetPropertyKey(item,&current);
        IPropertyChange_Release(item);
        if (hr!=S_OK) return FAILED(hr) ? hr : E_FAIL;
        if (revision!=a->revision) return HRESULT_FROM_WIN32(ERROR_RETRY);
        if (current.pid==key->pid && same_guid(&current.fmtid,&key->fmtid)) {
            *index=i;
            return S_OK;
        }
    }
    return S_FALSE;
}
static HRESULT WINAPI array_replace(IPropertyChangeArray *self, IPropertyChange *item) {
    if (!item) return E_POINTER;
    ChangeArray *a=(ChangeArray*)self;
    PROPERTYKEY key;
    UINT index;
    IPropertyChange_AddRef(item);
    HRESULT hr=IPropertyChange_GetPropertyKey(item,&key);
    if (hr!=S_OK) { IPropertyChange_Release(item); return FAILED(hr) ? hr : E_FAIL; }
    hr=find_key(a,&key,&index);
    if (hr==S_FALSE) hr=array_append(self,item);
    else if (hr==S_OK) {
        IPropertyChange *old=a->items[index];
        a->items[index]=item;
        ++a->revision;
        IPropertyChange_Release(old);
        return S_OK;
    }
    IPropertyChange_Release(item);
    return hr;
}
static HRESULT WINAPI array_has(IPropertyChangeArray *self, REFPROPERTYKEY key) {
    if (!key) return E_POINTER;
    UINT index;
    HRESULT hr=find_key((ChangeArray*)self,key,&index);
    return hr==S_FALSE ? E_FAIL : hr;
}
static const IPropertyChangeArrayVtbl array_methods={
    array_query,array_add,array_release,array_count,array_get,array_insert,array_append,
    array_replace,array_remove,array_has
};
__declspec(dllexport) HRESULT WINAPI GuestCreatePropertyChangeArray(const PROPERTYKEY *keys,
    const PKA_FLAGS *operations, const PROPVARIANT *operands, UINT count, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    if (!iid) return E_POINTER;
    if (count && (!keys || !operations || !operands)) return E_INVALIDARG;
    ChangeArray *a=CoTaskMemAlloc(sizeof(*a));
    if (!a) return E_OUTOFMEMORY;
    *a=(ChangeArray){.iface={&array_methods},.refs=1};
    HRESULT hr=S_OK;
    for (UINT i=0;i<count && SUCCEEDED(hr);++i) {
        IPropertyChange *item;
        hr=GuestCreateSimplePropertyChange(operations[i],keys+i,operands+i,&change_id,(void**)&item);
        if (SUCCEEDED(hr)) {
            hr=array_append(&a->iface,item);
            IPropertyChange_Release(item);
        }
    }
    if (SUCCEEDED(hr)) hr=array_query(&a->iface,iid,out);
    array_release(&a->iface);
    return hr;
}
_Static_assert(__builtin_types_compatible_p(__typeof__(GuestCreateSimplePropertyChange),__typeof__(PSCreateSimplePropertyChange)),"simple change ABI");
_Static_assert(__builtin_types_compatible_p(__typeof__(GuestCreatePropertyChangeArray),__typeof__(PSCreatePropertyChangeArray)),"change array ABI");
