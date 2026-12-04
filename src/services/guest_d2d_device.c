// Direct2D 的 COM 物件在客體執行，圖形資源、同步與傳輸由同一 DXGI／D3D11 裝置承接。
#define _WIN32_WINNT 0x0602
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d11_1.h>
#include <wincodec.h>
#include <d2d1_1.h>
#include <d2derr.h>
#include <float.h>
#include <stdint.h>
#include <string.h>

typedef struct Object Object;
typedef struct Factory Factory;
typedef struct Device Device;
typedef struct Bitmap Bitmap;
typedef struct Context Context;
typedef struct ID2D1Image ID2D1Image;

struct Object {
    const void *vtable;
    const IID *const *interfaces;
    Factory *factory;
    void (*destroy)(Object *);
    volatile LONG refs;
};
struct Factory {
    Object base;
    D2D1_FACTORY_TYPE threading;
};
struct Device {
    Object base;
    IDXGIDevice *dxgi;
    ID3D11Device *graphics;
    ID3D11DeviceContext *immediate;
    ID3D11DeviceContext1 *immediate1;
    DECLSPEC_ALIGN(8) volatile LONG64 memory_budget;
};
struct Bitmap {
    Object base;
    Device *device;
    IDXGISurface *surface;
    ID3D11Texture2D *texture;
    DXGI_SURFACE_DESC desc;
    D2D1_BITMAP_PROPERTIES1 properties;
    BOOL mapped;
};
struct Context {
    Object base;
    Device *device;
    Bitmap *target;
    ID3D11RenderTargetView *view;
    IDWriteRenderingParams *text_params;
    HRESULT error;
    D2D1_TAG tags[2],error_tags[2];
    D2D1_MATRIX_3X2_F transform;
    D2D1_ANTIALIAS_MODE antialias;
    D2D1_TEXT_ANTIALIAS_MODE text_antialias;
    D2D1_UNIT_MODE unit;
    D2D1_PRIMITIVE_BLEND blend;
    D2D1_RENDERING_CONTROLS rendering;
    FLOAT dpi_x,dpi_y;
    RECT clips[64];
    UINT clip_count;
    BOOL drawing;
};
typedef struct {
    Object base;
    Device *device;
    D2D1_COLOR_F color;
    D2D1_MATRIX_3X2_F transform;
    FLOAT opacity;
} Brush;

static const D2D1_MATRIX_3X2_F identity={.m={ {1,0},{0,1},{0,0} }};
static const ID2D1Factory1Vtbl factory_vtable;
static const ID2D1DeviceVtbl device_vtable;
static const ID2D1DeviceContextVtbl context_vtable;
static const ID2D1Bitmap1Vtbl bitmap_vtable;
static const ID2D1SolidColorBrushVtbl brush_vtable;
static const IID *const factory_iids[]={&IID_ID2D1Factory,&IID_ID2D1Factory1,NULL};
static const IID *const device_iids[]={&IID_ID2D1Resource,&IID_ID2D1Device,NULL};
static const IID *const context_iids[]={&IID_ID2D1Resource,&IID_ID2D1RenderTarget,&IID_ID2D1DeviceContext,NULL};
static const IID *const bitmap_iids[]={&IID_ID2D1Resource,&IID_ID2D1Image,&IID_ID2D1Bitmap,&IID_ID2D1Bitmap1,NULL};
static const IID *const brush_iids[]={&IID_ID2D1Resource,&IID_ID2D1Brush,&IID_ID2D1SolidColorBrush,NULL};

