// DirectComposition 的視覺樹、提交與表面存活期在客體維護，合成命令交給同一 D3D11／Metal 裝置。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <d3dcompiler.h>
#include <dcomp.h>
#include <float.h>
#include <new>
#include <stdint.h>

namespace {
LONG live_objects;
constexpr GUID iid_target{0xeacdd04c,0x117e,0x4e17,{0x88,0xf4,0xd1,0xb1,0x2b,0x0e,0x3d,0x89}};
constexpr GUID iid_surface{0xbb8a4953,0x2c99,0x4f5a,{0x96,0xf5,0x48,0x19,0x02,0x7f,0xa3,0xac}};
constexpr GUID iid_visual{0x4d93059d,0x097b,0x4651,{0x9a,0x60,0xf0,0xf2,0x51,0x16,0xe2,0xf3}};
constexpr GUID iid_private_visual{0xbf85844e,0x9264,0x43c0,{0xb4,0x3a,0x36,0xd9,0xd1,0x36,0x59,0x42}};
constexpr GUID iid_private_surface{0x6b482fd7,0x50b8,0x44c0,{0x96,0xfd,0x03,0xb2,0xc6,0x22,0x41,0x73}};
// 合成交換鏈與視窗的直接繫結（宿主 DXGI 交換鏈的私有資料；值為 HWND，清空即解除）。
constexpr GUID guid_window_binding{0x8f1d2c6a,0x53b7,0x4e19,{0xa4,0x0d,0x6b,0x3e,0x91,0x7c,0x25,0xd8}};
constexpr HRESULT drawing_active=static_cast<HRESULT>(0x88980801);
constexpr HRESULT surface_not_being_rendered=static_cast<HRESULT>(0x88980802);
constexpr HRESULT window_already_composed=static_cast<HRESULT>(0x88980800);
constexpr UINT max_dimension=16384, max_tree_depth=96, max_visuals=4096;

template<class T> class Reference {
    T *value_{};
public:
    Reference()=default;
    explicit Reference(T *value):value_(value){if(value_)value_->AddRef();}
    Reference(const Reference& other):Reference(other.value_){}
    ~Reference(){if(value_)value_->Release();}
    T *get() const{return value_;}
    T *operator->() const{return value_;}
    explicit operator bool() const{return value_!=nullptr;}
    Reference& operator=(const Reference& other){reset(other.value_);return *this;}
    void reset(T *value=nullptr){
        if(value)value->AddRef();
        auto *old=value_; value_=value;
        if(old)old->Release();
    }
    T **put(){reset();return &value_;}
    T *detach(){auto *value=value_;value_=nullptr;return value;}
};
template<class T,class... Args> T *make(Args&&... args) {
    void *p=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(T));
    if(!p)return nullptr;
    return new(p) T(static_cast<Args&&>(args)...);
}
struct Lifetime {
    LONG refs{1};
    Lifetime(){InterlockedIncrement(&live_objects);}
    ~Lifetime(){InterlockedDecrement(&live_objects);}
    ULONG retain(){return InterlockedIncrement(&refs);}
    // 只有尚未歸零（未進入解構）時才加一；給只握有原始指標的全域串列使用。
    bool try_retain(){
        LONG count=refs;
        while(count>0){const LONG previous=InterlockedCompareExchange(&refs,count+1,count);if(previous==count)return true;count=previous;}
        return false;
    }
    template<class T> ULONG dispose(T *self){
        const ULONG count=InterlockedDecrement(&refs);
        if(!count){self->~T();HeapFree(GetProcessHeap(),0,self);}
        return count;
    }
};
class Lock {
    CRITICAL_SECTION *lock_;
public:
    explicit Lock(CRITICAL_SECTION& lock):lock_(&lock){EnterCriticalSection(lock_);}
    ~Lock(){LeaveCriticalSection(lock_);}
};
static bool finite(float f){return f>=-FLT_MAX && f<=FLT_MAX;}
static LONG greater(LONG a,LONG b){return a>b?a:b;}
static LONG lesser(LONG a,LONG b){return a<b?a:b;}
static RECT intersection(const RECT& a,const RECT& b){
    return {greater(a.left,b.left),greater(a.top,b.top),lesser(a.right,b.right),lesser(a.bottom,b.bottom)};
}
static bool empty(const RECT& r){return r.left>=r.right || r.top>=r.bottom;}
static bool valid_dimension(UINT w,UINT h){return w && h && w<=max_dimension && h<=max_dimension;}
static bool valid_format(DXGI_FORMAT format){
    return format==DXGI_FORMAT_B8G8R8A8_UNORM || format==DXGI_FORMAT_R8G8B8A8_UNORM;
}
template<class T> HRESULT unavailable(T **out){
    if(!out)return E_POINTER;
    *out=nullptr;return E_NOTIMPL;
}
struct Matrix {
    float a{1},b{},c{},d{1},x{},y{};
    D2D_POINT_2F apply(float u,float v) const{return {u*a+v*c+x,u*b+v*d+y};}
    Matrix then(const Matrix& p) const {
        return {a*p.a+b*p.c,a*p.b+b*p.d,c*p.a+d*p.c,c*p.b+d*p.d,
                x*p.a+y*p.c+p.x,x*p.b+y*p.d+p.y};
    }
    bool valid() const{return finite(a)&&finite(b)&&finite(c)&&finite(d)&&finite(x)&&finite(y);}
    bool aligned() const{return (!b && !c) || (!a && !d);}
};
struct Vertex {float x,y,u,v,keep_alpha;};

struct Backend {
    Lifetime life;
    Reference<ID2D1Device> d2d;
    Reference<IDXGIDevice> dxgi;
    Reference<ID3D11Device> d3d;
    Reference<ID3D11DeviceContext> immediate;
    Reference<IDXGIFactory2> factory;
    Reference<ID3D11VertexShader> vs;
    Reference<ID3D11PixelShader> ps;
    Reference<ID3D11InputLayout> layout;
    Reference<ID3D11BlendState> blend;
    Reference<ID3D11RasterizerState> raster;
    Reference<ID3D11SamplerState> samplers[2];
    ULONG AddRef(){return life.retain();}
    ULONG Release(){return life.dispose(this);}

    HRESULT create_texture(UINT w,UINT h,DXGI_FORMAT format,ID3D11Texture2D **out) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=1;desc.Format=format;
        desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        return d3d->CreateTexture2D(&desc,nullptr,out);
    }

    HRESULT init_pipeline() {
        if(vs)return S_OK;
        // 頂點使用裁切空間座標；像素保留來源的預乘 alpha，或忽略位元圖的 alpha 通道。
        static constexpr char shader[]=
            "struct V {float2 p:POSITION;float2 uv:TEXCOORD0;float a:TEXCOORD1;};"
            "struct O {float4 p:SV_POSITION;float2 uv:TEXCOORD0;float a:TEXCOORD1;};"
            "O vertex(V v){O o;o.p=float4(v.p,0,1);o.uv=v.uv;o.a=v.a;return o;}"
            "Texture2D<float4> tex:register(t0);SamplerState samp:register(s0);"
            "float4 pixel(O i):SV_TARGET {float4 c=tex.Sample(samp,i.uv);c.a=lerp(1,c.a,i.a);return c;}";
        Reference<ID3DBlob> vcode,pcode;
        HRESULT hr=D3DCompile(shader,sizeof(shader)-1,"DirectComposition",nullptr,nullptr,"vertex","vs_4_0",0,0,vcode.put(),nullptr);
        if(FAILED(hr))return hr;
        hr=D3DCompile(shader,sizeof(shader)-1,"DirectComposition",nullptr,nullptr,"pixel","ps_4_0",0,0,pcode.put(),nullptr);
        if(FAILED(hr))return hr;
        const D3D11_INPUT_ELEMENT_DESC elements[]{
            {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",1,DXGI_FORMAT_R32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}
        };
        Reference<ID3D11VertexShader> vertex;
        hr=d3d->CreateVertexShader(vcode->GetBufferPointer(),vcode->GetBufferSize(),nullptr,vertex.put());
        if(SUCCEEDED(hr))hr=d3d->CreateInputLayout(elements,3,vcode->GetBufferPointer(),vcode->GetBufferSize(),layout.put());
        if(SUCCEEDED(hr))hr=d3d->CreatePixelShader(pcode->GetBufferPointer(),pcode->GetBufferSize(),nullptr,ps.put());
        D3D11_BLEND_DESC blending{};
        blending.RenderTarget[0]={TRUE,D3D11_BLEND_ONE,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD,
                                  D3D11_BLEND_ONE,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD,D3D11_COLOR_WRITE_ENABLE_ALL};
        if(SUCCEEDED(hr))hr=d3d->CreateBlendState(&blending,blend.put());
        D3D11_RASTERIZER_DESC raster_desc{};
        raster_desc.FillMode=D3D11_FILL_SOLID;raster_desc.CullMode=D3D11_CULL_NONE;
        raster_desc.DepthClipEnable=TRUE;raster_desc.ScissorEnable=TRUE;
        if(SUCCEEDED(hr))hr=d3d->CreateRasterizerState(&raster_desc,raster.put());
        D3D11_SAMPLER_DESC sampling{};
        sampling.AddressU=sampling.AddressV=sampling.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sampling.ComparisonFunc=D3D11_COMPARISON_NEVER;sampling.MaxAnisotropy=1;sampling.MaxLOD=FLT_MAX;
        for(unsigned i=0;i<2 && SUCCEEDED(hr);++i){
            sampling.Filter=i?D3D11_FILTER_MIN_MAG_MIP_LINEAR:D3D11_FILTER_MIN_MAG_MIP_POINT;
            hr=d3d->CreateSamplerState(&sampling,samplers[i].put());
        }
        if(SUCCEEDED(hr))vs=vertex;
        return hr;
    }
};