static void *alloc(SIZE_T size) { return HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,size); }
static void dealloc(void *ptr) { HeapFree(GetProcessHeap(),0,ptr); }
static BOOL finite(FLOAT value) { return value>=-FLT_MAX && value<=FLT_MAX; }
static FLOAT unit(FLOAT value) { return value>0?(value<1?value:1):0; }
static void add(IUnknown *object) { if(object)IUnknown_AddRef(object); }
static void release(IUnknown *object) { if(object)IUnknown_Release(object); }
static ULONG WINAPI object_add(IUnknown *iface) {
    return InterlockedIncrement(&((Object *)iface)->refs);
}
static ULONG WINAPI object_release(IUnknown *iface) {
    Object *object=(Object *)iface;
    ULONG refs=InterlockedDecrement(&object->refs);
    if(!refs){
        if(object->destroy)object->destroy(object);
        release((IUnknown *)object->factory);dealloc(object);
    }
    return refs;
}
static HRESULT WINAPI object_query(IUnknown *iface,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    Object *object=(Object *)iface;
    BOOL match=IsEqualGUID(iid,&IID_IUnknown);
    for(unsigned i=0;!match && object->interfaces[i];++i)match=IsEqualGUID(iid,object->interfaces[i]);
    if(!match)return E_NOINTERFACE;
    object_add(iface);*out=iface;return S_OK;
}
static void WINAPI get_factory(ID2D1Resource *iface,ID2D1Factory **out) {
    if(out){
        Factory *factory=((Object *)iface)->factory;
        add((IUnknown *)factory);*out=(ID2D1Factory *)factory;
    }
}
static void init(Object *object,const void *vtable,const IID *const *iids,Factory *factory,void (*destroy)(Object *)) {
    object->vtable=vtable;object->interfaces=iids;object->factory=factory;object->destroy=destroy;object->refs=1;
    add((IUnknown *)factory);
}
static Factory *make_factory(D2D1_FACTORY_TYPE threading) {
    Factory *factory=alloc(sizeof(*factory));
    if(factory){init(&factory->base,&factory_vtable,factory_iids,NULL,NULL);factory->threading=threading;}
    return factory;
}
static void destroy_device(Object *self) {
    Device *d=(Device *)self;
    release((IUnknown *)d->immediate1);release((IUnknown *)d->immediate);
    release((IUnknown *)d->graphics);release((IUnknown *)d->dxgi);
}
static HRESULT make_device(Factory *factory,IDXGIDevice *dxgi,Device **out) {
    *out=NULL;
    if(!dxgi)return E_INVALIDARG;
    ID3D11Device *graphics=NULL;
    HRESULT hr=IDXGIDevice_QueryInterface(dxgi,&IID_ID3D11Device,(void **)&graphics);
    if(FAILED(hr))return hr;
    if(!(ID3D11Device_GetCreationFlags(graphics)&D3D11_CREATE_DEVICE_BGRA_SUPPORT)){
        ID3D11Device_Release(graphics);return E_INVALIDARG;
    }
    Device *device=alloc(sizeof(*device));
    if(!device){ID3D11Device_Release(graphics);return E_OUTOFMEMORY;}
    init(&device->base,&device_vtable,device_iids,factory,destroy_device);
    device->dxgi=dxgi;IDXGIDevice_AddRef(dxgi);device->graphics=graphics;
    ID3D11Device_GetImmediateContext(graphics,&device->immediate);
    if(!device->immediate){object_release((IUnknown *)device);return E_FAIL;}
    (void)ID3D11DeviceContext_QueryInterface(device->immediate,&IID_ID3D11DeviceContext1,(void **)&device->immediate1);
    *out=device;return S_OK;
}
static void destroy_context(Object *self) {
    Context *c=(Context *)self;
    release((IUnknown *)c->view);release((IUnknown *)c->target);release((IUnknown *)c->text_params);
    release((IUnknown *)c->device);
}
static HRESULT make_context(Device *device,D2D1_DEVICE_CONTEXT_OPTIONS options,Context **out) {
    *out=NULL;
    if(options&~D2D1_DEVICE_CONTEXT_OPTIONS_ENABLE_MULTITHREADED_OPTIMIZATIONS)return E_INVALIDARG;
    Context *c=alloc(sizeof(*c));
    if(!c)return E_OUTOFMEMORY;
    init(&c->base,&context_vtable,context_iids,device->base.factory,destroy_context);
    c->device=device;object_add((IUnknown *)device);c->transform=identity;c->dpi_x=c->dpi_y=96.0f;
    c->rendering.bufferPrecision=D2D1_BUFFER_PRECISION_8BPC_UNORM;
    *out=c;return S_OK;
}
static HRESULT mark(Context *c,HRESULT hr) {
    if(FAILED(hr) && SUCCEEDED(c->error)){
        c->error=hr;c->error_tags[0]=c->tags[0];c->error_tags[1]=c->tags[1];
    }
    return hr;
}
static BOOL format_supported(DXGI_FORMAT format) {
    return format==DXGI_FORMAT_B8G8R8A8_UNORM || format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           format==DXGI_FORMAT_R8G8B8A8_UNORM || format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
}
static BOOL valid_pixel_format(D2D1_PIXEL_FORMAT format) {
    return format_supported(format.format) && (format.alphaMode==D2D1_ALPHA_MODE_PREMULTIPLIED ||
                                                format.alphaMode==D2D1_ALPHA_MODE_IGNORE);
}
static BOOL valid_dpi(FLOAT x,FLOAT y) {
    return (!x && !y) || (x>0 && y>0 && finite(x) && finite(y));
}
static void destroy_bitmap(Object *self) {
    Bitmap *bitmap=(Bitmap *)self;
    if(bitmap->mapped)IDXGISurface_Unmap(bitmap->surface);
    release((IUnknown *)bitmap->texture);release((IUnknown *)bitmap->surface);
    release((IUnknown *)bitmap->device);
}
static HRESULT make_bitmap(Device *device,IDXGISurface *surface,
                           const D2D1_BITMAP_PROPERTIES1 *properties,Bitmap **out) {
    *out=NULL;
    if(!surface)return E_INVALIDARG;
    DXGI_SURFACE_DESC desc;
    HRESULT hr=IDXGISurface_GetDesc(surface,&desc);
    if(FAILED(hr))return hr;
    D2D1_BITMAP_PROPERTIES1 prop={0};
    if(properties)prop=*properties;
    if(!prop.pixelFormat.format)prop.pixelFormat.format=desc.Format;
    if(!prop.pixelFormat.alphaMode)prop.pixelFormat.alphaMode=D2D1_ALPHA_MODE_PREMULTIPLIED;
    if(!valid_dpi(prop.dpiX,prop.dpiY))return E_INVALIDARG;
    if(!prop.dpiX)prop.dpiX=prop.dpiY=96.0f;
    if(!valid_pixel_format(prop.pixelFormat) || prop.pixelFormat.format!=desc.Format)
        return (HRESULT)D2DERR_UNSUPPORTED_PIXEL_FORMAT;
    if(desc.SampleDesc.Count!=1 || prop.colorContext || (prop.bitmapOptions&~15U))return E_INVALIDARG;
    if(prop.bitmapOptions&D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE)return E_NOTIMPL;

    ID3D11Texture2D *texture=NULL;
    hr=IDXGISurface_QueryInterface(surface,&IID_ID3D11Texture2D,(void **)&texture);
    if(FAILED(hr))return hr;
    ID3D11Device *graphics=NULL;
    ID3D11Texture2D_GetDevice(texture,&graphics);
    if(graphics!=device->graphics)hr=D2DERR_WRONG_RESOURCE_DOMAIN;
    release((IUnknown *)graphics);
    D3D11_TEXTURE2D_DESC texture_desc;
    ID3D11Texture2D_GetDesc(texture,&texture_desc);
    if(!properties){
        if(texture_desc.BindFlags&D3D11_BIND_RENDER_TARGET)prop.bitmapOptions|=D2D1_BITMAP_OPTIONS_TARGET;
        if(!(texture_desc.BindFlags&D3D11_BIND_SHADER_RESOURCE))prop.bitmapOptions|=D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    }
    if((prop.bitmapOptions&D2D1_BITMAP_OPTIONS_TARGET) && !(texture_desc.BindFlags&D3D11_BIND_RENDER_TARGET))hr=E_INVALIDARG;
    if(prop.bitmapOptions&D2D1_BITMAP_OPTIONS_CPU_READ){
        if(prop.bitmapOptions!=(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW) ||
           texture_desc.Usage!=D3D11_USAGE_STAGING || !(texture_desc.CPUAccessFlags&D3D11_CPU_ACCESS_READ))hr=E_INVALIDARG;
    }
    if(FAILED(hr)){ID3D11Texture2D_Release(texture);return hr;}
    Bitmap *bitmap=alloc(sizeof(*bitmap));
    if(!bitmap){ID3D11Texture2D_Release(texture);return E_OUTOFMEMORY;}
    init(&bitmap->base,&bitmap_vtable,bitmap_iids,device->base.factory,destroy_bitmap);
    bitmap->device=device;object_add((IUnknown *)device);bitmap->texture=texture;
    bitmap->surface=surface;IDXGISurface_AddRef(surface);
    bitmap->desc=desc;bitmap->properties=prop;*out=bitmap;return S_OK;
}
static Bitmap *own_bitmap(const void *object) {
    if(!object || ((const Object *)object)->vtable!=&bitmap_vtable)return NULL;
    return (Bitmap *)object;
}
static HRESULT change_target(Context *context,ID2D1Image *image) {
    Bitmap *next=own_bitmap(image);
    ID3D11RenderTargetView *view=NULL;
    if(image && (!next || !(next->properties.bitmapOptions&D2D1_BITMAP_OPTIONS_TARGET) || next->mapped))
        return D2DERR_INVALID_TARGET;
    if(next && next->device!=context->device)return D2DERR_WRONG_RESOURCE_DOMAIN;
    if(next==context->target)return S_OK;
    if(next){
        HRESULT hr=ID3D11Device_CreateRenderTargetView(context->device->graphics,(ID3D11Resource *)next->texture,NULL,&view);
        if(FAILED(hr))return hr;
        object_add((IUnknown *)next);
    }
    release((IUnknown *)context->view);release((IUnknown *)context->target);
    context->view=view;context->target=next;return S_OK;
}
static HRESULT make_surface_context(Factory *factory,IDXGISurface *surface,
                                    const D2D1_BITMAP_PROPERTIES1 *properties,
                                    D2D1_DEVICE_CONTEXT_OPTIONS options,Context **out) {
    *out=NULL;
    if(!surface)return E_INVALIDARG;
    IDXGIDevice *dxgi=NULL;
    HRESULT hr=IDXGISurface_GetDevice(surface,&IID_IDXGIDevice,(void **)&dxgi);
    if(FAILED(hr))return hr;
    Device *device=NULL;
    hr=make_device(factory,dxgi,&device);
    IDXGIDevice_Release(dxgi);
    if(FAILED(hr))return hr;
    Context *context=NULL;
    Bitmap *bitmap=NULL;
    hr=make_context(device,options,&context);
    if(SUCCEEDED(hr))hr=make_bitmap(device,surface,properties,&bitmap);
    if(SUCCEEDED(hr)){
        hr=change_target(context,(ID2D1Image *)bitmap);
        if(SUCCEEDED(hr) && properties && properties->dpiX){
            context->dpi_x=properties->dpiX;context->dpi_y=properties->dpiY;
        }
    }
    release((IUnknown *)bitmap);object_release((IUnknown *)device);
    if(FAILED(hr))release((IUnknown *)context);
    else *out=context;
    return hr;
}

HRESULT WINAPI D2D1CreateFactory(D2D1_FACTORY_TYPE type,REFIID iid,
                                 const D2D1_FACTORY_OPTIONS *options,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if((type!=D2D1_FACTORY_TYPE_SINGLE_THREADED && type!=D2D1_FACTORY_TYPE_MULTI_THREADED) ||
       (options && options->debugLevel>D2D1_DEBUG_LEVEL_INFORMATION))return E_INVALIDARG;
    Factory *factory=make_factory(type);
    if(!factory)return E_OUTOFMEMORY;
    HRESULT hr=object_query((IUnknown *)factory,iid,out);
    object_release((IUnknown *)factory);return hr;
}
static BOOL valid_creation(const D2D1_CREATION_PROPERTIES *p) {
    return !p || (p->threadingMode<=D2D1_THREADING_MODE_MULTI_THREADED &&
                  p->debugLevel<=D2D1_DEBUG_LEVEL_INFORMATION &&
                  !(p->options&~D2D1_DEVICE_CONTEXT_OPTIONS_ENABLE_MULTITHREADED_OPTIMIZATIONS));
}
HRESULT WINAPI D2D1CreateDevice(IDXGIDevice *dxgi,const D2D1_CREATION_PROPERTIES *p,ID2D1Device **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!dxgi || !valid_creation(p))return E_INVALIDARG;
    Factory *factory=make_factory(p?(D2D1_FACTORY_TYPE)p->threadingMode:D2D1_FACTORY_TYPE_MULTI_THREADED);
    if(!factory)return E_OUTOFMEMORY;
    Device *device=NULL;
    HRESULT hr=make_device(factory,dxgi,&device);
    object_release((IUnknown *)factory);
    if(SUCCEEDED(hr))*out=(ID2D1Device *)device;
    return hr;
}
HRESULT WINAPI D2D1CreateDeviceContext(IDXGISurface *surface,const D2D1_CREATION_PROPERTIES *p,ID2D1DeviceContext **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!surface || !valid_creation(p))return E_INVALIDARG;
    Factory *factory=make_factory(p?(D2D1_FACTORY_TYPE)p->threadingMode:D2D1_FACTORY_TYPE_MULTI_THREADED);
    if(!factory)return E_OUTOFMEMORY;
    Context *context=NULL;
    HRESULT hr=make_surface_context(factory,surface,NULL,p?p->options:D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&context);
    object_release((IUnknown *)factory);
    if(SUCCEEDED(hr))*out=(ID2D1DeviceContext *)context;
    return hr;
}