static HRESULT backend_for(IUnknown *object,Backend **out) {
    *out=nullptr;
    if(!object)return S_OK;
    Reference<IDXGIDevice> dxgi;
    Reference<ID2D1Device> d2d;
    HRESULT hr=object->QueryInterface(__uuidof(IDXGIDevice),reinterpret_cast<void **>(dxgi.put()));
    if(FAILED(hr)){
        hr=object->QueryInterface(__uuidof(ID2D1Device),reinterpret_cast<void **>(d2d.put()));
        if(FAILED(hr))return E_INVALIDARG;
        // Direct2D 1.1 透過位圖所公開的 DXGI 表面識別原裝置。
        Reference<ID2D1DeviceContext> context;
        Reference<ID2D1Bitmap1> bitmap;
        Reference<IDXGISurface> surface;
        const D2D1_BITMAP_PROPERTIES1 props{{DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED},96,96,D2D1_BITMAP_OPTIONS_TARGET,nullptr};
        hr=d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,context.put());
        if(SUCCEEDED(hr))hr=context->CreateBitmap({1,1},nullptr,0,&props,bitmap.put());
        if(SUCCEEDED(hr))hr=bitmap->GetSurface(surface.put());
        if(SUCCEEDED(hr))hr=surface->GetDevice(__uuidof(IDXGIDevice),reinterpret_cast<void **>(dxgi.put()));
        if(FAILED(hr))return hr;
    }
    Reference<ID3D11Device> device;
    hr=dxgi->QueryInterface(__uuidof(ID3D11Device),reinterpret_cast<void **>(device.put()));
    if(FAILED(hr))return hr;
    Backend *backend=make<Backend>();
    if(!backend)return E_OUTOFMEMORY;
    backend->d2d=d2d;backend->dxgi=dxgi;backend->d3d=device;
    device->GetImmediateContext(backend->immediate.put());
    Reference<IDXGIAdapter> adapter;
    hr=dxgi->GetAdapter(adapter.put());
    if(SUCCEEDED(hr))hr=adapter->GetParent(__uuidof(IDXGIFactory2),reinterpret_cast<void **>(backend->factory.put()));
    if(FAILED(hr) || !backend->immediate){backend->Release();return FAILED(hr)?hr:E_FAIL;}
    *out=backend;return S_OK;
}

class Surface;
class Visual;
class Target;
class Device final:public IDCompositionDevice,public IDCompositionDesktopDevice,public IDCompositionDevice3 {
    Lifetime life_;
public:
    CRITICAL_SECTION mutex;
    Reference<Backend> backend;
    Target *targets{};
    Surface *drawing{};
    LARGE_INTEGER last_frame{};
    explicit Device(Backend *value):backend(value){InitializeCriticalSection(&mutex);}
    ~Device(){DeleteCriticalSection(&mutex);}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void **) override;
    ULONG STDMETHODCALLTYPE AddRef() override{return life_.retain();}
    ULONG STDMETHODCALLTYPE Release() override{return life_.dispose(this);}

    HRESULT STDMETHODCALLTYPE Commit() override;
    HRESULT STDMETHODCALLTYPE WaitForCommitCompletion() override;
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DCOMPOSITION_FRAME_STATISTICS *) override;
    HRESULT STDMETHODCALLTYPE CreateTargetForHwnd(HWND,BOOL,IDCompositionTarget **) override;
    HRESULT STDMETHODCALLTYPE CreateVisual(IDCompositionVisual **) override;
    HRESULT STDMETHODCALLTYPE CreateVisual(IDCompositionVisual2 **) override;
    HRESULT STDMETHODCALLTYPE CreateSurfaceFactory(IUnknown *,IDCompositionSurfaceFactory **) override;
    HRESULT STDMETHODCALLTYPE CreateSurface(UINT,UINT,DXGI_FORMAT,DXGI_ALPHA_MODE,IDCompositionSurface **) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceState(BOOL *valid) override{
        if(!valid)return E_POINTER;
        *valid=!backend || SUCCEEDED(backend->d3d->GetDeviceRemovedReason());return S_OK;
    }
#define UNSUPPORTED_CREATE(method,type) HRESULT STDMETHODCALLTYPE method(type **out) override{return unavailable(out);}
    HRESULT STDMETHODCALLTYPE CreateVirtualSurface(UINT,UINT,DXGI_FORMAT,DXGI_ALPHA_MODE,IDCompositionVirtualSurface **out) override{return unavailable(out);}
    HRESULT STDMETHODCALLTYPE CreateSurfaceFromHandle(HANDLE,IUnknown **out) override{return unavailable(out);}
    HRESULT STDMETHODCALLTYPE CreateSurfaceFromHwnd(HWND,IUnknown **out) override{return unavailable(out);}
    UNSUPPORTED_CREATE(CreateTranslateTransform,IDCompositionTranslateTransform)
    UNSUPPORTED_CREATE(CreateScaleTransform,IDCompositionScaleTransform)
    UNSUPPORTED_CREATE(CreateRotateTransform,IDCompositionRotateTransform)
    UNSUPPORTED_CREATE(CreateSkewTransform,IDCompositionSkewTransform)
    UNSUPPORTED_CREATE(CreateMatrixTransform,IDCompositionMatrixTransform)
    HRESULT STDMETHODCALLTYPE CreateTransformGroup(IDCompositionTransform **,UINT,IDCompositionTransform **out) override{return unavailable(out);}
    UNSUPPORTED_CREATE(CreateTranslateTransform3D,IDCompositionTranslateTransform3D)
    UNSUPPORTED_CREATE(CreateScaleTransform3D,IDCompositionScaleTransform3D)
    UNSUPPORTED_CREATE(CreateRotateTransform3D,IDCompositionRotateTransform3D)
    UNSUPPORTED_CREATE(CreateMatrixTransform3D,IDCompositionMatrixTransform3D)
    HRESULT STDMETHODCALLTYPE CreateTransform3DGroup(IDCompositionTransform3D **,UINT,IDCompositionTransform3D **out) override{return unavailable(out);}
    UNSUPPORTED_CREATE(CreateEffectGroup,IDCompositionEffectGroup)
    UNSUPPORTED_CREATE(CreateRectangleClip,IDCompositionRectangleClip)
    UNSUPPORTED_CREATE(CreateAnimation,IDCompositionAnimation)
    UNSUPPORTED_CREATE(CreateGaussianBlurEffect,IDCompositionGaussianBlurEffect)
    UNSUPPORTED_CREATE(CreateBrightnessEffect,void)
    UNSUPPORTED_CREATE(CreateColorMatrixEffect,IDCompositionColorMatrixEffect)
    UNSUPPORTED_CREATE(CreateShadowEffect,void)
    UNSUPPORTED_CREATE(CreateHueRotationEffect,void)
    UNSUPPORTED_CREATE(CreateSaturationEffect,IDCompositionSaturationEffect)
    UNSUPPORTED_CREATE(CreateTurbulenceEffect,void)
    UNSUPPORTED_CREATE(CreateLinearTransferEffect,void)
    UNSUPPORTED_CREATE(CreateTableTransferEffect,IDCompositionTableTransferEffect)
    UNSUPPORTED_CREATE(CreateCompositeEffect,void)
    UNSUPPORTED_CREATE(CreateBlendEffect,void)
    UNSUPPORTED_CREATE(CreateArithmeticCompositeEffect,void)
    UNSUPPORTED_CREATE(CreateAffineTransform2DEffect,void)