static HRESULT WINAPI factory_create_device(ID2D1Factory1 *self,IDXGIDevice *dxgi,ID2D1Device **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    Device *device=NULL;
    HRESULT hr=make_device((Factory *)self,dxgi,&device);
    if(SUCCEEDED(hr))*out=(ID2D1Device *)device;
    return hr;
}
static HRESULT WINAPI factory_create_surface_target(ID2D1Factory *self,IDXGISurface *surface,
                                                   const D2D1_RENDER_TARGET_PROPERTIES *properties,ID2D1RenderTarget **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!properties || !valid_dpi(properties->dpiX,properties->dpiY))return E_INVALIDARG;
    if(properties->type>D2D1_RENDER_TARGET_TYPE_HARDWARE || properties->usage || properties->minLevel)
        return E_NOTIMPL;
    if(properties->type==D2D1_RENDER_TARGET_TYPE_SOFTWARE)return D2DERR_UNSUPPORTED_OPERATION;
    const D2D1_BITMAP_PROPERTIES1 bitmap={
        .pixelFormat=properties->pixelFormat,.dpiX=properties->dpiX,.dpiY=properties->dpiY,
        .bitmapOptions=D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW
    };
    Context *context=NULL;
    HRESULT hr=make_surface_context((Factory *)self,surface,&bitmap,D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&context);
    if(SUCCEEDED(hr))*out=(ID2D1RenderTarget *)context;
    return hr;
}
static void WINAPI get_desktop_dpi(ID2D1Factory *self,FLOAT *x,FLOAT *y) {
    (void)self;
    HDC dc=GetDC(NULL);
    int dpi_x=dc?GetDeviceCaps(dc,LOGPIXELSX):0,dpi_y=dc?GetDeviceCaps(dc,LOGPIXELSY):0;
    if(dc)ReleaseDC(NULL,dc);
    if(x)*x=dpi_x>0?(FLOAT)dpi_x:96.0f;
    if(y)*y=dpi_y>0?(FLOAT)dpi_y:96.0f;
}
static HRESULT WINAPI reload_metrics(ID2D1Factory *self) {
    // DPI 每次由宿主顯示資料取得，工廠沒有舊快照要回收。
    (void)self;return S_OK;
}
static HRESULT WINAPI device_create_context(ID2D1Device *self,D2D1_DEVICE_CONTEXT_OPTIONS options,ID2D1DeviceContext **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    Context *context=NULL;
    HRESULT hr=make_context((Device *)self,options,&context);
    if(SUCCEEDED(hr))*out=(ID2D1DeviceContext *)context;
    return hr;
}
static void WINAPI set_memory_limit(ID2D1Device *self,UINT64 limit) {
    InterlockedExchange64(&((Device *)self)->memory_budget,(LONG64)limit);
}
static UINT64 WINAPI get_memory_limit(ID2D1Device *self) {
    return (UINT64)InterlockedCompareExchange64(&((Device *)self)->memory_budget,0,0);
}
static void WINAPI clear_resources(ID2D1Device *self,UINT32 age) {
    // 資源由 COM 物件直接持有，裝置未保留已釋放的紋理。
    (void)self;(void)age;
}
static void WINAPI get_device(ID2D1DeviceContext *self,ID2D1Device **out) {
    if(out){Device *device=((Context *)self)->device;object_add((IUnknown *)device);*out=(ID2D1Device *)device;}
}
static void WINAPI set_target(ID2D1DeviceContext *self,ID2D1Image *image) {
    Context *c=(Context *)self;
    mark(c,change_target(c,image));
}
static void WINAPI get_target(ID2D1DeviceContext *self,ID2D1Image **out) {
    if(out){Bitmap *bitmap=((Context *)self)->target;add((IUnknown *)bitmap);*out=(ID2D1Image *)bitmap;}
}
static HRESULT WINAPI bitmap_from_surface(ID2D1DeviceContext *self,IDXGISurface *surface,
                                         const D2D1_BITMAP_PROPERTIES1 *properties,ID2D1Bitmap1 **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    Bitmap *bitmap=NULL;
    HRESULT hr=make_bitmap(((Context *)self)->device,surface,properties,&bitmap);
    if(SUCCEEDED(hr))*out=(ID2D1Bitmap1 *)bitmap;
    return hr;
}
static UINT32 WINAPI max_bitmap_size(ID2D1RenderTarget *self) {
    const D3D_FEATURE_LEVEL level=ID3D11Device_GetFeatureLevel(((Context *)self)->device->graphics);
    if(level>=D3D_FEATURE_LEVEL_11_0)return 16384;
    if(level>=D3D_FEATURE_LEVEL_10_0)return 8192;
    return level>=D3D_FEATURE_LEVEL_9_3?4096:2048;
}
static HRESULT WINAPI create_bitmap(ID2D1DeviceContext *self,D2D1_SIZE_U size,const void *data,UINT32 pitch,
                                   const D2D1_BITMAP_PROPERTIES1 *properties,ID2D1Bitmap1 **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!properties || !size.width || !size.height)return E_INVALIDARG;
    const UINT limit=max_bitmap_size((ID2D1RenderTarget *)self);
    if(size.width>limit || size.height>limit)return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    if(!valid_pixel_format(properties->pixelFormat))return (HRESULT)D2DERR_UNSUPPORTED_PIXEL_FORMAT;
    if(data && pitch<size.width*4)return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC desc={
        .Width=size.width,.Height=size.height,.MipLevels=1,.ArraySize=1,.Format=properties->pixelFormat.format,
        .SampleDesc={1,0},.Usage=D3D11_USAGE_DEFAULT
    };
    const D2D1_BITMAP_OPTIONS options=properties->bitmapOptions;
    if(options&D2D1_BITMAP_OPTIONS_CPU_READ){desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;}
    else{
        if(!(options&D2D1_BITMAP_OPTIONS_CANNOT_DRAW))desc.BindFlags|=D3D11_BIND_SHADER_RESOURCE;
        if(options&D2D1_BITMAP_OPTIONS_TARGET)desc.BindFlags|=D3D11_BIND_RENDER_TARGET;
    }
    if(properties->colorContext || (options&(D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE|~15U)))return E_NOTIMPL;
    ID3D11Texture2D *texture=NULL;
    const D3D11_SUBRESOURCE_DATA initial={data,pitch,0};
    HRESULT hr=ID3D11Device_CreateTexture2D(((Context *)self)->device->graphics,&desc,data?&initial:NULL,&texture);
    if(FAILED(hr))return hr;
    IDXGISurface *surface=NULL;
    hr=ID3D11Texture2D_QueryInterface(texture,&IID_IDXGISurface,(void **)&surface);
    ID3D11Texture2D_Release(texture);
    if(FAILED(hr))return hr;
    hr=bitmap_from_surface(self,surface,properties,out);
    IDXGISurface_Release(surface);return hr;
}
static HRESULT WINAPI create_base_bitmap(ID2D1RenderTarget *self,D2D1_SIZE_U size,const void *data,UINT32 pitch,
                                        const D2D1_BITMAP_PROPERTIES *properties,ID2D1Bitmap **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!properties)return E_INVALIDARG;
    D2D1_BITMAP_PROPERTIES1 prop={.pixelFormat=properties->pixelFormat,.dpiX=properties->dpiX,.dpiY=properties->dpiY};
    ID2D1Bitmap1 *bitmap=NULL;
    HRESULT hr=create_bitmap((ID2D1DeviceContext *)self,size,data,pitch,&prop,&bitmap);
    if(SUCCEEDED(hr))*out=(ID2D1Bitmap *)bitmap;
    return hr;
}
static D2D1_SIZE_U WINAPI bitmap_pixels(ID2D1Bitmap *self) {
    const Bitmap *bitmap=(Bitmap *)self;
    return (D2D1_SIZE_U){bitmap->desc.Width,bitmap->desc.Height};
}
static D2D1_SIZE_F WINAPI bitmap_size(ID2D1Bitmap *self) {
    const Bitmap *bitmap=(Bitmap *)self;
    return (D2D1_SIZE_F){bitmap->desc.Width*(96.0f/bitmap->properties.dpiX),bitmap->desc.Height*(96.0f/bitmap->properties.dpiY)};
}
static D2D1_PIXEL_FORMAT WINAPI bitmap_format(ID2D1Bitmap *self) { return ((Bitmap *)self)->properties.pixelFormat; }
static void WINAPI bitmap_dpi(ID2D1Bitmap *self,FLOAT *x,FLOAT *y) {
    const Bitmap *bitmap=(Bitmap *)self;
    if(x)*x=bitmap->properties.dpiX;
    if(y)*y=bitmap->properties.dpiY;
}
static void WINAPI bitmap_color_context(ID2D1Bitmap1 *self,ID2D1ColorContext **out) {
    (void)self;
    if(out)*out=NULL;
}
static D2D1_BITMAP_OPTIONS WINAPI bitmap_options(ID2D1Bitmap1 *self) { return ((Bitmap *)self)->properties.bitmapOptions; }
static HRESULT WINAPI bitmap_surface(ID2D1Bitmap1 *self,IDXGISurface **out) {
    if(!out)return E_POINTER;
    *out=((Bitmap *)self)->surface;IDXGISurface_AddRef(*out);return S_OK;
}
static HRESULT WINAPI bitmap_map(ID2D1Bitmap1 *self,D2D1_MAP_OPTIONS options,D2D1_MAPPED_RECT *out) {
    if(!out)return E_POINTER;
    *out=(D2D1_MAPPED_RECT){0};
    Bitmap *bitmap=(Bitmap *)self;
    if(bitmap->mapped)return D2DERR_WRONG_STATE;
    if(options!=D2D1_MAP_OPTIONS_READ || !(bitmap->properties.bitmapOptions&D2D1_BITMAP_OPTIONS_CPU_READ))return E_INVALIDARG;
    DXGI_MAPPED_RECT map={0};
    const HRESULT hr=IDXGISurface_Map(bitmap->surface,&map,DXGI_MAP_READ);
    if(SUCCEEDED(hr)){
        bitmap->mapped=TRUE;out->pitch=(UINT32)map.Pitch;out->bits=map.pBits;
    }
    return hr;
}
static HRESULT WINAPI bitmap_unmap(ID2D1Bitmap1 *self) {
    Bitmap *bitmap=(Bitmap *)self;
    if(!bitmap->mapped)return D2DERR_WRONG_STATE;
    HRESULT hr=IDXGISurface_Unmap(bitmap->surface);
    if(SUCCEEDED(hr))bitmap->mapped=FALSE;
    return hr;
}
static BOOL inside(const D2D1_RECT_U *rect,const Bitmap *bitmap) {
    return rect->left<=rect->right && rect->top<=rect->bottom &&
           rect->right<=bitmap->desc.Width && rect->bottom<=bitmap->desc.Height;
}
static HRESULT WINAPI bitmap_write(ID2D1Bitmap *self,const D2D1_RECT_U *area,const void *data,UINT32 pitch) {
    Bitmap *bitmap=(Bitmap *)self;
    if(bitmap->mapped || (bitmap->properties.bitmapOptions&D2D1_BITMAP_OPTIONS_CPU_READ))return D2DERR_WRONG_STATE;
    const D2D1_RECT_U rect=area?*area:(D2D1_RECT_U){0,0,bitmap->desc.Width,bitmap->desc.Height};
    if(!data || !inside(&rect,bitmap) || pitch<(rect.right-rect.left)*4)return E_INVALIDARG;
    if(rect.left==rect.right || rect.top==rect.bottom)return S_OK;
    const D3D11_BOX box={rect.left,rect.top,0,rect.right,rect.bottom,1};
    ID3D11DeviceContext_UpdateSubresource(bitmap->device->immediate,(ID3D11Resource *)bitmap->texture,0,&box,data,pitch,0);
    return ID3D11Device_GetDeviceRemovedReason(bitmap->device->graphics);
}
static HRESULT copy_bitmap(Bitmap *dest,const D2D1_POINT_2U *point,Bitmap *source,const D2D1_RECT_U *area) {
    if(!source || dest->device!=source->device)return D2DERR_WRONG_RESOURCE_DOMAIN;
    if(dest->mapped || source->mapped || dest->texture==source->texture)return D2DERR_WRONG_STATE;
    if(dest->desc.Format!=source->desc.Format)return (HRESULT)D2DERR_UNSUPPORTED_PIXEL_FORMAT;
    const D2D1_RECT_U rect=area?*area:(D2D1_RECT_U){0,0,source->desc.Width,source->desc.Height};
    const D2D1_POINT_2U at=point?*point:(D2D1_POINT_2U){0,0};
    if(!inside(&rect,source) || at.x>dest->desc.Width || at.y>dest->desc.Height ||
       rect.right-rect.left>dest->desc.Width-at.x || rect.bottom-rect.top>dest->desc.Height-at.y)return E_INVALIDARG;
    if(rect.left==rect.right || rect.top==rect.bottom)return S_OK;
    const D3D11_BOX box={rect.left,rect.top,0,rect.right,rect.bottom,1};
    ID3D11DeviceContext_CopySubresourceRegion(dest->device->immediate,(ID3D11Resource *)dest->texture,0,
                                            at.x,at.y,0,(ID3D11Resource *)source->texture,0,&box);
    return ID3D11Device_GetDeviceRemovedReason(dest->device->graphics);
}
static HRESULT WINAPI bitmap_copy(ID2D1Bitmap *self,const D2D1_POINT_2U *at,ID2D1Bitmap *source,const D2D1_RECT_U *rect) {
    return copy_bitmap((Bitmap *)self,at,own_bitmap(source),rect);
}
static HRESULT WINAPI bitmap_copy_target(ID2D1Bitmap *self,const D2D1_POINT_2U *at,ID2D1RenderTarget *source,const D2D1_RECT_U *rect) {
    if(!source || ((Object *)source)->vtable!=&context_vtable)return D2DERR_WRONG_RESOURCE_DOMAIN;
    const Context *context=(Context *)source;
    if(context->drawing)return D2DERR_WRONG_STATE;
    return copy_bitmap((Bitmap *)self,at,context->target,rect);
}

static void destroy_brush(Object *self) { release((IUnknown *)((Brush *)self)->device); }
static HRESULT WINAPI solid_brush(ID2D1RenderTarget *self,const D2D1_COLOR_F *color,const D2D1_BRUSH_PROPERTIES *properties,
                                 ID2D1SolidColorBrush **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!color)return E_INVALIDARG;
    Brush *brush=alloc(sizeof(*brush));if(!brush)return E_OUTOFMEMORY;
    Context *c=(Context *)self;
    init(&brush->base,&brush_vtable,brush_iids,c->base.factory,destroy_brush);
    brush->device=c->device;object_add((IUnknown *)brush->device);
    brush->color=*color;brush->opacity=properties?unit(properties->opacity):1.0f;
    brush->transform=properties?properties->transform:identity;
    *out=(ID2D1SolidColorBrush *)brush;return S_OK;
}
static void WINAPI brush_set_opacity(ID2D1Brush *self,FLOAT opacity) { ((Brush *)self)->opacity=unit(opacity); }
static FLOAT WINAPI brush_get_opacity(ID2D1Brush *self) { return ((Brush *)self)->opacity; }
static void WINAPI brush_set_transform(ID2D1Brush *self,const D2D1_MATRIX_3X2_F *m) { if(m)((Brush *)self)->transform=*m; }
static void WINAPI brush_get_transform(ID2D1Brush *self,D2D1_MATRIX_3X2_F *m) { if(m)*m=((Brush *)self)->transform; }
static void WINAPI brush_set_color(ID2D1SolidColorBrush *self,const D2D1_COLOR_F *color) { if(color)((Brush *)self)->color=*color; }
static D2D1_COLOR_F WINAPI brush_get_color(ID2D1SolidColorBrush *self) { return ((Brush *)self)->color; }