#undef UNSUPPORTED_CREATE
};

class Surface final:public IDCompositionSurface {
    Lifetime life_;
    Reference<ID3D11Texture2D> update_;
    Reference<ID2D1DeviceContext> context_;
    RECT update_rect_{};
    bool suspended_{};
public:
    Reference<Device> owner;
    Reference<Backend> backend;
    Reference<ID3D11Texture2D> image;
    UINT width,height;
    DXGI_FORMAT format;
    DXGI_ALPHA_MODE alpha;
    Surface(Device *device,Backend *graphics,UINT w,UINT h,DXGI_FORMAT f,DXGI_ALPHA_MODE a)
        :owner(device),backend(graphics),width(w),height(h),format(f),alpha(a){}
    ~Surface(){
        Lock lock(owner->mutex);
        if(owner->drawing==this)owner->drawing=nullptr;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid!=IID_IUnknown && iid!=iid_surface && iid!=iid_private_surface)return E_NOINTERFACE;
        *out=static_cast<IDCompositionSurface *>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return life_.retain();}
    ULONG STDMETHODCALLTYPE Release() override{return life_.dispose(this);}
    HRESULT STDMETHODCALLTYPE BeginDraw(const RECT *rect,REFIID iid,void **out,POINT *offset) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(!offset)return E_POINTER;
        *offset={0,0};
        const bool wants_d2d=iid==__uuidof(ID2D1DeviceContext);
        if((wants_d2d && !backend->d2d) || (!wants_d2d && iid!=__uuidof(IDXGISurface)))return E_INVALIDARG;
        Lock lock(owner->mutex);
        if(update_ || owner->drawing)return drawing_active;
        RECT region=rect?*rect:RECT{0,0,static_cast<LONG>(width),static_cast<LONG>(height)};
        if(empty(region) || region.left<0 || region.top<0 || region.right>static_cast<LONG>(width) || region.bottom>static_cast<LONG>(height))
            return E_INVALIDARG;
        if(!image && (region.left || region.top || region.right!=static_cast<LONG>(width) || region.bottom!=static_cast<LONG>(height)))
            return E_INVALIDARG;

        Reference<ID3D11Texture2D> target;
        HRESULT hr=backend->create_texture(region.right-region.left,region.bottom-region.top,format,target.put());
        if(FAILED(hr))return hr;
        Reference<IDXGISurface> surface;
        hr=target->QueryInterface(__uuidof(IDXGISurface),reinterpret_cast<void **>(surface.put()));
        if(FAILED(hr))return hr;
        if(wants_d2d){
            Reference<ID2D1Bitmap1> bitmap;
            Reference<ID2D1DeviceContext> context;
            const D2D1_BITMAP_PROPERTIES1 props{
                {format,alpha==DXGI_ALPHA_MODE_IGNORE?D2D1_ALPHA_MODE_IGNORE:D2D1_ALPHA_MODE_PREMULTIPLIED},
                96,96,D2D1_BITMAP_OPTIONS_TARGET,nullptr};
            hr=backend->d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,context.put());
            if(SUCCEEDED(hr))hr=context->CreateBitmapFromDxgiSurface(surface.get(),&props,bitmap.put());
            if(FAILED(hr))return hr;
            context->SetTarget(bitmap.get());context->BeginDraw();
            context_=context;*out=context.detach();
        }else *out=surface.detach();
        update_=target;update_rect_=region;owner->drawing=this;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EndDraw() override {
        Lock lock(owner->mutex);
        if(!update_ || suspended_ || owner->drawing!=this)return surface_not_being_rendered;
        HRESULT hr=context_?context_->EndDraw(nullptr,nullptr):S_OK;
        context_.reset();
        if(SUCCEEDED(hr)){
            const auto& area=update_rect_;
            if(!area.left && !area.top && area.right==static_cast<LONG>(width) && area.bottom==static_cast<LONG>(height))image=update_;
            else backend->immediate->CopySubresourceRegion(image.get(),0,area.left,area.top,0,update_.get(),0,nullptr);
            hr=backend->d3d->GetDeviceRemovedReason();
        }
        update_.reset();owner->drawing=nullptr;return hr;
    }
    HRESULT STDMETHODCALLTYPE SuspendDraw() override {
        Lock lock(owner->mutex);
        if(owner->drawing!=this || !update_ || suspended_)return surface_not_being_rendered;
        owner->drawing=nullptr;suspended_=true;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ResumeDraw() override {
        Lock lock(owner->mutex);
        if(!update_ || !suspended_)return surface_not_being_rendered;
        if(owner->drawing)return drawing_active;
        owner->drawing=this;suspended_=false;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Scroll(const RECT *area,const RECT *clip,int dx,int dy) override {
        Lock lock(owner->mutex);
        if(update_ || !image)return surface_not_being_rendered;
        const RECT bounds{0,0,static_cast<LONG>(width),static_cast<LONG>(height)};
        RECT source=area?intersection(*area,bounds):bounds;
        RECT limit=clip?intersection(*clip,bounds):bounds;
        if(empty(source) || empty(limit) || (!dx && !dy))return S_OK;
        const int64_t left=static_cast<int64_t>(source.left)+dx, top=static_cast<int64_t>(source.top)+dy;
        const int64_t right=static_cast<int64_t>(source.right)+dx, bottom=static_cast<int64_t>(source.bottom)+dy;
        const int64_t l=left>limit.left?left:limit.left, t=top>limit.top?top:limit.top;
        const int64_t r=right<limit.right?right:limit.right, b=bottom<limit.bottom?bottom:limit.bottom;
        if(l>=r || t>=b)return S_OK;
        Reference<ID3D11Texture2D> snapshot;
        HRESULT hr=backend->create_texture(static_cast<UINT>(r-l),static_cast<UINT>(b-t),format,snapshot.put());
        if(FAILED(hr))return hr;
        const D3D11_BOX from{static_cast<UINT>(l-dx),static_cast<UINT>(t-dy),0,static_cast<UINT>(r-dx),static_cast<UINT>(b-dy),1};
        backend->immediate->CopySubresourceRegion(snapshot.get(),0,0,0,0,image.get(),0,&from);
        backend->immediate->CopySubresourceRegion(image.get(),0,static_cast<UINT>(l),static_cast<UINT>(t),0,snapshot.get(),0,nullptr);
        return backend->d3d->GetDeviceRemovedReason();
    }
};

static HRESULT create_surface(Device *device,Backend *backend,UINT w,UINT h,DXGI_FORMAT format,DXGI_ALPHA_MODE alpha,IDCompositionSurface **out){
    if(!out)return E_POINTER;
    *out=nullptr;
    if(!backend || !valid_dimension(w,h) || !valid_format(format) ||
       (alpha!=DXGI_ALPHA_MODE_PREMULTIPLIED && alpha!=DXGI_ALPHA_MODE_IGNORE))return E_INVALIDARG;
    auto *surface=make<Surface>(device,backend,w,h,format,alpha);
    if(!surface)return E_OUTOFMEMORY;
    *out=surface;return S_OK;
}

class SurfaceFactory final:public IDCompositionSurfaceFactory {
    Lifetime life_;
    Reference<Device> owner_;
    Reference<Backend> backend_;
public:
    SurfaceFactory(Device *owner,Backend *backend):owner_(owner),backend_(backend){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid!=IID_IUnknown && iid!=__uuidof(IDCompositionSurfaceFactory))return E_NOINTERFACE;
        *out=static_cast<IDCompositionSurfaceFactory *>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return life_.retain();}
    ULONG STDMETHODCALLTYPE Release() override{return life_.dispose(this);}
    HRESULT STDMETHODCALLTYPE CreateSurface(UINT w,UINT h,DXGI_FORMAT f,DXGI_ALPHA_MODE a,IDCompositionSurface **out) override {
        return create_surface(owner_.get(),backend_.get(),w,h,f,a,out);
    }
    HRESULT STDMETHODCALLTYPE CreateVirtualSurface(UINT,UINT,DXGI_FORMAT,DXGI_ALPHA_MODE,IDCompositionVirtualSurface **out) override{
        return unavailable(out);
    }
};