static HRESULT WINAPI bitmap_from_wic(ID2D1DeviceContext *self,IWICBitmapSource *source,
                                     const D2D1_BITMAP_PROPERTIES1 *properties,ID2D1Bitmap1 **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!source)return E_INVALIDARG;
    WICPixelFormatGUID pixel;
    UINT width=0,height=0;
    HRESULT hr=IWICBitmapSource_GetPixelFormat(source,&pixel);
    if(SUCCEEDED(hr))hr=IWICBitmapSource_GetSize(source,&width,&height);
    if(FAILED(hr))return hr;
    const UINT limit=max_bitmap_size((ID2D1RenderTarget *)self);
    if(!width || !height)return E_INVALIDARG;
    if(width>limit || height>limit || (UINT64)width*height*4>UINT32_MAX)return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    D2D1_PIXEL_FORMAT source_format;
    if(IsEqualGUID(&pixel,&GUID_WICPixelFormat32bppPBGRA))
        source_format=(D2D1_PIXEL_FORMAT){DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED};
    else if(IsEqualGUID(&pixel,&GUID_WICPixelFormat32bppPRGBA))
        source_format=(D2D1_PIXEL_FORMAT){DXGI_FORMAT_R8G8B8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED};
    else if(IsEqualGUID(&pixel,&GUID_WICPixelFormat32bppBGR))
        source_format=(D2D1_PIXEL_FORMAT){DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE};
    else return (HRESULT)D2DERR_UNSUPPORTED_PIXEL_FORMAT;
    D2D1_BITMAP_PROPERTIES1 props={.pixelFormat=source_format};
    if(properties){
        props=*properties;
        if(!props.pixelFormat.format)props.pixelFormat.format=source_format.format;
        if(!props.pixelFormat.alphaMode)props.pixelFormat.alphaMode=source_format.alphaMode;
        if(props.pixelFormat.format!=source_format.format || props.pixelFormat.alphaMode!=source_format.alphaMode)
            return (HRESULT)D2DERR_UNSUPPORTED_PIXEL_FORMAT;
    }
    UINT pitch=width*4,bytes=pitch*height;
    BYTE *pixels=alloc(bytes);if(!pixels)return E_OUTOFMEMORY;
    hr=IWICBitmapSource_CopyPixels(source,NULL,pitch,bytes,pixels);
    if(SUCCEEDED(hr))hr=create_bitmap(self,(D2D1_SIZE_U){width,height},pixels,pitch,&props,out);
    dealloc(pixels);return hr;
}
static HRESULT WINAPI base_bitmap_from_wic(ID2D1RenderTarget *self,IWICBitmapSource *source,
                                          const D2D1_BITMAP_PROPERTIES *properties,ID2D1Bitmap **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    ID2D1Bitmap1 *bitmap=NULL;
    D2D1_BITMAP_PROPERTIES1 props={0};
    if(properties){props.pixelFormat=properties->pixelFormat;props.dpiX=properties->dpiX;props.dpiY=properties->dpiY;}
    HRESULT hr=bitmap_from_wic((ID2D1DeviceContext *)self,source,properties?&props:NULL,&bitmap);
    if(SUCCEEDED(hr))*out=(ID2D1Bitmap *)bitmap;
    return hr;
}
static HRESULT WINAPI create_shared_bitmap(ID2D1RenderTarget *self,REFIID iid,void *data,
                                           const D2D1_BITMAP_PROPERTIES *properties,ID2D1Bitmap **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid || !data)return E_INVALIDARG;
    IDXGISurface *surface=NULL;
    D2D1_BITMAP_PROPERTIES1 props={0};
    if(IsEqualGUID(iid,&IID_IDXGISurface))surface=data;
    else if(IsEqualGUID(iid,&IID_ID2D1Bitmap) || IsEqualGUID(iid,&IID_ID2D1Bitmap1)){
        Bitmap *bitmap=own_bitmap(data);
        if(!bitmap || bitmap->device!=((Context *)self)->device)return D2DERR_WRONG_RESOURCE_DOMAIN;
        surface=bitmap->surface;props=bitmap->properties;
    }else return E_NOINTERFACE;
    if(properties){
        if(properties->pixelFormat.format)props.pixelFormat.format=properties->pixelFormat.format;
        if(properties->pixelFormat.alphaMode)props.pixelFormat.alphaMode=properties->pixelFormat.alphaMode;
        props.dpiX=properties->dpiX;props.dpiY=properties->dpiY;
    }
    ID2D1Bitmap1 *bitmap=NULL;
    HRESULT hr=bitmap_from_surface((ID2D1DeviceContext *)self,surface,
                                   properties || props.pixelFormat.format?&props:NULL,&bitmap);
    if(SUCCEEDED(hr))*out=(ID2D1Bitmap *)bitmap;
    return hr;
}

static void WINAPI context_transform(ID2D1RenderTarget *self,const D2D1_MATRIX_3X2_F *m) {
    Context *c=(Context *)self;
    if(!m){mark(c,E_INVALIDARG);return;}
    c->transform=*m;
}
static void WINAPI read_transform(ID2D1RenderTarget *self,D2D1_MATRIX_3X2_F *out) { if(out)*out=((Context *)self)->transform; }
static void WINAPI set_antialias(ID2D1RenderTarget *self,D2D1_ANTIALIAS_MODE mode) {
    if(mode<=D2D1_ANTIALIAS_MODE_ALIASED)((Context *)self)->antialias=mode;
    else mark((Context *)self,E_INVALIDARG);
}
static D2D1_ANTIALIAS_MODE WINAPI get_antialias(ID2D1RenderTarget *self) { return ((Context *)self)->antialias; }
static void WINAPI set_text_antialias(ID2D1RenderTarget *self,D2D1_TEXT_ANTIALIAS_MODE mode) {
    if(mode<=D2D1_TEXT_ANTIALIAS_MODE_ALIASED)((Context *)self)->text_antialias=mode;
    else mark((Context *)self,E_INVALIDARG);
}
static D2D1_TEXT_ANTIALIAS_MODE WINAPI get_text_antialias(ID2D1RenderTarget *self) { return ((Context *)self)->text_antialias; }
static void WINAPI set_text_properties(ID2D1RenderTarget *self,IDWriteRenderingParams *params) {
    Context *c=(Context *)self;
    add((IUnknown *)params);release((IUnknown *)c->text_params);c->text_params=params;
}
static void WINAPI get_text_properties(ID2D1RenderTarget *self,IDWriteRenderingParams **out) {
    if(out){*out=((Context *)self)->text_params;add((IUnknown *)*out);}
}
static void WINAPI set_tags(ID2D1RenderTarget *self,D2D1_TAG first,D2D1_TAG second) {
    Context *c=(Context *)self;c->tags[0]=first;c->tags[1]=second;
}
static void WINAPI get_tags(ID2D1RenderTarget *self,D2D1_TAG *first,D2D1_TAG *second) {
    const Context *c=(Context *)self;
    if(first)*first=c->tags[0];
    if(second)*second=c->tags[1];
}
static void WINAPI set_dpi(ID2D1RenderTarget *self,FLOAT x,FLOAT y) {
    Context *c=(Context *)self;
    if(valid_dpi(x,y)){c->dpi_x=x?x:96.0f;c->dpi_y=y?y:96.0f;}
}
static void WINAPI get_dpi(ID2D1RenderTarget *self,FLOAT *x,FLOAT *y) {
    const Context *c=(Context *)self;
    if(x)*x=c->dpi_x;
    if(y)*y=c->dpi_y;
}
static D2D1_PIXEL_FORMAT WINAPI context_pixel_format(ID2D1RenderTarget *self) {
    const Bitmap *bitmap=((Context *)self)->target;
    return bitmap?bitmap->properties.pixelFormat:(D2D1_PIXEL_FORMAT){DXGI_FORMAT_UNKNOWN,D2D1_ALPHA_MODE_UNKNOWN};
}
static D2D1_SIZE_U WINAPI context_pixels(ID2D1RenderTarget *self) {
    const Bitmap *bitmap=((Context *)self)->target;
    return bitmap?(D2D1_SIZE_U){bitmap->desc.Width,bitmap->desc.Height}:(D2D1_SIZE_U){0,0};
}
static D2D1_SIZE_F WINAPI context_size(ID2D1RenderTarget *self) {
    const Context *c=(Context *)self;
    const D2D1_SIZE_U size=context_pixels(self);
    return (D2D1_SIZE_F){size.width*(96.0f/c->dpi_x),size.height*(96.0f/c->dpi_y)};
}
static BOOL WINAPI context_supports(ID2D1RenderTarget *self,const D2D1_RENDER_TARGET_PROPERTIES *props) {
    if(!props || !valid_dpi(props->dpiX,props->dpiY) || props->type==D2D1_RENDER_TARGET_TYPE_SOFTWARE || props->usage)
        return FALSE;
    D3D_FEATURE_LEVEL level=ID3D11Device_GetFeatureLevel(((Context *)self)->device->graphics);
    return (unsigned)props->minLevel<=(unsigned)level &&
           (props->pixelFormat.format==DXGI_FORMAT_UNKNOWN || valid_pixel_format(props->pixelFormat));
}
static BOOL WINAPI context_supports_format(ID2D1DeviceContext *self,DXGI_FORMAT format) {
    if(!format_supported(format))return FALSE;
    UINT support=0;
    return SUCCEEDED(ID3D11Device_CheckFormatSupport(((Context *)self)->device->graphics,format,&support)) &&
           (support&D3D11_FORMAT_SUPPORT_RENDER_TARGET)!=0;
}
static BOOL WINAPI supported_precision(ID2D1DeviceContext *self,D2D1_BUFFER_PRECISION precision) {
    (void)self;
    return precision==D2D1_BUFFER_PRECISION_8BPC_UNORM || precision==D2D1_BUFFER_PRECISION_8BPC_UNORM_SRGB;
}
static void WINAPI set_rendering(ID2D1DeviceContext *self,const D2D1_RENDERING_CONTROLS *value) {
    if(value && (!value->bufferPrecision || supported_precision(self,value->bufferPrecision)))((Context *)self)->rendering=*value;
    else mark((Context *)self,E_INVALIDARG);
}
static void WINAPI get_rendering(ID2D1DeviceContext *self,D2D1_RENDERING_CONTROLS *value) { if(value)*value=((Context *)self)->rendering; }
static void WINAPI set_blend(ID2D1DeviceContext *self,D2D1_PRIMITIVE_BLEND blend) {
    if(blend==D2D1_PRIMITIVE_BLEND_SOURCE_OVER || blend==D2D1_PRIMITIVE_BLEND_COPY)((Context *)self)->blend=blend;
    else mark((Context *)self,D2DERR_UNSUPPORTED_OPERATION);
}
static D2D1_PRIMITIVE_BLEND WINAPI get_blend(ID2D1DeviceContext *self) { return ((Context *)self)->blend; }
static void WINAPI set_unit(ID2D1DeviceContext *self,D2D1_UNIT_MODE mode) {
    if(mode<=D2D1_UNIT_MODE_PIXELS)((Context *)self)->unit=mode;
    else mark((Context *)self,E_INVALIDARG);
}
static D2D1_UNIT_MODE WINAPI get_unit(ID2D1DeviceContext *self) { return ((Context *)self)->unit; }