class Visual final:public IDCompositionVisual2 {
    Lifetime life_;
    static bool subtree_fits(const Visual *visual,unsigned depth,unsigned& visited) {
        if(depth>max_tree_depth || ++visited>max_visuals)return false;
        for(auto *child=visual->first;child;child=child->next)if(!subtree_fits(child,depth+1,visited))return false;
        return true;
    }
    void detach_child(Visual *child) {
        if(child->previous)child->previous->next=child->next;
        else first=child->next;
        if(child->next)child->next->previous=child->previous;
        else last=child->previous;
        child->parent=child->previous=child->next=nullptr;
        child->Release();
    }
public:
    Reference<Device> owner;
    Reference<Surface> content;
    Reference<IDXGISwapChain1> chain; // 內容為 CreateSwapChainForComposition 的交換鏈時使用，與 content 互斥。
    Reference<Backend> chain_backend;
    Visual *first{},*last{},*parent{},*previous{},*next{};
    Target *root{};
    Matrix transform;
    float offset_x{},offset_y{};
    D2D_RECT_F clip{};
    bool has_clip{};
    // DCompositionAttachMouseWheelToHwnd／DCompositionAttachMouseDragToHwnd：落在這個視覺子樹的滾輪／拖曳輸入改送到的視窗。
    HWND wheel_window{},drag_window{};
    DCOMPOSITION_BITMAP_INTERPOLATION_MODE interpolation=DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT;
    explicit Visual(Device *device):owner(device){}
    ~Visual();
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override{
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid!=IID_IUnknown && iid!=iid_visual && iid!=__uuidof(IDCompositionVisual2) && iid!=iid_private_visual)return E_NOINTERFACE;
        *out=static_cast<IDCompositionVisual2 *>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return life_.retain();}
    ULONG STDMETHODCALLTYPE Release() override{return life_.dispose(this);}
    static HRESULT get(IDCompositionVisual *input,Reference<Visual>& out) {
        if(!input)return E_INVALIDARG;
        IDCompositionVisual2 *view=nullptr;
        if(FAILED(input->QueryInterface(iid_private_visual,reinterpret_cast<void **>(&view))))return E_INVALIDARG;
        *out.put()=static_cast<Visual *>(view);return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOffsetX(float value) override{
        if(!finite(value))return E_INVALIDARG;
        Lock lock(owner->mutex);offset_x=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOffsetY(float value) override{
        if(!finite(value))return E_INVALIDARG;
        Lock lock(owner->mutex);offset_y=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOffsetX(IDCompositionAnimation *) override{return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE SetOffsetY(IDCompositionAnimation *) override{return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE SetTransform(const D2D_MATRIX_3X2_F& m) override{
        const Matrix value{m._11,m._12,m._21,m._22,m._31,m._32};
        if(!value.valid())return E_INVALIDARG;
        Lock lock(owner->mutex);transform=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTransform(IDCompositionTransform *value) override{
        if(value)return E_NOTIMPL;
        Lock lock(owner->mutex);transform={};return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTransformParent(IDCompositionVisual *value) override{return value?E_NOTIMPL:S_OK;}
    HRESULT STDMETHODCALLTYPE SetEffect(IDCompositionEffect *value) override{return value?E_NOTIMPL:S_OK;}
    HRESULT STDMETHODCALLTYPE SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE mode) override{
        if(mode!=DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT && mode!=DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR &&
           mode!=DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR)return E_INVALIDARG;
        Lock lock(owner->mutex);interpolation=mode;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetBorderMode(DCOMPOSITION_BORDER_MODE mode) override{
        return mode==DCOMPOSITION_BORDER_MODE_HARD || mode==DCOMPOSITION_BORDER_MODE_INHERIT?S_OK:E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetClip(const D2D_RECT_F& r) override{
        if(!finite(r.left) || !finite(r.top) || !finite(r.right) || !finite(r.bottom) || r.left>r.right || r.top>r.bottom)
            return E_INVALIDARG;
        Lock lock(owner->mutex);clip=r;has_clip=true;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetClip(IDCompositionClip *value) override{
        if(value)return E_NOTIMPL;
        Lock lock(owner->mutex);has_clip=false;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetContent(IUnknown *value) override{
        Lock lock(owner->mutex);
        if(!value){content.reset();chain.reset();chain_backend.reset();return S_OK;}
        IDCompositionSurface *surface=nullptr;
        if(SUCCEEDED(value->QueryInterface(iid_private_surface,reinterpret_cast<void **>(&surface)))){
            Reference<Surface> replacement;
            *replacement.put()=static_cast<Surface *>(surface);
            if(replacement->owner.get()!=owner.get())return E_INVALIDARG;
            chain.reset();chain_backend.reset();
            content=replacement;return S_OK;
        }
        Reference<IDXGISwapChain1> swap;
        if(FAILED(value->QueryInterface(__uuidof(IDXGISwapChain1),reinterpret_cast<void **>(swap.put()))))return E_NOINTERFACE;
        Reference<ID3D11Device> device;
        Reference<Backend> graphics;
        HRESULT hr=swap->GetDevice(__uuidof(ID3D11Device),reinterpret_cast<void **>(device.put()));
        if(SUCCEEDED(hr))hr=backend_for(device.get(),graphics.put());
        if(FAILED(hr) || !graphics)return E_INVALIDARG;
        content.reset();chain=swap;chain_backend=graphics;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddVisual(IDCompositionVisual *value,BOOL above,IDCompositionVisual *reference) override{
        Reference<Visual> child,relative;
        if(FAILED(get(value,child)) || (reference && FAILED(get(reference,relative))))return E_INVALIDARG;
        Lock lock(owner->mutex);
        if(child->owner.get()!=owner.get() || child->parent || child->root || (relative && relative->parent!=this))
            return E_INVALIDARG;
        unsigned depth=1,visited=0;
        for(auto *ancestor=this;ancestor;ancestor=ancestor->parent){
            if(ancestor==child.get())return E_INVALIDARG;
            ++depth;
        }
        if(!subtree_fits(child.get(),depth,visited))return E_OUTOFMEMORY;
        Visual *after=above?(relative?relative->next:nullptr):(relative?relative.get():first);
        child->next=after;child->previous=after?after->previous:last;
        if(child->previous)child->previous->next=child.get();
        else first=child.get();
        if(after)after->previous=child.get();
        else last=child.get();
        child->AddRef();child->parent=this;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RemoveVisual(IDCompositionVisual *value) override{
        Reference<Visual> child;
        if(FAILED(get(value,child)))return E_INVALIDARG;
        Lock lock(owner->mutex);
        if(child->parent!=this)return E_INVALIDARG;
        detach_child(child.get());return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RemoveAllVisuals() override{
        Lock lock(owner->mutex);
        while(first)detach_child(first);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetCompositeMode(DCOMPOSITION_COMPOSITE_MODE mode) override{
        return mode==DCOMPOSITION_COMPOSITE_MODE_SOURCE_OVER || mode==DCOMPOSITION_COMPOSITE_MODE_INHERIT?S_OK:E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetOpacityMode(DCOMPOSITION_OPACITY_MODE mode) override{
        return mode==DCOMPOSITION_OPACITY_MODE_LAYER || mode==DCOMPOSITION_OPACITY_MODE_INHERIT?S_OK:E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetBackFaceVisibility(DCOMPOSITION_BACKFACE_VISIBILITY value) override{
        return value==DCOMPOSITION_BACKFACE_VISIBILITY_VISIBLE || value==DCOMPOSITION_BACKFACE_VISIBILITY_INHERIT?S_OK:E_NOTIMPL;
    }
};

struct DrawState {
    Backend *backend;
    ID3D11DeviceContext *context;
    UINT width,height,visited{};
};
static RECT transformed_clip(const D2D_RECT_F& clip,const Matrix& transform,const RECT& current){
    const auto first=transform.apply(clip.left,clip.top), second=transform.apply(clip.right,clip.bottom);
    const auto coordinate=[](float x,LONG low,LONG high){
        if(x<=low)return low;
        if(x>=high)return high;
        return static_cast<LONG>(x+0.5f);
    };
    const auto l=first.x<second.x?first.x:second.x,r=first.x>second.x?first.x:second.x;
    const auto t=first.y<second.y?first.y:second.y,b=first.y>second.y?first.y:second.y;
    return {coordinate(l,current.left,current.right),coordinate(t,current.top,current.bottom),
            coordinate(r,current.left,current.right),coordinate(b,current.top,current.bottom)};
}

static HRESULT draw_image(DrawState& draw,ID3D11Texture2D *image,Backend *owner,UINT image_width,UINT image_height,bool ignore_alpha,
                          const Matrix& transform,const RECT& clip,bool linear,float umax=1,float vmax=1) {
    if(!image)return S_OK;
    if(owner->d3d.get()!=draw.backend->d3d.get())return DXGI_ERROR_INVALID_CALL;
    Vertex quad[6];
    static constexpr float coordinates[6][2]={{0,0},{0,1},{1,0},{1,0},{0,1},{1,1}};
    for(unsigned i=0;i<6;++i){
        const float u=coordinates[i][0],v=coordinates[i][1];
        const auto p=transform.apply(u*image_width,v*image_height);
        if(!finite(p.x) || !finite(p.y))return E_INVALIDARG;
        quad[i]={2.0f*(p.x/draw.width)-1.0f,1.0f-2.0f*(p.y/draw.height),u*umax,v*vmax,
                 ignore_alpha?0.0f:1.0f};
    }
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=sizeof(quad);desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    const D3D11_SUBRESOURCE_DATA vertices{quad,0,0};
    Reference<ID3D11Buffer> buffer;
    HRESULT hr=draw.backend->d3d->CreateBuffer(&desc,&vertices,buffer.put());
    if(FAILED(hr))return hr;
    Reference<ID3D11ShaderResourceView> source;
    hr=draw.backend->d3d->CreateShaderResourceView(image,nullptr,source.put());
    if(FAILED(hr))return hr;
    auto *ctx=draw.context;
    const UINT stride=sizeof(Vertex),offset=0;
    ID3D11Buffer *binding=buffer.get();
    ID3D11ShaderResourceView *view=source.get();
    ID3D11SamplerState *sampling=draw.backend->samplers[linear?1:0].get();
    ctx->IASetVertexBuffers(0,1,&binding,&stride,&offset);
    ctx->PSSetShaderResources(0,1,&view);
    ctx->PSSetSamplers(0,1,&sampling);
    ctx->RSSetScissorRects(1,&clip);
    ctx->Draw(6,0);
    return S_OK;
}
static HRESULT draw_surface(DrawState& draw,const Surface& surface,const Matrix& transform,const RECT& clip,bool linear) {
    return draw_image(draw,surface.image.get(),surface.backend.get(),surface.width,surface.height,
                      surface.alpha==DXGI_ALPHA_MODE_IGNORE,transform,clip,linear);
}
// 交換鏈內容：取目前的後方緩衝（宿主在 Present 後仍保留最新畫面於 0 號緩衝）。
// 來源矩形位於背面緩衝的左上角。先套用交換鏈自己的變換，再套用視覺樹的變換。
static HRESULT chain_source(IDXGISwapChain1 *chain,UINT& width,UINT& height,Matrix& local) {
    Reference<IDXGISwapChain2> extended;
    HRESULT hr=chain->QueryInterface(__uuidof(IDXGISwapChain2),reinterpret_cast<void **>(extended.put()));
    if(hr==E_NOINTERFACE)return S_OK;
    if(FAILED(hr))return hr;
    DXGI_MATRIX_3X2_F m{};
    hr=extended->GetMatrixTransform(&m);
    if(hr==DXGI_ERROR_INVALID_CALL)return S_OK;
    if(FAILED(hr))return hr;
    local={m._11,m._12,m._21,m._22,m._31,m._32};
    return extended->GetSourceSize(&width,&height);
}
static HRESULT draw_chain(DrawState& draw,IDXGISwapChain1 *chain,Backend *owner,const Matrix& transform,const RECT& clip,bool linear) {
    DXGI_SWAP_CHAIN_DESC1 desc{};
    HRESULT hr=chain->GetDesc1(&desc);
    if(FAILED(hr))return hr;
    Reference<ID3D11Texture2D> image;
    hr=chain->GetBuffer(0,__uuidof(ID3D11Texture2D),reinterpret_cast<void **>(image.put()));
    if(FAILED(hr))return hr;
    UINT w=desc.Width,h=desc.Height;
    Matrix local;
    hr=chain_source(chain,w,h,local);
    if(FAILED(hr))return hr;
    if(!w || !h || w>desc.Width || h>desc.Height)return E_INVALIDARG;
    return draw_image(draw,image.get(),owner,w,h,desc.AlphaMode==DXGI_ALPHA_MODE_IGNORE,local.then(transform),clip,linear,
                      float(w)/desc.Width,float(h)/desc.Height);
}

static HRESULT draw_tree(DrawState& draw,const Visual& visual,const Matrix& parent,RECT clip,bool inherited_linear,unsigned depth) {
    if(depth>max_tree_depth || ++draw.visited>max_visuals)return E_OUTOFMEMORY;
    const Matrix offset{1,0,0,1,visual.offset_x,visual.offset_y};
    const Matrix world=visual.transform.then(offset).then(parent);
    if(!world.valid())return E_INVALIDARG;
    if(visual.has_clip){
        if(!world.aligned())return E_NOTIMPL;
        const auto a=world.apply(visual.clip.left,visual.clip.top),b=world.apply(visual.clip.right,visual.clip.bottom);
        if(!finite(a.x)||!finite(a.y)||!finite(b.x)||!finite(b.y))return E_INVALIDARG;
        clip=transformed_clip(visual.clip,world,clip);
    }
    if(empty(clip))return S_OK;
    const bool linear=visual.interpolation==DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT?
        inherited_linear:visual.interpolation==DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR;
    if(visual.content){
        const HRESULT hr=draw_surface(draw,*visual.content.get(),world,clip,linear);
        if(FAILED(hr))return hr;
    }
    if(visual.chain){
        const HRESULT hr=draw_chain(draw,visual.chain.get(),visual.chain_backend.get(),world,clip,linear);
        if(FAILED(hr))return hr;
    }
    for(auto *child=visual.first;child;child=child->next){
        const HRESULT hr=draw_tree(draw,*child,world,clip,linear,depth+1);
        if(FAILED(hr))return hr;
    }
    return S_OK;
}

static HRESULT select_backend(const Visual& visual,Backend **out,unsigned depth,unsigned& count) {
    if(depth>max_tree_depth || ++count>max_visuals)return E_OUTOFMEMORY;
    if(visual.content && visual.content->image){
        auto *backend=visual.content->backend.get();
        if(*out && (*out)->d3d.get()!=backend->d3d.get())return DXGI_ERROR_INVALID_CALL;
        if(!*out)*out=backend;
    }
    if(visual.chain){
        auto *backend=visual.chain_backend.get();
        if(*out && (*out)->d3d.get()!=backend->d3d.get())return DXGI_ERROR_INVALID_CALL;
        if(!*out)*out=backend;
    }
    for(auto *child=visual.first;child;child=child->next){
        const HRESULT hr=select_backend(*child,out,depth+1,count);
        if(FAILED(hr))return hr;
    }
    return S_OK;
}

// 整棵樹只有一個內容、它是交換鏈、未經變換且未被裁切時，交換鏈可直接繫結到視窗：之後每次 Present 即時顯示，
// 不必等下一次 Commit 重新合成。
struct DirectScan {IDXGISwapChain1 *chain{};unsigned contents{};bool exact{true};};
static void scan_direct(DirectScan& scan,const Visual& visual,const Matrix& parent,RECT clip,const RECT& full,unsigned depth) {
    if(depth>max_tree_depth){scan.exact=false;return;}
    const Matrix offset{1,0,0,1,visual.offset_x,visual.offset_y};
    const Matrix world=visual.transform.then(offset).then(parent);
    if(!world.valid()){scan.exact=false;return;}
    if(visual.has_clip){
        if(!world.aligned()){scan.exact=false;return;}
        clip=transformed_clip(visual.clip,world,clip);
    }
    if(visual.content && visual.content->image)++scan.contents;
    if(visual.chain){
        ++scan.contents;scan.chain=visual.chain.get();
        if(world.a!=1 || world.b!=0 || world.c!=0 || world.d!=1 || world.x!=0 || world.y!=0 ||
           clip.left!=full.left || clip.top!=full.top || clip.right!=full.right || clip.bottom!=full.bottom)scan.exact=false;
    }
    for(auto *child=visual.first;child;child=child->next)scan_direct(scan,*child,world,clip,full,depth+1);
}

SRWLOCK target_lock=SRWLOCK_INIT;
Target *all_targets;
LONG attached_visuals; // 附加了滾輪或拖曳視窗的視覺數；為 0 時勾點直接放行
// 曾要求輸入轉送（不清除，勾點也不卸除）。附加時先設定再掃描既有目標；建立目標時在插入清單之後讀取：
// 新目標不論插在掃描之前或之後，至少一方會替它的執行緒安裝勾點。
LONG input_wanted;
static HRESULT hook_window_thread(HWND window);
class Target final:public IDCompositionTarget {
    Lifetime life_;
    Reference<Backend> renderer_;
    Reference<IDXGISwapChain1> swap_;
    Reference<IDXGISwapChain1> direct_; // 直接繫結到視窗的內容交換鏈；此時不建立自己的合成交換鏈。
    Reference<ID3D11Query> fence_;
    UINT width_{},height_{};
    bool prepared_{},pending_{};
public:
    Reference<Device> owner;
    Reference<Visual> root;
    Target *next{},*all_next{};
    HWND window;
    BOOL topmost;
    Target(Device *owner,HWND window,BOOL topmost):owner(owner),window(window),topmost(topmost){}
    bool acquire(){return life_.try_retain();}
    ~Target(){
        Lock lock(owner->mutex);
        if(direct_)direct_->SetPrivateData(guid_window_binding,0,nullptr);
        if(root)root->root=nullptr;
        for(auto **at=&owner->targets;*at;at=&(*at)->next)if(*at==this){*at=next;break;}
        AcquireSRWLockExclusive(&target_lock);
        for(auto **at=&all_targets;*at;at=&(*at)->all_next)if(*at==this){*at=all_next;break;}
        ReleaseSRWLockExclusive(&target_lock);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override{
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid!=IID_IUnknown && iid!=iid_target)return E_NOINTERFACE;
        *out=static_cast<IDCompositionTarget *>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return life_.retain();}
    ULONG STDMETHODCALLTYPE Release() override{return life_.dispose(this);}
    HRESULT STDMETHODCALLTYPE SetRoot(IDCompositionVisual *value) override{
        Reference<Visual> replacement;
        if(value && FAILED(Visual::get(value,replacement)))return E_INVALIDARG;
        Lock lock(owner->mutex);
        if(replacement && (replacement->owner.get()!=owner.get() || replacement->parent ||
                           (replacement->root && replacement->root!=this)))return E_INVALIDARG;
        if(root)root->root=nullptr;
        root=replacement;
        if(root)root->root=this;
        return S_OK;
    }

    HRESULT wait() {
        if(!pending_)return S_OK;
        HRESULT hr;
        const ULONGLONG start=GetTickCount64();
        while((hr=renderer_->immediate->GetData(fence_.get(),nullptr,0,0))==S_FALSE){
            if(GetTickCount64()-start>=5000)return DXGI_ERROR_DEVICE_HUNG;
            Sleep(1);
        }
        pending_=false;
        return hr;
    }
    HRESULT prepare() {
        prepared_=false;
        RECT client{};
        if(!GetClientRect(window,&client))return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        const UINT w=static_cast<UINT>(client.right-client.left),h=static_cast<UINT>(client.bottom-client.top);
        if(!w || !h)return S_OK;
        if(!valid_dimension(w,h))return E_INVALIDARG;
        IDXGISwapChain1 *candidate=nullptr;
        if(root){
            DirectScan scan;
            const RECT full{0,0,static_cast<LONG>(w),static_cast<LONG>(h)};
            scan_direct(scan,*root.get(),{},full,full,1);
            DXGI_SWAP_CHAIN_DESC1 desc{};
            if(scan.exact && scan.contents==1 && scan.chain && SUCCEEDED(scan.chain->GetDesc1(&desc)) &&
               desc.Width==w && desc.Height==h){
                UINT sw=w,sh=h;
                Matrix local;
                if(SUCCEEDED(chain_source(scan.chain,sw,sh,local)) && sw==w && sh==h &&
                   local.a==1 && local.d==1 && !local.x && !local.y && !local.b && !local.c)candidate=scan.chain;
            }
        }
        if(direct_.get()!=candidate){
            if(direct_){direct_->SetPrivateData(guid_window_binding,0,nullptr);direct_.reset();}
            if(candidate){
                const HRESULT waited=wait();
                if(FAILED(waited))return waited;
                fence_.reset();swap_.reset();renderer_.reset();
                if(SUCCEEDED(candidate->SetPrivateData(guid_window_binding,sizeof(window),&window))){
                    direct_.reset(candidate);
                    candidate->Present(0,0); // 繫結前已呈現的畫面立即顯示。
                }
            }
        }
        if(direct_)return S_OK;
        Backend *backend=owner->backend.get();
        unsigned visited=0;
        if(root){
            const HRESULT hr=select_backend(*root.get(),&backend,1,visited);
            if(FAILED(hr))return hr;
        }
        if(!backend)backend=renderer_.get();
        if(!backend)return S_OK;
        HRESULT hr=wait();
        if(FAILED(hr))return hr;
        if(renderer_ && renderer_->d3d.get()!=backend->d3d.get()){
            fence_.reset();swap_.reset();renderer_.reset();
        }
        if(!swap_){
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width=w;desc.Height=h;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount=2;desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            hr=backend->factory->CreateSwapChainForHwnd(backend->d3d.get(),window,&desc,nullptr,nullptr,swap_.put());
            if(FAILED(hr))return hr;
            renderer_.reset(backend);width_=w;height_=h;
        }else if(w!=width_ || h!=height_){
            hr=swap_->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,0);
            if(FAILED(hr))return hr;
            width_=w;height_=h;
        }
        backend=renderer_.get();
        if(root){
            hr=backend->init_pipeline();
            if(FAILED(hr))return hr;
        }
        if(!fence_){
            const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};
            hr=backend->d3d->CreateQuery(&query,fence_.put());
            if(FAILED(hr))return hr;
        }
        Reference<ID3D11Texture2D> pixel_store;
        Reference<ID3D11RenderTargetView> target;
        hr=swap_->GetBuffer(0,__uuidof(ID3D11Texture2D),reinterpret_cast<void **>(pixel_store.put()));
        if(SUCCEEDED(hr))hr=backend->d3d->CreateRenderTargetView(pixel_store.get(),nullptr,target.put());
        if(FAILED(hr))return hr;
        Reference<ID3D11DeviceContext> deferred;
        hr=backend->d3d->CreateDeferredContext(0,deferred.put());
        if(FAILED(hr))return hr;
        auto *view=target.get();
        static constexpr float transparent[4]{};
        deferred->ClearRenderTargetView(view,transparent);
        if(root){
            const D3D11_VIEWPORT viewport{0,0,static_cast<float>(w),static_cast<float>(h),0,1};
            deferred->OMSetRenderTargets(1,&view,nullptr);
            deferred->OMSetBlendState(backend->blend.get(),nullptr,UINT32_MAX);
            deferred->RSSetState(backend->raster.get());
            deferred->RSSetViewports(1,&viewport);
            deferred->IASetInputLayout(backend->layout.get());
            deferred->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            deferred->VSSetShader(backend->vs.get(),nullptr,0);
            deferred->PSSetShader(backend->ps.get(),nullptr,0);
            DrawState state{backend,deferred.get(),w,h};
            hr=draw_tree(state,*root.get(),{},RECT{0,0,static_cast<LONG>(w),static_cast<LONG>(h)},true,1);
            if(FAILED(hr))return hr;
        }
        Reference<ID3D11CommandList> commands;
        hr=deferred->FinishCommandList(FALSE,commands.put());
        if(FAILED(hr))return hr;
        backend->immediate->ExecuteCommandList(commands.get(),TRUE);
        prepared_=true;
        return backend->d3d->GetDeviceRemovedReason();
    }
    HRESULT publish() {
        if(!prepared_)return S_FALSE;
        prepared_=false;
        HRESULT hr=swap_->Present(0,0);
        if(SUCCEEDED(hr)){
            renderer_->immediate->End(fence_.get());
            renderer_->immediate->Flush();
            pending_=true;
        }
        return hr;
    }
};

HRESULT Device::QueryInterface(REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=nullptr;
    if(iid==IID_IUnknown || iid==__uuidof(IDCompositionDevice))*out=static_cast<IDCompositionDevice *>(this);
    else if(iid==__uuidof(IDCompositionDesktopDevice))*out=static_cast<IDCompositionDesktopDevice *>(this);
    else if(iid==__uuidof(IDCompositionDevice3))*out=static_cast<IDCompositionDevice3 *>(this);
    else if(iid==__uuidof(IDCompositionDevice2))*out=static_cast<IDCompositionDevice2 *>(static_cast<IDCompositionDevice3 *>(this));
    else return E_NOINTERFACE;
    AddRef();return S_OK;
}
HRESULT Device::Commit(){
    Lock lock(mutex);
    for(auto *target=targets;target;target=target->next){
        const HRESULT hr=target->prepare();
        if(FAILED(hr))return hr;
    }
    for(auto *target=targets;target;target=target->next){
        const HRESULT hr=target->publish();
        if(FAILED(hr))return hr;
        if(hr==S_OK)QueryPerformanceCounter(&last_frame);
    }
    return S_OK;
}
HRESULT Device::WaitForCommitCompletion(){
    Lock lock(mutex);
    for(auto *target=targets;target;target=target->next){
        const HRESULT hr=target->wait();
        if(FAILED(hr))return hr;
    }
    return S_OK;
}
HRESULT Device::GetFrameStatistics(DCOMPOSITION_FRAME_STATISTICS *out){
    if(!out)return E_POINTER;
    Lock lock(mutex);
    *out={};
    out->lastFrameTime=last_frame;
    QueryPerformanceCounter(&out->currentTime);
    QueryPerformanceFrequency(&out->timeFrequency);
    DEVMODEW display{};
    display.dmSize=sizeof(display);
    const DWORD refresh=EnumDisplaySettingsW(nullptr,ENUM_CURRENT_SETTINGS,&display)?display.dmDisplayFrequency:0;
    out->currentCompositionRate={refresh>1?refresh:60,1};
    const auto interval=out->timeFrequency.QuadPart/out->currentCompositionRate.Numerator;
    if(interval>0 && last_frame.QuadPart<=out->currentTime.QuadPart)
        out->nextEstimatedFrameTime.QuadPart=out->currentTime.QuadPart+
            (interval-(out->currentTime.QuadPart-last_frame.QuadPart)%interval);
    return S_OK;
}
HRESULT Device::CreateTargetForHwnd(HWND hwnd,BOOL top,IDCompositionTarget **out){
    if(!out)return E_POINTER;
    *out=nullptr;
    DWORD pid=0;
    if(!hwnd || !GetWindowThreadProcessId(hwnd,&pid))return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
    if(pid!=GetCurrentProcessId())return E_ACCESSDENIED;
    Lock lock(mutex);
    auto *target=make<Target>(this,hwnd,top!=FALSE);
    if(!target)return E_OUTOFMEMORY;
    AcquireSRWLockExclusive(&target_lock);
    for(auto *other=all_targets;other;other=other->all_next){
        if(other->window!=hwnd)continue;
        const HRESULT hr=other->topmost==target->topmost?window_already_composed:E_NOTIMPL;
        ReleaseSRWLockExclusive(&target_lock);
        target->Release();return hr;
    }
    target->all_next=all_targets;all_targets=target;
    ReleaseSRWLockExclusive(&target_lock);
    target->next=targets;targets=target;*out=target;
    // 曾要求輸入轉送時，新目標視窗的執行緒也要攔截（失敗不影響合成）。
    if(InterlockedCompareExchange(&input_wanted,0,0))(void)hook_window_thread(hwnd);
    return S_OK;
}
HRESULT Device::CreateVisual(IDCompositionVisual **out){
    if(!out)return E_POINTER;
    *out=nullptr;
    IDCompositionVisual2 *visual=nullptr;
    const HRESULT hr=CreateVisual(&visual);
    if(SUCCEEDED(hr))*out=visual;
    return hr;
}
HRESULT Device::CreateVisual(IDCompositionVisual2 **out){
    if(!out)return E_POINTER;
    *out=make<Visual>(this);
    return *out?S_OK:E_OUTOFMEMORY;
}
HRESULT Device::CreateSurfaceFactory(IUnknown *drawing_device,IDCompositionSurfaceFactory **out){
    if(!out)return E_POINTER;
    *out=nullptr;
    if(!drawing_device)return E_INVALIDARG;
    Reference<Backend> graphics;
    const HRESULT hr=backend_for(drawing_device,graphics.put());
    if(FAILED(hr))return hr;
    *out=make<SurfaceFactory>(this,graphics.get());
    return *out?S_OK:E_OUTOFMEMORY;
}
HRESULT Device::CreateSurface(UINT w,UINT h,DXGI_FORMAT f,DXGI_ALPHA_MODE a,IDCompositionSurface **out){
    return create_surface(this,backend.get(),w,h,f,a,out);
}
static HRESULT create_device(IUnknown *rendering_device,REFIID iid,void **out,bool require_device){
    if(!out)return E_POINTER;
    *out=nullptr;
    if(require_device && !rendering_device)return E_INVALIDARG;
    Reference<Backend> backend;
    HRESULT hr=backend_for(rendering_device,backend.put());
    if(FAILED(hr))return hr;
    auto *device=make<Device>(backend.get());
    if(!device)return E_OUTOFMEMORY;
    hr=device->QueryInterface(iid,out);
    device->Release();return hr;
}
// ---- 輸入轉送 ----
// 合成目標視窗收到的滑鼠滾輪（WM_MOUSEWHEEL／WM_MOUSEHWHEEL）與左鍵拖曳（按下到放開之間的 WM_LBUTTONDOWN／WM_MOUSEMOVE／WM_LBUTTONUP），
// 依目前的視覺樹命中測試：最上層命中的內容（後加入的子視覺在上、子視覺在父內容之上）往上找最近一個附加了視窗的視覺，訊息改送到該視窗，
// 用戶端座標依 MapWindowPoints 換算。以 WH_GETMESSAGE 勾點攔截，勾點裝在目標視窗所屬的執行緒（附加時對既有目標安裝，之後建立的目標於建立時安裝）。
// 勾點不卸除，所以安裝時把本模組釘住，避免 FreeLibrary 後勾點指向已卸載的程式碼。
Visual::~Visual(){
    Lock lock(owner->mutex);
    if(wheel_window)InterlockedDecrement(&attached_visuals);
    if(drag_window)InterlockedDecrement(&attached_visuals);
    while(first)detach_child(first);
}
static bool content_bounds(const Visual& visual,const Matrix& world,RECT& out){
    UINT w=0,h=0;
    if(visual.content){w=visual.content->width;h=visual.content->height;}
    else if(visual.chain){DXGI_SWAP_CHAIN_DESC1 desc{};if(FAILED(visual.chain->GetDesc1(&desc)))return false;w=desc.Width;h=desc.Height;}
    else return false;
    const D2D_POINT_2F corners[4]{world.apply(0,0),world.apply(static_cast<float>(w),0),world.apply(0,static_cast<float>(h)),world.apply(static_cast<float>(w),static_cast<float>(h))};
    float l=corners[0].x,r=l,t=corners[0].y,b=t;
    for(const auto& p:corners){if(!finite(p.x)||!finite(p.y))return false;l=p.x<l?p.x:l;r=p.x>r?p.x:r;t=p.y<t?p.y:t;b=p.y>b?p.y:b;}
    out={static_cast<LONG>(l),static_cast<LONG>(t),static_cast<LONG>(r+0.999f),static_cast<LONG>(b+0.999f)};
    return true;
}
// 回傳最上層命中的視覺（沒有命中回 nullptr）。
static const Visual *hit_tree(const Visual& visual,const Matrix& parent,RECT clip,POINT point,unsigned depth){
    if(depth>max_tree_depth)return nullptr;
    const Matrix offset{1,0,0,1,visual.offset_x,visual.offset_y};
    const Matrix world=visual.transform.then(offset).then(parent);
    if(!world.valid())return nullptr;
    if(visual.has_clip && world.aligned())clip=transformed_clip(visual.clip,world,clip);
    if(empty(clip) || point.x<clip.left || point.x>=clip.right || point.y<clip.top || point.y>=clip.bottom)return nullptr;
    for(auto *child=visual.last;child;child=child->previous)if(const auto *hit=hit_tree(*child,world,clip,point,depth+1))return hit;
    RECT bounds{};
    if(content_bounds(visual,world,bounds) && point.x>=bounds.left && point.x<bounds.right && point.y>=bounds.top && point.y<bounds.bottom)return &visual;
    return nullptr;
}
// 目標視窗內用戶端座標 point 的附加視窗（wheel＝true 取滾輪，否則取拖曳）。
// 鎖定順序與 CreateTargetForHwnd 相同（裝置鎖在 target_lock 之前）：先在 target_lock 下取得目標的參考，放開後才鎖裝置。
static HWND attached_window(HWND window,POINT point,bool wheel){
    Target *target=nullptr;
    AcquireSRWLockShared(&target_lock);
    for(auto *at=all_targets;at;at=at->all_next)if(at->window==window){if(at->acquire())target=at;break;}
    ReleaseSRWLockShared(&target_lock);
    if(!target)return nullptr;
    HWND found=nullptr;
    RECT client{};
    if(GetClientRect(window,&client)){
        Lock lock(target->owner->mutex);
        if(target->root)for(const Visual *hit=hit_tree(*target->root.get(),{},client,point,1);hit && !found;hit=hit->parent){
            const HWND candidate=wheel?hit->wheel_window:hit->drag_window;
            if(candidate)found=candidate;
        }
    }
    target->Release();
    return found && IsWindow(found)?found:nullptr;
}
static void move_client_point(MSG& msg,HWND to){
    POINT p{static_cast<SHORT>(LOWORD(msg.lParam)),static_cast<SHORT>(HIWORD(msg.lParam))};
    MapWindowPoints(msg.hwnd,to,&p,1);
    msg.lParam=MAKELPARAM(static_cast<WORD>(p.x),static_cast<WORD>(p.y));
    msg.hwnd=to;
}
// 每個目標視窗執行緒一個勾點與拖曳狀態。執行緒識別碼可能重用，所以另記建立時間；已結束執行緒的節點重複使用。
// 拖曳狀態只由該執行緒的勾點讀寫；其他欄位在 input_lock 下由安裝端寫入。
struct InputThread {
    InputThread *next;
    DWORD thread;
    HANDLE handle; // 持有執行緒控制代碼：執行緒識別碼在控制代碼關閉前不會被重用
    HHOOK hook;
    HWND source,destination;
};
SRWLOCK input_lock=SRWLOCK_INIT;
InputThread *input_threads;
static bool live_thread(const InputThread& node){return node.handle && WaitForSingleObject(node.handle,0)==WAIT_TIMEOUT;}
static InputThread *current_input(){
    const DWORD self=GetCurrentThreadId();
    InputThread *found=nullptr;
    AcquireSRWLockShared(&input_lock);
    for(auto *at=input_threads;at && !found;at=at->next)if(at->thread==self && at->hook)found=at;
    ReleaseSRWLockShared(&input_lock);
    return found;
}
LRESULT CALLBACK input_hook(int code,WPARAM removal,LPARAM data){
    if(code==HC_ACTION && removal==PM_REMOVE && data && InterlockedCompareExchange(&attached_visuals,0,0)){
        auto& msg=*reinterpret_cast<MSG *>(data);
        InputThread *state=current_input();
        if(msg.message==WM_MOUSEWHEEL || msg.message==WM_MOUSEHWHEEL){
            POINT p{static_cast<SHORT>(LOWORD(msg.lParam)),static_cast<SHORT>(HIWORD(msg.lParam))}; // 螢幕座標
            if(ScreenToClient(msg.hwnd,&p))if(const HWND to=attached_window(msg.hwnd,p,true))msg.hwnd=to;
        }else if(msg.message==WM_LBUTTONDOWN || msg.message==WM_LBUTTONDBLCLK){
            // 每次按下重新決定拖曳；沒命中附加視覺就結束先前遺留的拖曳。
            const POINT p{static_cast<SHORT>(LOWORD(msg.lParam)),static_cast<SHORT>(HIWORD(msg.lParam))};
            const HWND to=attached_window(msg.hwnd,p,false);
            if(state){state->source=to?msg.hwnd:nullptr;state->destination=to;}
            if(to)move_client_point(msg,to);
        }else if(state && state->source && msg.message==WM_MOUSEMOVE && msg.hwnd==state->source){
            // 左鍵已放開（放開訊息送到別的視窗）就結束拖曳，不再轉送。
            const HWND to=state->destination;
            if(!(msg.wParam&MK_LBUTTON))state->source=state->destination=nullptr;
            else if(to && IsWindow(to))move_client_point(msg,to);
        }else if(state && state->source && msg.message==WM_LBUTTONUP){
            const HWND to=state->destination;
            const bool from_source=msg.hwnd==state->source;
            state->source=state->destination=nullptr;
            if(from_source && to && IsWindow(to))move_client_point(msg,to);
        }
    }
    return CallNextHookEx(nullptr,code,removal,data);
}
// 在視窗所屬的執行緒安裝勾點（已安裝則略過）。已結束執行緒的節點（控制代碼已觸發）回收重用。
static HRESULT hook_window_thread(HWND window){
    DWORD process=0;
    const DWORD thread=GetWindowThreadProcessId(window,&process);
    if(!thread || process!=GetCurrentProcessId())return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
    AcquireSRWLockExclusive(&input_lock);
    InputThread *node=nullptr,*spare=nullptr;
    for(auto *at=input_threads;at && !node;at=at->next){
        const bool live=live_thread(*at);
        if(live && at->thread==thread)node=at;
        else if(!live && !spare)spare=at;
    }
    if(node && node->hook){ReleaseSRWLockExclusive(&input_lock);return S_OK;}
    HRESULT hr=S_OK;
    if(!node){
        const HANDLE handle=OpenThread(SYNCHRONIZE|THREAD_QUERY_LIMITED_INFORMATION,FALSE,thread);
        if(!handle){const DWORD error=GetLastError();ReleaseSRWLockExclusive(&input_lock);return HRESULT_FROM_WIN32(error?error:ERROR_INVALID_THREAD_ID);}
        if(spare){
            node=spare;
            if(node->hook)UnhookWindowsHookEx(node->hook);
            if(node->handle)CloseHandle(node->handle);
        }else{
            node=static_cast<InputThread *>(HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(InputThread)));
            if(!node){CloseHandle(handle);ReleaseSRWLockExclusive(&input_lock);return E_OUTOFMEMORY;}
            node->next=input_threads;input_threads=node;
        }
        node->thread=thread;node->handle=handle;node->hook=nullptr;node->source=node->destination=nullptr;
    }
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&input_hook),&self))
        hr=HRESULT_FROM_WIN32(GetLastError());
    if(SUCCEEDED(hr)){
        node->hook=SetWindowsHookExW(WH_GETMESSAGE,input_hook,self,thread);
        if(!node->hook){const DWORD error=GetLastError();hr=HRESULT_FROM_WIN32(error?error:ERROR_HOOK_NOT_INSTALLED);}
    }
    ReleaseSRWLockExclusive(&input_lock);
    return hr;
}
// 對所有既有目標視窗的執行緒盡力安裝勾點（與 CreateTargetForHwnd 相同）：已銷毀或其他程序的視窗略過，
// 個別失敗不影響其他目標；只有記憶體不足時回報。鎖定順序 target_lock 在 input_lock 之前。
static HRESULT hook_targets(){
    HRESULT hr=S_OK;
    AcquireSRWLockShared(&target_lock);
    for(auto *at=all_targets;at;at=at->all_next){
        if(!IsWindow(at->window))continue;
        if(hook_window_thread(at->window)==E_OUTOFMEMORY)hr=E_OUTOFMEMORY;
    }
    ReleaseSRWLockShared(&target_lock);
    return hr;
}
static HRESULT attach_input(IDCompositionVisual *visual,HWND window,BOOL enable,bool wheel){
    Reference<Visual> target;
    if(FAILED(Visual::get(visual,target)))return E_INVALIDARG;
    if(enable && (!window || !IsWindow(window)))return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
    if(enable){InterlockedExchange(&input_wanted,1);const HRESULT hr=hook_targets();if(FAILED(hr))return hr;}
    Lock lock(target->owner->mutex);
    HWND& slot=wheel?target->wheel_window:target->drag_window;
    const bool had=slot!=nullptr;
    slot=enable?window:nullptr;
    if(!had && slot)InterlockedIncrement(&attached_visuals);
    else if(had && !slot)InterlockedDecrement(&attached_visuals);
    return S_OK;
}
} // namespace

extern "C" HRESULT WINAPI DCompositionAttachMouseWheelToHwnd(IDCompositionVisual *visual,HWND hwnd,BOOL enable){
    return attach_input(visual,hwnd,enable,true);
}
extern "C" HRESULT WINAPI DCompositionAttachMouseDragToHwnd(IDCompositionVisual *visual,HWND hwnd,BOOL enable){
    return attach_input(visual,hwnd,enable,false);
}
extern "C" HRESULT WINAPI DCompositionCreateDevice(IDXGIDevice *dxgi,REFIID iid,void **out){
    return create_device(dxgi,iid,out,true);
}
extern "C" HRESULT WINAPI DCompositionCreateDevice2(IUnknown *device,REFIID iid,void **out){
    return create_device(device,iid,out,false);
}
extern "C" HRESULT WINAPI DCompositionCreateDevice3(IUnknown *device,REFIID iid,void **out){
    return create_device(device,iid,out,false);
}
extern "C" HRESULT WINAPI DllCanUnloadNow(void){
    return InterlockedCompareExchange(&live_objects,0,0)?S_FALSE:S_OK;
}
// 未使用 C++ 例外。匯出有正確方法實作，純虛擬回呼只可能來自無效的物件存活期。
extern "C" void __cxa_pure_virtual(){TerminateProcess(GetCurrentProcess(),static_cast<UINT>(E_UNEXPECTED));}