static HRESULT image_bounds(Context *c,ID2D1Image *image,D2D1_RECT_F *out,BOOL world) {
    if(!out)return E_POINTER;
    *out=(D2D1_RECT_F){0};
    const Bitmap *bitmap=own_bitmap(image);
    if(!bitmap || bitmap->device!=c->device)return D2DERR_WRONG_RESOURCE_DOMAIN;
    const D2D1_SIZE_F size=c->unit==D2D1_UNIT_MODE_PIXELS?
        (D2D1_SIZE_F){bitmap->desc.Width,bitmap->desc.Height}:bitmap_size((ID2D1Bitmap *)bitmap);
    if(!world){out->right=size.width;out->bottom=size.height;return S_OK;}
    const D2D1_MATRIX_3X2_F *m=&c->transform;
    const FLOAT xs[]={m->_31,m->_31+size.width*m->_11,m->_31+size.height*m->_21,m->_31+size.width*m->_11+size.height*m->_21};
    const FLOAT ys[]={m->_32,m->_32+size.width*m->_12,m->_32+size.height*m->_22,m->_32+size.width*m->_12+size.height*m->_22};
    out->left=out->right=xs[0];out->top=out->bottom=ys[0];
    for(unsigned i=1;i<4;++i){
        if(xs[i]<out->left)out->left=xs[i];
        if(xs[i]>out->right)out->right=xs[i];
        if(ys[i]<out->top)out->top=ys[i];
        if(ys[i]>out->bottom)out->bottom=ys[i];
    }
    return S_OK;
}
static HRESULT WINAPI local_bounds(ID2D1DeviceContext *self,ID2D1Image *image,D2D1_RECT_F *out) { return image_bounds((Context *)self,image,out,FALSE); }
static HRESULT WINAPI world_bounds(ID2D1DeviceContext *self,ID2D1Image *image,D2D1_RECT_F *out) { return image_bounds((Context *)self,image,out,TRUE); }

static void WINAPI begin_draw(ID2D1RenderTarget *self) {
    Context *c=(Context *)self;
    if(c->drawing)mark(c,D2DERR_WRONG_STATE);
    else{c->drawing=TRUE;c->clip_count=0;}
}
static BOOL draw_ready(Context *c) {
    if(FAILED(c->error))return FALSE;
    if(!c->drawing){mark(c,D2DERR_WRONG_STATE);return FALSE;}
    if(!c->target || !c->view || c->target->mapped){mark(c,D2DERR_WRONG_STATE);return FALSE;}
    return TRUE;
}
static HRESULT report_draw(Context *c,D2D1_TAG *first,D2D1_TAG *second) {
    HRESULT result=c->error;
    if(SUCCEEDED(result))result=ID3D11Device_GetDeviceRemovedReason(c->device->graphics);
    if(first)*first=FAILED(c->error)?c->error_tags[0]:0;
    if(second)*second=FAILED(c->error)?c->error_tags[1]:0;
    c->error=S_OK;return result;
}
static HRESULT WINAPI end_draw(ID2D1RenderTarget *self,D2D1_TAG *first,D2D1_TAG *second) {
    Context *c=(Context *)self;
    if(!c->drawing || c->clip_count)mark(c,D2DERR_WRONG_STATE);
    if(c->drawing)ID3D11DeviceContext_Flush(c->device->immediate);
    c->drawing=FALSE;c->clip_count=0;
    return report_draw(c,first,second);
}
static HRESULT WINAPI flush_draw(ID2D1RenderTarget *self,D2D1_TAG *first,D2D1_TAG *second) {
    Context *c=(Context *)self;
    if(!c->drawing)mark(c,D2DERR_WRONG_STATE);
    else ID3D11DeviceContext_Flush(c->device->immediate);
    return report_draw(c,first,second);
}
static RECT intersect(RECT a,RECT b) {
    return (RECT){a.left>b.left?a.left:b.left,a.top>b.top?a.top:b.top,
                  a.right<b.right?a.right:b.right,a.bottom<b.bottom?a.bottom:b.bottom};
}
static LONG pixel_edge(FLOAT value,UINT extent) {
    if(value<=0)return 0;
    if(value>=extent)return extent;
    return (LONG)(value+0.5f);
}
static BOOL pixel_rect(Context *c,const D2D1_RECT_F *rect,RECT *out,BOOL require_integral) {
    if(!rect || !finite(rect->left) || !finite(rect->top) || !finite(rect->right) || !finite(rect->bottom))
        return FALSE;
    const D2D1_MATRIX_3X2_F *m=&c->transform;
    FLOAT left=0,top=0,right=0,bottom=0;
    const FLOAT x[]={rect->left,rect->right,rect->left,rect->right};
    const FLOAT y[]={rect->top,rect->top,rect->bottom,rect->bottom};
    const FLOAT sx=c->unit==D2D1_UNIT_MODE_PIXELS?1.0f:c->dpi_x/96.0f;
    const FLOAT sy=c->unit==D2D1_UNIT_MODE_PIXELS?1.0f:c->dpi_y/96.0f;
    for(unsigned i=0;i<4;++i){
        const FLOAT a=(x[i]*m->_11+y[i]*m->_21+m->_31)*sx,b=(x[i]*m->_12+y[i]*m->_22+m->_32)*sy;
        if(!finite(a) || !finite(b))return FALSE;
        if(!i || a<left)left=a;
        if(!i || a>right)right=a;
        if(!i || b<top)top=b;
        if(!i || b>bottom)bottom=b;
    }
    const UINT w=c->target->desc.Width,h=c->target->desc.Height;
    *out=(RECT){pixel_edge(left,w),pixel_edge(top,h),pixel_edge(right,w),pixel_edge(bottom,h)};
    if(require_integral && ((left>0 && left<w && left!=out->left) || (right>0 && right<w && right!=out->right) ||
                            (top>0 && top<h && top!=out->top) || (bottom>0 && bottom<h && bottom!=out->bottom)))return FALSE;
    return TRUE;
}
static void WINAPI push_clip(ID2D1RenderTarget *self,const D2D1_RECT_F *rect,D2D1_ANTIALIAS_MODE mode) {
    Context *c=(Context *)self;
    if(!draw_ready(c))return;
    RECT pixels;
    if(c->clip_count>=sizeof(c->clips)/sizeof(*c->clips)){mark(c,D2DERR_WRONG_STATE);return;}
    if(!pixel_rect(c,rect,&pixels,mode!=D2D1_ANTIALIAS_MODE_ALIASED)){mark(c,D2DERR_UNSUPPORTED_OPERATION);return;}
    if(c->clip_count)pixels=intersect(pixels,c->clips[c->clip_count-1]);
    c->clips[c->clip_count++]=pixels;
}
static void WINAPI pop_clip(ID2D1RenderTarget *self) {
    Context *c=(Context *)self;
    if(c->clip_count)--c->clip_count;
    else mark(c,D2DERR_WRONG_STATE);
}
static void clear_rect(Context *c,const D2D1_COLOR_F *color,BOOL shape,const RECT *area) {
    RECT rect={0,0,(LONG)c->target->desc.Width,(LONG)c->target->desc.Height};
    if(area)rect=intersect(rect,*area);
    if(c->clip_count)rect=intersect(rect,c->clips[c->clip_count-1]);
    if(rect.left>=rect.right || rect.top>=rect.bottom)return;
    const BOOL ignore=c->target->properties.pixelFormat.alphaMode==D2D1_ALPHA_MODE_IGNORE;
    const FLOAT alpha=unit(color->a);
    const FLOAT multiply=ignore && !shape?1.0f:alpha;
    const FLOAT channels[]={unit(color->r*multiply),unit(color->g*multiply),unit(color->b*multiply),ignore?1.0f:alpha};
    if(!rect.left && !rect.top && rect.right==(LONG)c->target->desc.Width && rect.bottom==(LONG)c->target->desc.Height)
        ID3D11DeviceContext_ClearRenderTargetView(c->device->immediate,c->view,channels);
    else if(c->device->immediate1)
        ID3D11DeviceContext1_ClearView(c->device->immediate1,(ID3D11View *)c->view,channels,&rect,1);
    else mark(c,D2DERR_UNSUPPORTED_OPERATION);
}
static void WINAPI clear_color(ID2D1RenderTarget *self,const D2D1_COLOR_F *color) {
    Context *c=(Context *)self;
    if(draw_ready(c)){
        const D2D1_COLOR_F empty={0};
        clear_rect(c,color?color:&empty,FALSE,NULL);
    }
}
static void WINAPI fill_rect(ID2D1RenderTarget *self,const D2D1_RECT_F *rect,ID2D1Brush *brush) {
    Context *c=(Context *)self;
    if(!draw_ready(c))return;
    if(!brush || ((Object *)brush)->vtable!=&brush_vtable){mark(c,D2DERR_UNSUPPORTED_OPERATION);return;}
    const Brush *solid=(Brush *)brush;
    if(solid->device!=c->device){mark(c,D2DERR_WRONG_RESOURCE_DOMAIN);return;}
    D2D1_COLOR_F color=solid->color;color.a=unit(color.a)*solid->opacity;
    if(c->blend==D2D1_PRIMITIVE_BLEND_SOURCE_OVER && color.a==0)return;
    RECT pixels;
    if((c->transform._12 || c->transform._21) && (c->transform._11 || c->transform._22)){
        mark(c,D2DERR_UNSUPPORTED_OPERATION);return;
    }
    if(!pixel_rect(c,rect,&pixels,c->antialias!=D2D1_ANTIALIAS_MODE_ALIASED) ||
       (c->blend==D2D1_PRIMITIVE_BLEND_SOURCE_OVER && color.a<1)){
        mark(c,D2DERR_UNSUPPORTED_OPERATION);return;
    }
    clear_rect(c,&color,TRUE,&pixels);
}

// Microsoft 的 COM 方法在 this 後接結構回傳位址，兩種客體 ABI 都如此。
// MinGW 的部分 Direct2D C 宣告採一般 C 結構回傳，故 vtable 明列對應的客體入口。
#define AGGREGATE_RETURN(type,iface,method) \
    static type *WINAPI method##_abi(iface *self,type *out){*out=method(self);return out;}
AGGREGATE_RETURN(D2D1_PIXEL_FORMAT,ID2D1RenderTarget,context_pixel_format)
AGGREGATE_RETURN(D2D1_SIZE_U,ID2D1RenderTarget,context_pixels)
AGGREGATE_RETURN(D2D1_SIZE_F,ID2D1RenderTarget,context_size)
AGGREGATE_RETURN(D2D1_PIXEL_FORMAT,ID2D1Bitmap,bitmap_format)
AGGREGATE_RETURN(D2D1_SIZE_U,ID2D1Bitmap,bitmap_pixels)
AGGREGATE_RETURN(D2D1_SIZE_F,ID2D1Bitmap,bitmap_size)
AGGREGATE_RETURN(D2D1_COLOR_F,ID2D1SolidColorBrush,brush_get_color)
#undef AGGREGATE_RETURN

#include "guest_d2d_device_methods.inc"
