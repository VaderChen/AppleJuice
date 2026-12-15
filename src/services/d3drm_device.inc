// d3drm 裝置與視埠：IDirect3DRMDevice／2／3、IDirect3DRMViewport／2，以及場景繪製。
// - 繪製：視埠以相機框架求觀察與投影矩陣，逐一走訪視覺物件，在宿主做頂點光照（環境、方向、點、聚光、平行點光源，
//   含材質放射、鏡面與覆寫材質）、霧化係數，再交給 d3drm_raster 的 CPU 點陣化（裁切、深度、貼圖、透明、線框與點）。
//   透明面延後到不透明面之後繪製（SORTEDTRANSPARENCY 時由遠到近排序）；陰影以平面投影矩陣壓平幾何；
//   裁切視覺物件的平面轉成裁切空間平面；貼圖視覺物件以面向相機的貼片繪製；使用者視覺物件呼叫客體回呼。
// - 呈現：裁剪器裝置在 Update 以 SetDIBitsToDevice 畫到視窗；表面裝置在 Render 與 Update 後鎖定 DirectDraw 表面寫入
//   （依表面像素格式的遮罩，8 位元調色盤表面取最接近的調色盤色）。
// - 直接模式裝置（InitFromD3D／D3D2）取其繪製目標表面作為表面裝置，GetDirect3DDevice 傳回原物件。
namespace d3drm {
namespace {
constexpr Guid iid_ddraw_surface{0x81,0xdb,0x14,0x6c,0x33,0xa7,0xce,0x11,0xa5,0x21,0x00,0x20,0xaf,0x0b,0xe5,0x60};
constexpr std::uint32_t ddlock_wait=1,ddlock_readonly=0x10,ddlock_writeonly=0x20;

// 呼叫期間暫用的客體記憶體。
class Temp {
public:
    Temp(Ctx& ctx,std::uint64_t size):owner(ctx),address(ctx.h.allocate(size)){need(address!=0,e_outofmemory);}
    ~Temp(){if(address)owner.h.release(address);}
    Temp(const Temp&)=delete;
    Temp& operator=(const Temp&)=delete;
    std::uint64_t at()const{return address;}
private:
    Ctx& owner;std::uint64_t address;
};
bool failed(std::uint64_t hr){return (hr&0x80000000ULL)!=0;}
// 呼叫客體 COM 物件的方法（vtable 索引，參數不含 this）。
Task com_call(Ctx& c,std::uint64_t object,unsigned index,std::vector<std::uint64_t> args){
    if(!object)co_return std::uint64_t{e_pointer};
    const auto table=c.get(object);
    const auto fn=table?c.get(table+static_cast<std::uint64_t>(index)*c.unit):0;
    if(!fn)co_return std::uint64_t{e_pointer};
    args.insert(args.begin(),object);
    const auto r=co_await invoke({fn,std::move(args),0});
    co_return r&0xffffffffULL;
}
Task com_add_ref(Ctx& c,std::uint64_t object){if(!object)co_return std::uint64_t{0};co_return co_await com_call(c,object,1,{});}
Task com_release(Ctx& c,std::uint64_t object){if(!object)co_return std::uint64_t{0};co_return co_await com_call(c,object,2,{});}

// ---- DirectDraw 表面 ----
struct SurfaceInfo {std::uint32_t width{},height{},bits{},red{},green{},blue{},alpha{},format{};std::int32_t pitch{};std::uint64_t memory{};};
std::uint64_t ddsd_size(const Ctx& c){return c.x86?108U:120U;}
SurfaceInfo parse_ddsd(const Ctx& c,std::uint64_t d){
    SurfaceInfo s;
    s.height=c.get32(d+8);s.width=c.get32(d+12);s.pitch=static_cast<std::int32_t>(c.get32(d+16));
    s.memory=c.get(d+(c.x86?36U:40U));
    const auto pf=d+(c.x86?72U:80U);
    s.format=c.get32(pf+4);s.bits=c.get32(pf+12);s.red=c.get32(pf+16);s.green=c.get32(pf+20);s.blue=c.get32(pf+24);s.alpha=c.get32(pf+28);
    if(!(s.format&0x20U) && !s.red && !s.green && !s.blue){
        if(s.bits==16){s.red=0xf800;s.green=0x07e0;s.blue=0x001f;}
        else if(s.bits==24 || s.bits==32){s.red=0xff0000;s.green=0xff00;s.blue=0xff;}
    }
    if(!(s.format&1U))s.alpha=0; // 沒有 DDPF_ALPHAPIXELS
    return s;
}
Task describe_surface(Ctx& c,std::uint64_t surface,SurfaceInfo& out){
    Temp d(c,ddsd_size(c));
    c.put32(d.at(),static_cast<std::uint32_t>(ddsd_size(c)));
    const auto hr=co_await com_call(c,surface,22,{d.at()});
    if(failed(hr))co_return hr;
    out=parse_ddsd(c,d.at());
    co_return std::uint64_t{ok};
}
// 8 位元表面的調色盤（GetPalette→GetEntries）。
Task surface_palette(Ctx& c,std::uint64_t surface,std::vector<std::uint32_t>& out){
    Temp slot(c,8);
    c.put(slot.at(),0);
    const auto hr=co_await com_call(c,surface,20,{slot.at()});
    const auto palette=c.get(slot.at());
    if(failed(hr) || !palette)co_return hr;
    Temp entries(c,256*4);
    const auto got=co_await com_call(c,palette,4,{0,0,256,entries.at()});
    (void)co_await com_release(c,palette);
    if(failed(got))co_return got;
    out.resize(256);
    for(unsigned i=0;i<256;++i){const auto e=c.get32(entries.at()+i*4);out[i]=0xff000000U|(e&0xffU)<<16|(e>>8&0xffU)<<8|(e>>16&0xffU);}
    co_return std::uint64_t{ok};
}
std::uint32_t to_masked(std::uint32_t argb,const SurfaceInfo& s){
    const auto put=[](std::uint32_t v8,std::uint32_t mask)->std::uint32_t{
        if(!mask)return 0;
        const auto shift=mask_shift(mask);const auto max=mask>>shift;
        return ((v8*max+127U)/255U)<<shift&mask;
    };
    return put(argb>>16&255U,s.red)|put(argb>>8&255U,s.green)|put(argb&255U,s.blue)|put(argb>>24&255U,s.alpha);
}
std::uint32_t from_masked(std::uint32_t v,const SurfaceInfo& s){
    return (s.alpha?std::uint32_t{channel(v,s.alpha)}<<24:0xff000000U)|std::uint32_t{channel(v,s.red)}<<16|std::uint32_t{channel(v,s.green)}<<8|channel(v,s.blue);
}
std::uint32_t read_pixel(const std::vector<std::uint8_t>& row,std::uint32_t x,unsigned bytes){
    std::uint32_t v=0;for(unsigned b=0;b<bytes;++b)v|=std::uint32_t{row[x*bytes+b]}<<(8*b);return v;
}
// 讀取整個表面成 ARGB 影像（貼圖表面、背景深度）。
Task read_surface(Ctx& c,std::uint64_t surface,Image& out,std::vector<std::uint32_t>* raw){
    SurfaceInfo info;
    {const auto hr=co_await describe_surface(c,surface,info);if(failed(hr))co_return hr;}
    std::vector<std::uint32_t> palette;
    if(info.bits<=8)(void)co_await surface_palette(c,surface,palette);
    Temp d(c,ddsd_size(c));
    c.put32(d.at(),static_cast<std::uint32_t>(ddsd_size(c)));
    const auto hr=co_await com_call(c,surface,25,{0,d.at(),ddlock_wait|ddlock_readonly,0});
    if(failed(hr))co_return hr;
    info=parse_ddsd(c,d.at());
    const unsigned bytes=info.bits/8;
    const bool usable=info.memory && info.width && info.height && info.width<=16384 && info.height<=16384 && (bytes==1 || bytes==2 || bytes==3 || bytes==4) &&
        static_cast<std::uint64_t>(std::abs(info.pitch))>=static_cast<std::uint64_t>(info.width)*bytes;
    if(usable){
        out.width=static_cast<int>(info.width);out.height=static_cast<int>(info.height);out.has_alpha=info.alpha!=0;
        out.pixels.assign(static_cast<std::size_t>(info.width)*info.height,0xff000000U);
        if(raw)raw->assign(out.pixels.size(),0);
        std::vector<std::uint8_t> row(static_cast<std::size_t>(info.width)*bytes);
        for(std::uint32_t y=0;y<info.height;++y){
            c.memory.read(GuestAddress{info.memory+static_cast<std::uint64_t>(static_cast<std::int64_t>(y)*info.pitch)},row);
            for(std::uint32_t x=0;x<info.width;++x){
                const auto v=read_pixel(row,x,bytes);
                const auto at=static_cast<std::size_t>(y)*info.width+x;
                out.pixels[at]=bytes==1?(v<palette.size()?palette[v]:0xff000000U):from_masked(v,info);
                if(raw)(*raw)[at]=v;
            }
        }
    }
    (void)co_await com_call(c,surface,32,{info.memory});
    co_return std::uint64_t{usable?ok:err_baddevice};
}
// 把裝置顏色緩衝寫進表面。
Task write_surface(Ctx& c,std::uint64_t surface,std::shared_ptr<Device> device){
    SurfaceInfo info;
    {const auto hr=co_await describe_surface(c,surface,info);if(failed(hr))co_return hr;}
    std::vector<std::uint32_t> palette;
    if(info.bits<=8)(void)co_await surface_palette(c,surface,palette);
    Temp d(c,ddsd_size(c));
    c.put32(d.at(),static_cast<std::uint32_t>(ddsd_size(c)));
    const auto hr=co_await com_call(c,surface,25,{0,d.at(),ddlock_wait|ddlock_writeonly,0});
    if(failed(hr))co_return hr;
    info=parse_ddsd(c,d.at());
    const unsigned bytes=info.bits/8;
    const auto w=std::min(info.width,device->width),h=std::min(info.height,device->height);
    if(info.memory && (bytes>=1 && bytes<=4) && !device->color.empty() && static_cast<std::uint64_t>(std::abs(info.pitch))>=static_cast<std::uint64_t>(w)*bytes){
        std::vector<std::int16_t> nearest(bytes==1?32768U:0U,-1);
        std::vector<std::uint8_t> row(static_cast<std::size_t>(w)*bytes);
        for(std::uint32_t y=0;y<h;++y){
            for(std::uint32_t x=0;x<w;++x){
                const auto argb=device->color[static_cast<std::size_t>(y)*device->width+x];
                std::uint32_t v;
                if(bytes==1){
                    const auto key=(argb>>9&0x7c00U)|(argb>>6&0x3e0U)|(argb>>3&0x1fU);
                    if(nearest[key]<0){
                        std::uint32_t best=0,best_distance=UINT32_MAX;
                        for(std::uint32_t i=0;i<palette.size();++i){
                            const auto p=palette[i];
                            const auto dr=static_cast<int>(p>>16&255U)-static_cast<int>(argb>>16&255U),dg=static_cast<int>(p>>8&255U)-static_cast<int>(argb>>8&255U),db=static_cast<int>(p&255U)-static_cast<int>(argb&255U);
                            const auto dist=static_cast<std::uint32_t>(dr*dr+dg*dg+db*db);
                            if(dist<best_distance){best_distance=dist;best=i;}
                        }
                        nearest[key]=static_cast<std::int16_t>(best);
                    }
                    v=static_cast<std::uint32_t>(nearest[key]);
                }else v=to_masked(argb,info);
                for(unsigned b=0;b<bytes;++b)row[x*bytes+b]=static_cast<std::uint8_t>(v>>(8*b));
            }
            c.memory.write(GuestAddress{info.memory+static_cast<std::uint64_t>(static_cast<std::int64_t>(y)*info.pitch)},row);
        }
    }
    (void)co_await com_call(c,surface,32,{info.memory});
    co_return std::uint64_t{ok};
}

// ---- 裝置 ----
bool valid_device_size(std::uint32_t width,std::uint32_t height){
    return width && height && width<=16384 && height<=16384 && static_cast<std::uint64_t>(width)*height<=(1ULL<<26);
}
void size_device(Device& d,std::uint32_t width,std::uint32_t height){
    need(valid_device_size(width,height),err_badvalue);
    d.width=width;d.height=height;
    d.color.assign(static_cast<std::size_t>(width)*height,0xff000000U);
    d.depth.assign(static_cast<std::size_t>(width)*height,1.0f);
    // 逐像素填色預設交給 Metal；無法建立時留在 CPU。
    d.gpu=raster::Gpu::create(static_cast<int>(width),static_cast<int>(height));
    d.initialized=true;
}
// 裁剪器裝置：顏色緩衝以 32 位元自上而下 DIB 畫到視窗。
void present_window(Ctx& c,Device& d){
    if(!d.window || d.color.empty())return;
    const auto bytes=static_cast<std::uint64_t>(d.width)*d.height*4U+40U;
    if(d.bits_size<bytes){
        if(d.bits)c.h.release(d.bits);
        d.bits=c.h.allocate(bytes);d.bits_size=d.bits?bytes:0;
    }
    if(!d.bits)return;
    c.put32(d.bits,40);c.put32(d.bits+4,d.width);c.put32(d.bits+8,static_cast<std::uint32_t>(-static_cast<std::int32_t>(d.height)));
    c.memory.store(GuestAddress{d.bits+12},16,1);c.memory.store(GuestAddress{d.bits+14},16,32);
    for(unsigned i=16;i<40;i+=4)c.put32(d.bits+i,0);
    c.memory.write(GuestAddress{d.bits+40},std::span(reinterpret_cast<const std::uint8_t*>(d.color.data()),d.color.size()*4));
    auto dc=c.h.service("user32.dll","GetDC",{d.window});
    if(c.x86)dc&=0xffffffffULL;
    if(!dc)return;
    (void)c.h.service("gdi32.dll","SetDIBitsToDevice",{dc,0,0,d.width,d.height,0,0,0,d.height,d.bits+40,d.bits,0});
    (void)c.h.service("user32.dll","ReleaseDC",{d.window,dc});
}
// GPU 繪製的內容讀回 CPU 色彩緩衝。GPU 已失敗時 read 交回失敗當下保存的色彩與深度，之後這個裝置改用 CPU 繪製。
void sync_gpu(Device& d){
    if(!d.gpu)return;
    if(!d.gpu->read(d.color.data(),d.depth.data(),static_cast<int>(d.width),static_cast<int>(d.height)))d.gpu.reset();
}
// 整個裝置改回 CPU：連同深度讀回（同一幀其他視埠已畫的幾何要保留遮擋資訊）後放棄 GPU。
void release_gpu(Device& d){
    if(!d.gpu)return;
    (void)d.gpu->read(d.color.data(),d.depth.data(),static_cast<int>(d.width),static_cast<int>(d.height),true);
    d.gpu.reset();
}
Task present(Ctx& c,std::shared_ptr<Device> d){
    sync_gpu(*d);
    if(d->target==Device::Target::Clipper)present_window(c,*d);
    else if(d->target==Device::Target::Surface && d->surface)(void)co_await write_surface(c,d->surface,d);
    co_return std::uint64_t{ok};
}
// 初始化失敗一律以錯誤碼回傳（不丟例外），呼叫端據此放開新裝置；已取得的客體參考在失敗前放開。
Task init_from_surface(Ctx& c,std::shared_ptr<Device> d,std::uint64_t ddraw,std::uint64_t surface){
    if(d->initialized)co_return std::uint64_t{err_badobject};
    if(!surface)co_return std::uint64_t{err_badvalue};
    SurfaceInfo info;
    const auto hr=co_await describe_surface(c,surface,info);
    if(failed(hr))co_return hr;
    if(!valid_device_size(info.width,info.height))co_return std::uint64_t{err_badvalue};
    size_device(*d,info.width,info.height);
    d->target=Device::Target::Surface;d->surface=surface;d->ddraw=ddraw;
    (void)co_await com_add_ref(c,surface);
    (void)co_await com_add_ref(c,ddraw);
    co_return std::uint64_t{ok};
}
Task init_from_clipper(Ctx& c,std::shared_ptr<Device> d,std::uint64_t clipper,std::uint32_t width,std::uint32_t height){
    if(d->initialized)co_return std::uint64_t{err_badobject};
    if(!clipper)co_return std::uint64_t{err_badvalue};
    Temp slot(c,8);
    c.put(slot.at(),0);
    const auto hr=co_await com_call(c,clipper,4,{slot.at()}); // GetHWnd
    auto window=c.get(slot.at());
    if(failed(hr) || !window)co_return std::uint64_t{err_badvalue};
    if(!width || !height){
        Temp rect(c,16);
        if(c.h.service("user32.dll","GetClientRect",{window,rect.at()})){
            width=static_cast<std::uint32_t>(std::max(0,static_cast<std::int32_t>(c.get32(rect.at()+8))-static_cast<std::int32_t>(c.get32(rect.at()))));
            height=static_cast<std::uint32_t>(std::max(0,static_cast<std::int32_t>(c.get32(rect.at()+12))-static_cast<std::int32_t>(c.get32(rect.at()+4))));
        }
    }
    if(!valid_device_size(width,height))co_return std::uint64_t{err_badvalue};
    size_device(*d,width,height);
    d->target=Device::Target::Clipper;d->clipper=clipper;d->window=window;
    (void)co_await com_add_ref(c,clipper);
    co_return std::uint64_t{ok};
}
// 直接模式裝置：版本 1 以 QueryInterface 取聚合的表面，版本 2 以 GetRenderTarget。
Task init_from_d3d(Ctx& c,std::shared_ptr<Device> d,std::uint64_t d3d,std::uint64_t device,unsigned version){
    if(d->initialized)co_return std::uint64_t{err_badobject};
    if(!d3d || !device)co_return std::uint64_t{err_badvalue};
    Temp slot(c,24);
    c.put(slot.at(),0);
    std::uint64_t hr;
    if(version>=2)hr=co_await com_call(c,device,16,{slot.at()});
    else{
        c.memory.write(GuestAddress{slot.at()+8},iid_ddraw_surface);
        hr=co_await com_call(c,device,0,{slot.at()+8,slot.at()});
    }
    const auto surface=c.get(slot.at());
    if(failed(hr) || !surface)co_return std::uint64_t{err_baddevice};
    SurfaceInfo info;
    const auto described=co_await describe_surface(c,surface,info);
    if(failed(described)){(void)co_await com_release(c,surface);co_return described;}
    if(!valid_device_size(info.width,info.height)){(void)co_await com_release(c,surface);co_return std::uint64_t{err_badvalue};}
    size_device(*d,info.width,info.height);
    d->target=Device::Target::Surface;d->surface=surface; // 取得的表面參考由裝置持有
    d->d3d=d3d;d->d3d_device=device;d->d3d_version=version;
    (void)co_await com_add_ref(c,d3d);
    (void)co_await com_add_ref(c,device);
    co_return std::uint64_t{ok};
}

// ---- 視埠投影 ----
struct View {
    Mat to_camera=identity(),projection=identity(),to_clip=identity(),camera_world=identity();
    float l{},r{},b{},t{},front{1},back{100};
    bool ortho{},right_handed{};
    int x{},y{},w{1},h{1};
};
std::array<float,4> plane_of(const Viewport& v){
    if(v.plane_set)return {v.left,v.right,v.bottom,v.top};
    return {-v.field,v.field,-v.field,v.field};
}
View view_of(const Viewport& v){
    View out;
    out.x=v.x;out.y=v.y;out.w=static_cast<int>(std::max(1U,v.width));out.h=static_cast<int>(std::max(1U,v.height));
    out.front=v.front;out.back=v.back;
    out.ortho=v.projection==1 || v.projection==3;out.right_handed=v.projection==2 || v.projection==3;
    auto [l,r,b,t]=plane_of(v);
    if(v.uniform_scaling && r>l && t>b){
        // 同一縮放比例：較大的視窗邊對應平面範圍，另一邊依比例縮小。
        const float window=static_cast<float>(out.w)/static_cast<float>(out.h),plane=(r-l)/(t-b);
        if(window>plane){const float half=(r-l)/window*0.5f,mid=(t+b)*0.5f;b=mid-half;t=mid+half;}
        else{const float half=(t-b)*window*0.5f,mid=(r+l)*0.5f;l=mid-half;r=mid+half;}
    }
    if(r-l<1e-12f)r=l+1e-6f;
    if(t-b<1e-12f)t=b+1e-6f;
    out.l=l;out.r=r;out.b=b;out.t=t;
    if(v.camera){out.camera_world=world_transform(*v.camera);out.to_camera=inverse(out.camera_world);}
    Mat p{};
    const float depth=std::max(out.back-out.front,1e-6f);
    if(out.ortho){
        p.m[0][0]=2/(r-l);p.m[3][0]=-(r+l)/(r-l);
        p.m[1][1]=2/(t-b);p.m[3][1]=-(t+b)/(t-b);
        p.m[2][2]=1/depth;p.m[3][2]=-out.front/depth;
        p.m[3][3]=1;
    }else{
        p.m[0][0]=2/(r-l);p.m[2][0]=-(r+l)/(r-l);
        p.m[1][1]=2/(t-b);p.m[2][1]=-(t+b)/(t-b);
        p.m[2][2]=out.back/depth;p.m[3][2]=-out.front*out.back/depth;
        p.m[2][3]=1;
    }
    if(out.right_handed)for(int j=0;j<4;++j)p.m[2][j]=-p.m[2][j]; // 右手座標：相機看向 -z
    out.projection=p;
    out.to_clip=multiply(out.to_camera,p);
    return out;
}
std::array<float,4> apply4(const Mat& m,float x,float y,float z,float w){
    std::array<float,4> r{};
    for(int j=0;j<4;++j)r[static_cast<std::size_t>(j)]=x*m.m[0][j]+y*m.m[1][j]+z*m.m[2][j]+w*m.m[3][j];
    return r;
}
// 世界座標→螢幕（Transform 的齊次結果：x、y、z 乘上 w）。
std::array<float,4> to_screen(const View& v,Vec p){
    const auto clip=apply4(v.to_clip,p.x,p.y,p.z,1);
    const float w=clip[3];
    if(std::fabs(w)<1e-12f)return {0,0,0,0};
    const float sx=static_cast<float>(v.x)+(clip[0]/w+1)*0.5f*static_cast<float>(v.w);
    const float sy=static_cast<float>(v.y)+(1-clip[1]/w)*0.5f*static_cast<float>(v.h);
    return {sx*w,sy*w,clip[2],w};
}
std::optional<Vec> from_screen(const View& v,const std::array<float,4>& s){
    const float w=s[3];
    if(std::fabs(w)<1e-12f)return std::nullopt;
    const float sx=s[0]/w,sy=s[1]/w;
    const float xc=((sx-static_cast<float>(v.x))/static_cast<float>(v.w)*2-1)*w,yc=(1-(sy-static_cast<float>(v.y))/static_cast<float>(v.h)*2)*w;
    const auto inv=inverse(v.to_clip);
    const auto p=apply4(inv,xc,yc,s[2],w);
    if(std::fabs(p[3])<1e-12f)return std::nullopt;
    return vec(p[0]/p[3],p[1]/p[3],p[2]/p[3]);
}

// ---- 光照 ----
struct LightInfo {const Light* source{};std::uint32_t type{};Color color;Vec position{},direction{};float range{},constant{1},linear{},quadratic{},umbra{},penumbra{};std::shared_ptr<Object> enable;};
void gather_lights(const std::shared_ptr<Frame>& frame,std::vector<LightInfo>& out,unsigned depth){
    if(depth>64 || out.size()>4096)return;
    const auto world=world_transform(*frame);
    for(const auto& l:frame->lights){
        LightInfo info;info.source=l.get();info.type=l->type;info.color=l->color;info.range=l->range;
        info.constant=l->constant;info.linear=l->linear;info.quadratic=l->quadratic;info.umbra=l->umbra;info.penumbra=l->penumbra;
        info.position=transform_point(world,vec(0,0,0));
        info.direction=rm_unit(transform_direction(world,vec(0,0,1)));
        info.enable=l->enable_frame.lock();
        out.push_back(info);
    }
    for(const auto& child:frame->children)gather_lights(child,out,depth+1);
}
struct Override {
    bool active{};std::uint32_t flags{};Color diffuse,ambient,emissive,specular;float power{};std::shared_ptr<Texture> texture;
};
struct Scene {
    View view;std::vector<LightInfo> lights;Vec eye{};
    bool fog{};std::uint32_t fog_mode{};float fog_start{},fog_end{1},fog_density{1};std::uint32_t fog_color{};
    std::uint32_t quality{},texture_quality{},render_mode{};
    std::map<const Texture*,raster::Texture> textures;
    raster::Target target;
    struct Deferred {std::vector<raster::Vertex> vertices;std::vector<std::uint32_t> indices;raster::State state;float depth{};};
    std::vector<Deferred> transparent;
    std::uint32_t triangles{};
};
Color shade(const Scene& s,Vec p,Vec n,const Color& base,const Material* m,const std::vector<std::shared_ptr<Frame>>& path,Vec& specular){
    const Color ambient_material=m && m->has_ambient?m->ambient:base;
    Color out{0,0,0,base.a};
    specular=vec(0,0,0);
    if(m){out.r+=m->emissive.r;out.g+=m->emissive.g;out.b+=m->emissive.b;}
    const bool has_specular=m && m->power>0 && (m->specular.r>0 || m->specular.g>0 || m->specular.b>0);
    for(const auto& l:s.lights){
        if(l.enable && std::none_of(path.begin(),path.end(),[&](const std::shared_ptr<Frame>& f){return f.get()==l.enable.get();}))continue;
        if(l.type==0){out.r+=l.color.r*ambient_material.r;out.g+=l.color.g*ambient_material.g;out.b+=l.color.b*ambient_material.b;continue;}
        Vec to_light;float attenuation=1;
        if(l.type==3)to_light=rm_scale(l.direction,-1);
        else{
            const auto d=rm_sub(l.position,p);const float distance=rm_length(d);
            if(distance<=1e-12f)continue;
            if(l.type!=4 && l.range>0 && distance>l.range)continue;
            to_light=rm_scale(d,1/distance);
            if(l.type==1 || l.type==2){const float k=l.constant+l.linear*distance+l.quadratic*distance*distance;if(k>1e-6f)attenuation=1/k;}
            if(l.type==2){
                const float cosine=rm_dot(rm_scale(to_light,-1),l.direction);
                const float inner=std::cos(l.umbra*0.5f),outer=std::cos(std::max(l.penumbra,l.umbra)*0.5f);
                if(cosine<=outer)continue;
                if(cosine<inner)attenuation*=(cosine-outer)/std::max(inner-outer,1e-6f);
            }
        }
        const float ndl=rm_dot(n,to_light);
        if(ndl<=0)continue;
        out.r+=l.color.r*base.r*ndl*attenuation;out.g+=l.color.g*base.g*ndl*attenuation;out.b+=l.color.b*base.b*ndl*attenuation;
        if(has_specular){
            auto half=rm_add(to_light,rm_unit(rm_sub(s.eye,p)));
            if(rm_length(half)>0){
                const float nh=rm_dot(n,rm_unit(half));
                if(nh>0){
                    const float k=std::pow(nh,m->power)*attenuation;
                    specular=rm_add(specular,vec(l.color.r*m->specular.r*k,l.color.g*m->specular.g*k,l.color.b*m->specular.b*k));
                }
            }
        }
    }
    out.r=std::clamp(out.r,0.0f,1.0f);out.g=std::clamp(out.g,0.0f,1.0f);out.b=std::clamp(out.b,0.0f,1.0f);
    return out;
}
float fog_factor(const Scene& s,float z){
    if(!s.fog)return 1;
    switch(s.fog_mode){
    case 1:return std::exp(-s.fog_density*std::max(z,0.0f));
    case 2:{const float k=s.fog_density*std::max(z,0.0f);return std::exp(-k*k);}
    default:return s.fog_end>s.fog_start?std::clamp((s.fog_end-z)/(s.fog_end-s.fog_start),0.0f,1.0f):1.0f;
    }
}
std::uint32_t combine_quality(std::uint32_t device,std::uint32_t object){
    const auto shade_mode=std::min(device&7U,object&7U),light=std::min(device>>3&7U,object>>3&7U),fill=std::min(device>>6&7U,object>>6&7U);
    return shade_mode|light<<3|fill<<6;
}
const raster::Texture* raster_texture(Scene& s,const Texture* t){
    if(!t || t->image.pixels.empty() || t->image.width<=0 || t->image.height<=0)return nullptr;
    auto [it,inserted]=s.textures.try_emplace(t);
    if(inserted){
        auto& r=it->second;
        r.pixels=t->image.pixels.data();r.width=t->image.width;r.height=t->image.height;
        r.bilinear=s.texture_quality!=0;r.color_key=t->decal_transparency;r.key=t->transparent_color;r.alpha=t->image.has_alpha;
        r.serial=t->serial;r.generation=t->generation;
    }
    return &it->second;
}
// 從葉往根找出第一個設定覆寫材質的框架。
Override override_of(const Ctx& c,const std::vector<std::shared_ptr<Frame>>& path){
    Override o;
    for(auto it=path.rbegin();it!=path.rend();++it){
        const auto& bytes=(*it)->material_override;
        if(bytes.size()<8)continue;
        const auto u32=[&](std::size_t at){std::uint32_t v=0;if(at+4<=bytes.size())std::memcpy(&v,bytes.data()+at,4);return v;};
        const auto f32=[&](std::size_t at){return std::bit_cast<float>(u32(at));};
        const auto col=[&](std::size_t at){return Color{f32(at),f32(at+4),f32(at+8),f32(at+12)};};
        o.flags=u32(4);
        if(!o.flags)return o;
        o.active=true;
        o.diffuse=col(8);o.ambient=col(24);o.emissive=col(40);o.specular=col(56);o.power=f32(72);
        if(o.flags&0x40U){
            const std::size_t at=c.x86?76U:80U;
            std::uint64_t p=0;
            if(at+c.unit<=bytes.size())std::memcpy(&p,bytes.data()+at,c.unit);
            o.texture=object_as<Texture>(c,p,{Kind::Texture});
        }
        return o;
    }
    return o;
}
// 一個多邊形的繪製輸入（世界座標）。
struct Polygon {
    std::vector<Vec> positions,normals;std::vector<Color> colors;std::vector<std::array<float,2>> uvs;
    const Material* material{};const Texture* texture{};
    std::uint32_t quality{};bool zenable{true};bool unlit{};
};
struct VisitState {
    Mat world=identity(),normal_matrix=identity(),to_clip=identity();
    const std::vector<std::shared_ptr<Frame>>* path{};
    std::vector<raster::Plane> planes;
    Override over;
    std::optional<Color> frame_color;const Material* frame_material{};const Texture* frame_texture{};
    bool zenable{true};
};
void emit(Scene& s,const VisitState& vs,Polygon& poly){
    const auto n=poly.positions.size();
    if(n<3)return;
    // 框架與覆寫材質。
    Material merged;const Material* material=poly.material;
    if(vs.frame_material)material=vs.frame_material;
    const Texture* texture=vs.frame_texture?vs.frame_texture:poly.texture;
    if(vs.frame_color)for(auto& col:poly.colors)col=*vs.frame_color;
    if(vs.over.active){
        if(material)merged=*material;
        const auto f=vs.over.flags;
        for(auto& col:poly.colors){
            if((f&3U)==3U){col.r=vs.over.diffuse.r;col.g=vs.over.diffuse.g;col.b=vs.over.diffuse.b;col.a=vs.over.diffuse.a;}
            else if(f&1U)col.a=vs.over.diffuse.a;
            else if(f&2U){col.r=vs.over.diffuse.r;col.g=vs.over.diffuse.g;col.b=vs.over.diffuse.b;}
            if(f&0x80U)col.a*=vs.over.diffuse.a;
        }
        if(f&4U){merged.ambient=vs.over.ambient;merged.has_ambient=true;}
        if(f&8U)merged.emissive=vs.over.emissive;
        if(f&0x10U)merged.specular=vs.over.specular;
        if(f&0x20U)merged.power=vs.over.power;
        if(f&0x40U)texture=vs.over.texture.get();
        material=&merged;
    }
    const auto quality=poly.quality;
    const bool lit=(quality>>3&7U)!=0 && !poly.unlit;
    const bool flat=(quality&7U)==0;
    raster::State st;
    st.fill=(quality>>6&7U)==0?raster::Fill::Points:(quality>>6&7U)==1?raster::Fill::Wireframe:raster::Fill::Solid;
    st.flat=flat;st.depth_test=vs.zenable && poly.zenable;st.depth_write=st.depth_test;
    st.texture=raster_texture(s,texture);
    st.fog=s.fog;st.fog_color=s.fog_color;st.planes=vs.planes;
    st.fog_mode=s.fog_mode;st.fog_start=s.fog_start;st.fog_end=s.fog_end;st.fog_density=s.fog_density;
    if(s.view.right_handed)st.cull=raster::Cull::Clockwise;
    std::vector<raster::Vertex> out(n);
    Vec face_normal=rm_cross(rm_sub(poly.positions[1],poly.positions[0]),rm_sub(poly.positions[2],poly.positions[0]));
    if(rm_length(face_normal)>0)face_normal=rm_unit(face_normal);
    Color flat_color{};Vec flat_specular{};
    if(flat && lit){
        Vec centroid{};for(const auto& p:poly.positions)centroid=rm_add(centroid,p);centroid=rm_scale(centroid,1.0f/static_cast<float>(n));
        Vec normal=face_normal;
        if(!poly.normals.empty()){Vec sum{};for(const auto& nn:poly.normals)sum=rm_add(sum,nn);if(rm_length(sum)>0)normal=rm_unit(sum);}
        flat_color=shade(s,centroid,normal,poly.colors[0],material,*vs.path,flat_specular);
    }
    bool translucent=st.texture && st.texture->alpha;
    float depth_sum=0;
    for(std::size_t i=0;i<n;++i){
        const auto& p=poly.positions[i];
        auto& v=out[i];
        const auto clip=apply4(s.view.to_clip,p.x,p.y,p.z,1);
        v.x=clip[0];v.y=clip[1];v.z=clip[2];v.w=clip[3];
        Color col=poly.colors[std::min(i,poly.colors.size()-1)];
        Vec spec{};
        if(lit){
            if(flat){const float a=col.a;col=flat_color;col.a=a;spec=flat_specular;}
            else{const Vec normal=i<poly.normals.size() && rm_length(poly.normals[i])>0?poly.normals[i]:face_normal;col=shade(s,p,normal,col,material,*vs.path,spec);}
        }
        v.r=col.r;v.g=col.g;v.b=col.b;v.a=col.a;v.sr=spec.x;v.sg=spec.y;v.sb=spec.z;
        if(col.a<1.0f)translucent=true;
        if(i<poly.uvs.size()){v.u=poly.uvs[i][0];v.v=poly.uvs[i][1];}
        const float z=transform_point(s.view.to_camera,p).z*(s.view.right_handed?-1.0f:1.0f);
        v.fog=fog_factor(s,z);
        depth_sum+=z;
    }
    std::vector<std::uint32_t> indices;
    for(std::uint32_t k=1;k+1<n;++k){indices.push_back(0);indices.push_back(k);indices.push_back(k+1);}
    if(translucent){
        st.blend=true;
        s.transparent.push_back({std::move(out),std::move(indices),std::move(st),depth_sum/static_cast<float>(n)});
        return;
    }
    s.triangles+=raster::draw(s.target,st,out,indices);
}
Vec world_normal(const VisitState& vs,Vec n){
    const auto r=transform_direction(vs.normal_matrix,n);
    return rm_length(r)>0?rm_unit(r):r;
}
void draw_builder(Scene& s,const VisitState& vs,const MeshBuilder& b,unsigned depth){
    if(depth>16 || !(b.enable&frame_render_enable))return;
    const auto quality=combine_quality(s.quality,b.quality);
    for(const auto& f:b.faces){
        Polygon poly;poly.quality=quality;poly.material=f.material.get();poly.texture=f.texture.get();
        for(std::size_t k=0;k<f.vertices.size();++k){
            const auto vi=f.vertices[k];
            if(vi>=b.vertices.size())break;
            poly.positions.push_back(transform_point(vs.world,b.vertices[vi]));
            if(k<f.normals.size() && f.normals[k]<b.normals.size())poly.normals.push_back(world_normal(vs,b.normals[f.normals[k]]));
            else poly.normals.push_back(vec(0,0,0));
            Color col=f.color;
            if(b.color_source==1 && vi<b.vertex_colors.size())col=color_from(b.vertex_colors[vi]);
            poly.colors.push_back(col);
            poly.uvs.push_back(vi<b.uvs.size()?b.uvs[vi]:std::array<float,2>{0,0});
        }
        if(poly.positions.size()==f.vertices.size())emit(s,vs,poly);
    }
    for(const auto& sub:b.submeshes)
        if(sub.object && sub.object->kind==Kind::MeshBuilder)draw_builder(s,vs,static_cast<const MeshBuilder&>(*sub.object),depth+1);
}
void draw_mesh(Scene& s,const VisitState& vs,const Mesh& mesh){
    for(const auto& g:mesh.groups){
        const auto quality=combine_quality(s.quality,g.quality);
        const bool vertex_colors=(quality>>3&7U)==0; // 不打光時使用頂點色
        std::size_t at=0;
        for(unsigned face=0;face<g.face_count && at<g.indices.size();++face){
            const unsigned count=g.vertex_per_face?g.vertex_per_face:(face<g.face_sizes.size()?g.face_sizes[face]:0U);
            if(!count || at+count>g.indices.size())break;
            Polygon poly;poly.quality=quality;poly.material=g.material.get();poly.texture=g.texture.get();
            bool valid=true;
            for(unsigned k=0;k<count;++k){
                const auto vi=g.indices[at+k];
                if(vi>=g.vertex_count){valid=false;break;}
                const float* v=&g.vertices[static_cast<std::size_t>(vi)*9];
                poly.positions.push_back(transform_point(vs.world,vec(v[0],v[1],v[2])));
                poly.normals.push_back(world_normal(vs,vec(v[3],v[4],v[5])));
                poly.uvs.push_back({v[6],v[7]});
                poly.colors.push_back(vertex_colors?color_from(std::bit_cast<std::uint32_t>(v[8])):g.color);
            }
            at+=count;
            if(valid)emit(s,vs,poly);
        }
    }
}
// 貼圖視覺物件：在框架原點以面向相機的貼片繪製（decal）。
void draw_decal(Scene& s,const VisitState& vs,const Texture& t){
    if(t.image.pixels.empty())return;
    const auto center=transform_point(s.view.to_camera,transform_point(vs.world,vec(0,0,0)));
    const float z=center.z*(s.view.right_handed?-1.0f:1.0f);
    if(z<=0 && !s.view.ortho)return;
    float w=t.decal_width,h=t.decal_height;
    if(!t.decal_scale){
        // 以像素為單位：換算成相機座標在該深度的大小。
        const float per_x=(s.view.r-s.view.l)*(s.view.ortho?1.0f:z)/static_cast<float>(s.view.w);
        const float per_y=(s.view.t-s.view.b)*(s.view.ortho?1.0f:z)/static_cast<float>(s.view.h);
        w=static_cast<float>(t.image.width)*per_x;h=static_cast<float>(t.image.height)*per_y;
    }
    const float ox=static_cast<float>(t.decal_origin_x)/static_cast<float>(std::max(1,t.image.width))*w;
    const float oy=static_cast<float>(t.decal_origin_y)/static_cast<float>(std::max(1,t.image.height))*h;
    const float left=center.x-ox,top=center.y+oy;
    Polygon poly;poly.quality=combine_quality(s.quality,0x88U);poly.unlit=true;poly.texture=&t;
    const std::array<std::array<float,4>,4> corners{{{left,top,0,0},{left+w,top,1,0},{left+w,top-h,1,1},{left,top-h,0,1}}};
    for(const auto& k:corners){
        poly.positions.push_back(transform_point(s.view.camera_world,vec(k[0],k[1],center.z)));
        poly.normals.push_back(vec(0,0,0));poly.colors.push_back(Color{1,1,1,1});poly.uvs.push_back({k[2],k[3]});
    }
    if(s.view.right_handed){std::reverse(poly.positions.begin(),poly.positions.end());std::reverse(poly.uvs.begin(),poly.uvs.end());}
    VisitState flat=vs;flat.frame_color.reset();flat.frame_material=nullptr;flat.frame_texture=nullptr;flat.over=Override{};
    emit(s,flat,poly);
}
// 世界平面 (n·p+d>=0) 轉成裁切空間平面。
raster::Plane clip_plane(const Mat& to_clip,Vec normal,Vec point){
    const float d=-rm_dot(normal,point);
    const auto inv=inverse(to_clip);
    std::array<float,4> r{};
    const float w[4]{normal.x,normal.y,normal.z,d};
    for(int i=0;i<4;++i){float sum=0;for(int j=0;j<4;++j)sum+=inv.m[i][j]*w[j];r[static_cast<std::size_t>(i)]=sum;}
    return {r[0],r[1],r[2],r[3]};
}
void draw_visual(Scene& s,VisitState vs,const std::shared_ptr<Object>& visual,unsigned depth);
void draw_shadow(Scene& s,const VisitState& vs,const Shadow& sh,unsigned depth){
    if(!sh.visual.object || !sh.light || depth>8)return;
    // 光源位置：找出擁有該光源的框架（場景中第一個）。
    std::optional<LightInfo> light;
    for(const auto& l:s.lights)if(l.source==sh.light.get()){light=l;break;}
    if(!light || light->type==0)return;
    const auto p0=transform_point(vs.world,sh.point);
    auto n=world_normal(vs,sh.normal);
    if(rm_length(n)<=0)return;
    float L[4];
    if(light->type==3){L[0]=-light->direction.x;L[1]=-light->direction.y;L[2]=-light->direction.z;L[3]=0;}
    else{L[0]=light->position.x;L[1]=light->position.y;L[2]=light->position.z;L[3]=1;}
    // 陰影平面朝光源那一側稍微抬高，避免與地面深度衝突。
    const float side_value=n.x*L[0]+n.y*L[1]+n.z*L[2]-rm_dot(n,p0)*L[3];
    const float side=side_value<0?-1.0f:1.0f;
    const float pd=-rm_dot(n,p0)-1e-3f*side;
    const float P[4]{n.x,n.y,n.z,pd};
    const float dot=P[0]*L[0]+P[1]*L[1]+P[2]*L[2]+P[3]*L[3];
    Mat flatten_matrix{};
    for(int i=0;i<4;++i)for(int j=0;j<4;++j)flatten_matrix.m[i][j]=(i==j?dot:0.0f)-P[i]*L[j];
    // 陰影以單色、不打光繪製（TRUEALPHA 時半透明）。
    VisitState shadow=vs;
    shadow.world=identity();
    const auto visits=[&]{
        std::vector<std::pair<std::shared_ptr<Object>,Mat>> out;
        if(sh.visual.object->kind==Kind::Frame)
            for(const auto& v:visuals_under(std::static_pointer_cast<Frame>(sh.visual.object),frame_render_enable))out.emplace_back(v.visual.object,v.world);
        else out.emplace_back(sh.visual.object,vs.world);
        return out;
    }();
    const Color color=color_from(sh.color);
    const float alpha=(sh.options&1U)?0.5f:1.0f;
    for(const auto& [object,world]:visits){
        const auto g=geometry_of(object);
        MeshBuilder flat_builder;
        if(g.builder)append(flat_builder,*g.builder,&world,true);
        else if(g.mesh)append_mesh(flat_builder,*g.mesh,&world);
        else continue;
        for(const auto& f:flat_builder.faces){
            Polygon poly;poly.quality=0x88U|(s.quality&0xc0U);poly.unlit=true;
            for(const auto vi:f.vertices){
                if(vi>=flat_builder.vertices.size())break;
                const auto& v=flat_builder.vertices[vi];
                const auto h=apply4(flatten_matrix,v.x,v.y,v.z,1);
                if(std::fabs(h[3])<1e-9f)continue;
                poly.positions.push_back(vec(h[0]/h[3],h[1]/h[3],h[2]/h[3]));
                poly.normals.push_back(vec(0,0,0));poly.colors.push_back(Color{color.r,color.g,color.b,alpha});poly.uvs.push_back({0,0});
            }
            VisitState plain=shadow;plain.frame_color.reset();plain.frame_material=nullptr;plain.frame_texture=nullptr;plain.over=Override{};
            // 投影後面的方向可能反轉：兩面都畫。
            emit(s,plain,poly);
            std::reverse(poly.positions.begin(),poly.positions.end());
            emit(s,plain,poly);
        }
    }
}
void draw_visual(Scene& s,VisitState vs,const std::shared_ptr<Object>& visual,unsigned depth){
    if(!visual || depth>8)return;
    switch(visual->kind){
    case Kind::MeshBuilder:draw_builder(s,vs,static_cast<const MeshBuilder&>(*visual),0);break;
    case Kind::Mesh:draw_mesh(s,vs,static_cast<const Mesh&>(*visual));break;
    case Kind::ProgressiveMesh:{
        const auto g=geometry_of(visual);
        if(g.builder){
            auto level=*g.builder;level.quality=static_cast<const ProgressiveMesh&>(*visual).quality;
            draw_builder(s,vs,level,0);
        }
        break;
    }
    case Kind::Texture:draw_decal(s,vs,static_cast<const Texture&>(*visual));break;
    case Kind::Shadow:draw_shadow(s,vs,static_cast<const Shadow&>(*visual),depth);break;
    case Kind::ClippedVisual:{
        const auto& cv=static_cast<const ClippedVisual&>(*visual);
        for(const auto& plane:cv.planes){
            const auto ref=plane.reference.lock();
            const auto m=ref?world_transform(*ref):identity();
            const auto point=transform_point(m,plane.point);
            auto normal=transform_direction(m,plane.normal);
            if(rm_length(normal)<=0)continue;
            vs.planes.push_back(clip_plane(s.view.to_clip,rm_unit(normal),point));
        }
        if(cv.visual.object && cv.visual.object->kind==Kind::Frame){
            for(const auto& v:visuals_under(std::static_pointer_cast<Frame>(cv.visual.object),frame_render_enable)){
                VisitState inner=vs;inner.world=v.world;inner.normal_matrix=identity();
                const auto inv=inverse(v.world);
                for(int i=0;i<4;++i)for(int j=0;j<4;++j)inner.normal_matrix.m[i][j]=inv.m[j][i];
                draw_visual(s,inner,v.visual.object,depth+1);
            }
        }else draw_visual(s,vs,cv.visual.object,depth+1);
        break;
    }
    default:break;
    }
}
VisitState visit_state(const Ctx& c,const Scene& s,const VisualVisit& visit){
    VisitState vs;
    vs.world=visit.world;
    const auto inv=inverse(visit.world);
    for(int i=0;i<4;++i)for(int j=0;j<4;++j)vs.normal_matrix.m[i][j]=inv.m[j][i];
    vs.path=&visit.path;vs.to_clip=s.view.to_clip;
    // 材質模式：FROMFRAME 以框架的顏色／材質／貼圖取代，FROMPARENT 沿用父框架，FROMMESH 使用網格。
    for(auto it=visit.path.rbegin();it!=visit.path.rend();++it){
        const auto& f=**it;
        if(f.material_mode==1)continue;
        if(f.material_mode==2){
            vs.frame_color=color_from(f.color);vs.frame_material=f.material.get();vs.frame_texture=f.texture.get();
        }
        break;
    }
    for(auto it=visit.path.rbegin();it!=visit.path.rend();++it){
        if((*it)->zbuffer_mode==1){vs.zenable=true;break;}
        if((*it)->zbuffer_mode==2){vs.zenable=false;break;}
    }
    vs.over=override_of(c,visit.path);
    return vs;
}
void flush_transparent(Scene& s){
    if(s.render_mode&2U)std::stable_sort(s.transparent.begin(),s.transparent.end(),[](const Scene::Deferred& a,const Scene::Deferred& b){return a.depth>b.depth;});
    for(auto& d:s.transparent){
        if(s.render_mode&0x20U)d.state.depth_write=false; // DISABLESORTEDALPHAZWRITE
        s.triangles+=raster::draw(s.target,d.state,d.vertices,d.indices);
    }
    s.transparent.clear();
}
Scene scene_for(const Ctx& c,Viewport& vp,Device& d,const std::shared_ptr<Frame>& root){
    (void)c;
    Scene s;
    s.view=view_of(vp);
    s.quality=d.quality;s.texture_quality=d.texture_quality;s.render_mode=d.render_mode;
    s.eye=transform_point(s.view.camera_world,vec(0,0,0));
    if(root){
        gather_lights(root,s.lights,0);
        s.fog=root->fog_enable;s.fog_mode=root->fog_mode;s.fog_start=root->fog_start;s.fog_end=root->fog_end;s.fog_density=root->fog_density;
        s.fog_color=color_to(root->fog_color);
    }
    s.target.color=d.color.data();s.target.depth=d.depth.data();
    if(d.gpu && d.gpu->usable()){
        // 相機空間（z 朝前為正）→裁切空間：右手座標的投影已把第 3 列取負，這裡取回原值。
        Mat eye_to_clip=s.view.projection;
        if(s.view.right_handed)for(int j=0;j<4;++j)eye_to_clip.m[2][j]=-eye_to_clip.m[2][j];
        std::array<float,16> forward{};
        for(int r=0;r<4;++r)for(int k=0;k<4;++k)forward[static_cast<std::size_t>(r*4+k)]=eye_to_clip.m[r][k];
        const Mat back=inverse(eye_to_clip);
        std::array<float,16> backward{};
        // inverse 對奇異矩陣回傳單位矩陣：以乘回單位矩陣核對（相對誤差），不能只看元素是否有限。
        bool invertible=true;
        for(int r=0;r<4;++r)for(int k=0;k<4;++k){
            const float v=back.m[r][k];invertible=invertible && std::isfinite(v);backward[static_cast<std::size_t>(r*4+k)]=v;
            double sum=0,scale=1;
            for(int j=0;j<4;++j){const double term=static_cast<double>(eye_to_clip.m[r][j])*static_cast<double>(back.m[j][k]);sum+=term;scale=std::max(scale,std::fabs(term));}
            invertible=invertible && std::fabs(sum-(r==k?1.0:0.0))<=1e-3*scale;
        }
        if(invertible){s.target.gpu=d.gpu.get();s.target.eye_to_clip=forward;s.target.clip_to_eye=backward;}
        else{
            // 投影無法反轉時整個裝置改回 CPU：先讀回 GPU 的色彩與深度，避免之後的讀回蓋掉 CPU 繪製的視埠。
            release_gpu(d);
        }
    }
    s.target.width=static_cast<int>(d.width);s.target.height=static_cast<int>(d.height);
    s.target.x0=std::clamp(vp.x,0,static_cast<int>(d.width));s.target.y0=std::clamp(vp.y,0,static_cast<int>(d.height));
    s.target.x1=std::clamp(vp.x+static_cast<int>(vp.width),0,static_cast<int>(d.width));
    s.target.y1=std::clamp(vp.y+static_cast<int>(vp.height),0,static_cast<int>(d.height));
    return s;
}
void add_dirty(Device& d,const Viewport& vp){
    if(d.dirty.size()<256)d.dirty.push_back({vp.x,vp.y,vp.x+static_cast<std::int32_t>(vp.width),vp.y+static_cast<std::int32_t>(vp.height)});
}

// 視埠清除：相機場景的背景色、背景圖與背景深度表面。
Task clear_viewport(Ctx& c,std::shared_ptr<Viewport> vp,std::uint32_t flags){
    const auto d=vp->device;
    if(!d || !vp->initialized || d->color.empty())co_return std::uint64_t{err_badobject};
    const auto root=vp->camera?scene_root(vp->camera):nullptr;
    // 背景深度表面要寫入 CPU 深度緩衝：先把 GPU 內容讀回，之後這個裝置改用 CPU 點陣化。
    if((flags&2U) && root && root->background_depth_surface && d->gpu)release_gpu(*d);
    auto s=scene_for(c,*vp,*d,root);
    const auto background=root?root->background:0xff000000U;
    if(flags&1U){
        raster::clear(s.target,true,background,false);
        if(root && root->background_image && !root->background_image->image.pixels.empty())
            raster::blit_scaled(s.target,root->background_image->image.pixels.data(),root->background_image->image.width,root->background_image->image.height);
    }
    if(flags&2U){
        raster::clear(s.target,false,0,true);
        if(root && root->background_depth_surface){
            // 背景深度表面：以其整數深度值（依位元深度正規化）作為初始深度。
            Image image;std::vector<std::uint32_t> raw;
            const auto surface=root->background_depth_surface;
            SurfaceInfo info;
            if(!failed(co_await describe_surface(c,surface,info)) && !failed(co_await read_surface(c,surface,image,&raw)) && !raw.empty()){
                const double max=info.bits>=32?4294967295.0:static_cast<double>((1ULL<<std::max(1U,info.bits))-1ULL);
                for(int y=s.target.y0;y<s.target.y1;++y)for(int x=s.target.x0;x<s.target.x1;++x){
                    const int sx=(x-s.target.x0)*image.width/std::max(1,s.target.x1-s.target.x0),sy=(y-s.target.y0)*image.height/std::max(1,s.target.y1-s.target.y0);
                    if(sx<0 || sy<0 || sx>=image.width || sy>=image.height)continue;
                    d->depth[static_cast<std::size_t>(y)*d->width+static_cast<std::size_t>(x)]=static_cast<float>(raw[static_cast<std::size_t>(sy)*static_cast<std::size_t>(image.width)+static_cast<std::size_t>(sx)]/max);
                }
            }
        }
    }
    add_dirty(*d,*vp);
    co_return std::uint64_t{ok};
}
// 使用者視覺物件回呼：int (CDECL*)(IDirect3DRMUserVisual*, void*, D3DRMUSERVISUALREASON, IDirect3DRMDevice*, IDirect3DRMViewport*)。
Task call_user_visual(Ctx& c,std::shared_ptr<Object> visual,std::shared_ptr<Device> d,std::shared_ptr<Viewport> vp,std::uint32_t reason){
    const auto& u=static_cast<const UserVisual&>(*visual);
    if(!u.callback)co_return std::uint64_t{0};
    const auto r=co_await invoke({u.callback,{pointer_of(c,*visual,0U),u.context,reason,pointer_of(c,*d,0U),pointer_of(c,*vp,0U)},0});
    co_return r&0xffffffffULL;
}
Task render_viewport(Ctx& c,std::shared_ptr<Viewport> vp,std::shared_ptr<Frame> frame){
    const auto d=vp->device;
    if(!d || !vp->initialized || d->color.empty())co_return std::uint64_t{err_badobject};
    if(!vp->camera)co_return std::uint64_t{err_badobject};
    const auto root=scene_root(frame);
    // 先處理使用者視覺物件（回呼可能修改場景），再繪製其餘物件。
    const auto visits=visuals_under(frame,frame_render_enable);
    for(std::size_t i=0;i<visits.size();++i){
        if(visits[i].visual.object->kind!=Kind::UserVisual)continue;
        const auto object=visits[i].visual.object;
        if(co_await call_user_visual(c,object,d,vp,0))(void)co_await call_user_visual(c,object,d,vp,1);
    }
    if(d->color.empty())co_return std::uint64_t{err_badobject};
    auto s=scene_for(c,*vp,*d,root);
    const auto drawn=visuals_under(frame,frame_render_enable);
    for(const auto& visit:drawn){
        if(visit.visual.object->kind==Kind::UserVisual)continue;
        draw_visual(s,visit_state(c,s,visit),visit.visual.object,0);
    }
    flush_transparent(s);
    d->triangles+=s.triangles;
    add_dirty(*d,*vp);
    if(d->target==Device::Target::Surface)(void)co_await present(c,d);
    co_return std::uint64_t{ok};
}
// 裝置更新：先通知 Update 回呼（已繪製的區域），再呈現。
Task update_device(Ctx& c,std::shared_ptr<Device> d){
    if(!d->initialized)co_return std::uint64_t{err_badobject};
    const auto rects=d->dirty.empty()?std::vector<std::array<std::int32_t,4>>{{0,0,static_cast<std::int32_t>(d->width),static_cast<std::int32_t>(d->height)}}:d->dirty;
    const auto callbacks=d->updates;
    if(!callbacks.empty()){
        Temp list(c,rects.size()*16);
        for(std::size_t i=0;i<rects.size();++i)for(unsigned k=0;k<4;++k)c.put32(list.at()+i*16+k*4,static_cast<std::uint32_t>(rects[i][k]));
        for(const auto& u:callbacks)(void)co_await invoke({u.callback,{pointer_of(c,*d,0U),u.context,rects.size(),list.at()},0});
    }
    d->dirty.clear();
    (void)co_await present(c,d);
    co_return std::uint64_t{ok};
}

// ---- 視埠挑選 ----
std::vector<Picked> pick_viewport(const Ctx& c,const Viewport& vp,std::int32_t x,std::int32_t y){
    const auto view=view_of(vp);
    const float nx=(static_cast<float>(x-view.x)+0.5f)/static_cast<float>(view.w)*2-1,ny=1-(static_cast<float>(y-view.y)+0.5f)/static_cast<float>(view.h)*2;
    const float px=(nx*(view.r-view.l)+(view.r+view.l))*0.5f,py=(ny*(view.t-view.b)+(view.t+view.b))*0.5f;
    const float zsign=view.right_handed?-1.0f:1.0f;
    Vec origin,direction;
    if(view.ortho){origin=vec(px,py,0);direction=vec(0,0,zsign);}
    else{origin=vec(0,0,0);direction=rm_unit(vec(px,py,zsign));}
    const auto o=transform_point(view.camera_world,origin),dir=transform_direction(view.camera_world,direction);
    auto picks=pick_ray(c,scene_root(vp.camera),identity(),o,dir,0,0);
    std::erase_if(picks,[&](const Picked& p){
        const auto s=to_screen(view,p.position);
        return s[3]<=0 || s[2]/s[3]<0 || s[2]/s[3]>1;
    });
    for(auto& p:picks){const auto s=to_screen(view,p.position);p.position=vec(s[0]/s[3],s[1]/s[3],s[2]/s[3]);}
    return picks;
}

std::optional<std::uint64_t> device_method(Ctx& c){
    if(c.self->kind!=Kind::Device)return std::nullopt;
    auto& d=static_cast<Device&>(*c.self);
    const auto m=c.method;
    if(m=="Init"){need(!d.initialized,err_badobject);size_device(d,c.u(1),c.u(2));d.target=Device::Target::Memory;return ok;}
    if(m=="AddUpdateCallback"){need(c.arg(1)!=0,err_badvalue);d.updates.push_back({c.arg(1),c.arg(2)});return ok;}
    if(m=="DeleteUpdateCallback"){
        const auto it=std::find_if(d.updates.begin(),d.updates.end(),[&](const Device::Update& u){return u.callback==c.arg(1) && u.context==c.arg(2);});
        if(it!=d.updates.end())d.updates.erase(it);
        return ok;
    }
    if(m=="SetBufferCount"){need(c.u(1)>=1 && c.u(1)<=3,err_badvalue);d.buffer_count=c.u(1);return ok;}
    if(m=="GetBufferCount")return d.buffer_count;
    if(m=="SetDither"){d.dither=c.u(1)!=0;return ok;}
    if(m=="GetDither")return d.dither?1U:0U;
    if(m=="SetShades"){const auto v=c.u(1);need(v && !(v&(v-1)),err_badvalue);d.shades=v;return ok;}
    if(m=="GetShades")return d.shades;
    if(m=="SetQuality"){
        const auto q=c.u(1);
        need((q&7U)<=2 && (q>>3&7U)<=1 && (q>>6&7U)<=2 && (q>>9)==0,err_badvalue);
        d.quality=q;return ok;
    }
    if(m=="GetQuality")return d.quality;
    if(m=="SetTextureQuality"){need(c.u(1)<=5,err_badvalue);d.texture_quality=c.u(1);return ok;}
    if(m=="GetTextureQuality")return d.texture_quality;
    if(m=="SetRenderMode"){need((c.u(1)&~0x3bU)==0,err_badvalue);d.render_mode=c.u(1);return ok;}
    if(m=="GetRenderMode")return d.render_mode;
    if(m=="GetHeight")return d.height;
    if(m=="GetWidth")return d.width;
    if(m=="GetTrianglesDrawn")return d.triangles;
    if(m=="GetWireframeOptions")return 1U; // D3DRMWIREFRAME_CULL
    if(m=="GetColorModel")return d.color_model;
    if(m=="GetViewports"){
        need(c.arg(1)!=0,err_badvalue);
        std::vector<Ref> items;
        const unsigned slot=0U; // IDirect3DRMViewportArray::GetElement 一律傳回 IDirect3DRMViewport
        std::erase_if(d.viewports,[](const std::weak_ptr<Object>& w){return w.expired();});
        for(const auto& w:d.viewports)if(auto v=w.lock())items.push_back({v,slot});
        c.put(c.arg(1),make_array(c,Kind::ViewportArray,std::move(items),root_of(c,d)));
        return ok;
    }
    if(m=="FindPreferredTextureFormat"){
        const auto depths=c.u(1),flags=c.u(2);const auto pf=c.arg(3);
        need(pf!=0,err_badvalue);
        need((flags&3U)!=3U && (flags&0xcU)!=0xcU,err_badvalue);
        std::array<std::uint32_t,8> f{32,0x40,0,0,0,0,0,0};
        const bool alpha=(flags&1U)!=0;
        if(flags&4U){
            if(!(depths&0x800U))return err_badvalue;
            f[1]=0x20;f[3]=8; // DDPF_PALETTEINDEXED8
        }else if((depths&0x100U) || (alpha && !(depths&0x400U))){
            if(!(depths&0x100U))return err_badvalue;
            f[3]=32;f[4]=0xff0000;f[5]=0xff00;f[6]=0xff;if(alpha){f[1]|=1U;f[7]=0xff000000U;}
        }else if(depths&0x400U){
            f[3]=16;
            if(alpha){f[1]|=1U;f[4]=0x0f00;f[5]=0x00f0;f[6]=0x000f;f[7]=0xf000;}
            else{f[4]=0xf800;f[5]=0x07e0;f[6]=0x001f;}
        }else if(depths&0x200U){f[3]=24;f[4]=0xff0000;f[5]=0xff00;f[6]=0xff;}
        else return err_badvalue;
        for(unsigned i=0;i<8;++i)c.put32(pf+i*4,f[i]);
        return ok;
    }
    if(m=="RenderStateChange" || m=="LightStateChange"){
        (m=="RenderStateChange"?d.render_states:d.light_states)[c.u(1)]=c.u(2);
        // 常用狀態套用到繪製：FILLMODE、SHADEMODE 改變品質。
        if(m=="RenderStateChange"){
            if(c.u(1)==8 && c.u(2)>=1 && c.u(2)<=3)d.quality=(d.quality&~0x1c0U)|((c.u(2)-1U)<<6);
            if(c.u(1)==9 && c.u(2)>=1 && c.u(2)<=3)d.quality=(d.quality&~7U)|(c.u(2)==1?0U:c.u(2)==2?1U:2U);
        }
        return ok;
    }
    if(m=="SetStateChangeOptions"){
        need(c.u(1)<=1,err_badvalue);
        need((c.u(3)&~0x7U)==0,err_badvalue);
        (c.u(1)==0?d.state_change_render:d.state_change_light)[c.u(2)]=c.u(3);
        return ok;
    }
    if(m=="GetStateChangeOptions"){
        need(c.u(1)<=1 && c.arg(3)!=0,err_badvalue);
        const auto& table=c.u(1)==0?d.state_change_render:d.state_change_light;
        const auto found=table.find(c.u(2));
        c.put32(c.arg(3),found==table.end()?0U:found->second);
        return ok;
    }
    return std::nullopt;
}
Task device_async(Ctx& c){
    const auto d=std::static_pointer_cast<Device>(c.self);
    const auto m=c.method;
    if(m=="InitFromClipper")co_return co_await init_from_clipper(c,d,c.arg(1),c.u(3),c.u(4));
    if(m=="InitFromSurface")co_return co_await init_from_surface(c,d,c.arg(2),c.arg(3));
    if(m=="InitFromD3D")co_return co_await init_from_d3d(c,d,c.arg(1),c.arg(2),1);
    if(m=="InitFromD3D2")co_return co_await init_from_d3d(c,d,c.arg(1),c.arg(2),2);
    if(m=="Update")co_return co_await update_device(c,d);
    if(m=="GetDirect3DDevice" || m=="GetDirect3DDevice2"){
        need(c.arg(1)!=0,err_badvalue);
        const unsigned want=m=="GetDirect3DDevice2"?2U:1U;
        if(!d->d3d_device || d->d3d_version!=want){c.put(c.arg(1),0);co_return std::uint64_t{err_baddevice};}
        (void)co_await com_add_ref(c,d->d3d_device);
        c.put(c.arg(1),d->d3d_device);
        co_return std::uint64_t{ok};
    }
    co_return std::uint64_t{e_notimpl};
}

std::uint32_t init_viewport(Ctx& c,const std::shared_ptr<Viewport>& v,std::uint64_t device_ptr,std::uint64_t camera_ptr,std::uint32_t x,std::uint32_t y,std::uint32_t width,std::uint32_t height){
    need(!v->initialized,err_badobject);
    const auto device=object_as<Device>(c,device_ptr,{Kind::Device});need(device!=nullptr,err_badvalue);
    const auto camera=frame_at(c,camera_ptr);need(camera!=nullptr,err_badvalue);
    need(device->initialized,err_badobject);
    need(static_cast<std::uint64_t>(x)+width<=device->width && static_cast<std::uint64_t>(y)+height<=device->height,err_badvalue);
    v->device=device;v->camera=camera;v->x=static_cast<std::int32_t>(x);v->y=static_cast<std::int32_t>(y);v->width=width;v->height=height;v->initialized=true;
    std::erase_if(device->viewports,[](const std::weak_ptr<Object>& w){return w.expired();});
    device->viewports.push_back(v);
    sync(c,*v);
    return ok;
}
std::optional<std::uint64_t> viewport_method(Ctx& c){
    if(c.self->kind!=Kind::Viewport)return std::nullopt;
    auto& v=static_cast<Viewport&>(*c.self);
    const auto m=c.method;
    const auto positive=[&](float& field){need(c.f(1)>0,err_badvalue);field=c.f(1);v.touch();return std::uint64_t{ok};};
    if(m=="Init")return init_viewport(c,std::static_pointer_cast<Viewport>(c.self),c.arg(1),c.arg(2),c.u(3),c.u(4),c.u(5),c.u(6));
    if(!v.initialized)return err_badobject;
    if(m=="SetFront")return positive(v.front);
    if(m=="SetBack")return positive(v.back);
    if(m=="SetField")return positive(v.field);
    if(m=="GetFront"){c.float_return=v.front;return 0;}
    if(m=="GetBack"){c.float_return=v.back;return 0;}
    if(m=="GetField"){c.float_return=v.field;return 0;}
    if(m=="SetUniformScaling"){v.uniform_scaling=c.u(1)!=0;return ok;}
    if(m=="GetUniformScaling")return v.uniform_scaling?1U:0U;
    if(m=="SetCamera"){v.camera=need_frame(c,c.arg(1));sync(c,v);return ok;}
    if(m=="GetCamera"){need(c.arg(1)!=0,err_badvalue);return give(c,c.arg(1),v.camera,c.version>=2?2U:0U);}
    if(m=="GetDevice"){need(c.arg(1)!=0,err_badvalue);return give(c,c.arg(1),v.device,c.version>=2?2U:0U);}
    if(m=="SetProjection"){need(c.u(1)<=3,err_badvalue);v.projection=c.u(1);return ok;}
    if(m=="GetProjection")return v.projection;
    if(m=="SetPlane"){v.left=c.f(1);v.right=c.f(2);v.bottom=c.f(3);v.top=c.f(4);v.plane_set=true;v.touch();return ok;}
    if(m=="GetPlane"){
        for(unsigned i=1;i<=4;++i)need(c.arg(i)!=0,err_badvalue);
        const auto p=plane_of(v);
        for(unsigned i=0;i<4;++i)c.putf(c.arg(i+1),p[i]);
        return ok;
    }
    if(m=="GetX")return static_cast<std::uint32_t>(v.x);
    if(m=="GetY")return static_cast<std::uint32_t>(v.y);
    if(m=="GetWidth")return v.width;
    if(m=="GetHeight")return v.height;
    if(m=="Configure"){
        need(v.device!=nullptr,err_badobject);
        need(c.i32(1)>=0 && c.i32(2)>=0 && static_cast<std::uint64_t>(c.u(1))+c.u(3)<=v.device->width && static_cast<std::uint64_t>(c.u(2))+c.u(4)<=v.device->height,err_badvalue);
        v.x=c.i32(1);v.y=c.i32(2);v.width=c.u(3);v.height=c.u(4);return ok;
    }
    if(m=="ForceUpdate"){
        need(v.device!=nullptr,err_badobject);
        need(c.u(1)<=c.u(3) && c.u(2)<=c.u(4),err_badvalue);
        if(v.device->dirty.size()<256)v.device->dirty.push_back({c.i32(1),c.i32(2),c.i32(3),c.i32(4)});
        return ok;
    }
    if(m=="Transform"){
        need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);
        const auto s=to_screen(view_of(v),c.getv(c.arg(2)));
        for(unsigned i=0;i<4;++i)c.putf(c.arg(1)+i*4,s[i]);
        return ok;
    }
    if(m=="InverseTransform"){
        need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);
        std::array<float,4> s{};for(unsigned i=0;i<4;++i)s[i]=c.getf(c.arg(2)+i*4);
        const auto p=from_screen(view_of(v),s);need(p.has_value(),err_badvalue);
        c.putv(c.arg(1),*p);return ok;
    }
    if(m=="TransformVectors" || m=="InverseTransformVectors"){
        const auto count=c.u(1);
        need(c.arg(2)!=0 && c.arg(3)!=0 && count<=(1U<<20),err_badvalue);
        const auto view=view_of(v);
        for(std::uint32_t i=0;i<count;++i){
            if(m=="TransformVectors"){
                const auto s=to_screen(view,c.getv(c.arg(3)+i*12U));
                for(unsigned k=0;k<4;++k)c.putf(c.arg(2)+i*16U+k*4,s[k]);
            }else{
                std::array<float,4> s{};for(unsigned k=0;k<4;++k)s[k]=c.getf(c.arg(3)+i*16U+k*4);
                const auto p=from_screen(view,s);need(p.has_value(),err_badvalue);
                c.putv(c.arg(2)+i*12U,*p);
            }
        }
        return ok;
    }
    if(m=="Pick"){
        need(c.arg(3)!=0,err_badvalue);
        auto picks=pick_viewport(c,v,c.i32(1),c.i32(2));
        auto array=std::make_shared<Array>(Kind::PickedArray);
        array->picks=std::move(picks);
        register_object(c,array,root_of(c,v));sync(c,*array);
        c.put(c.arg(3),pointer_of(c,*array,0U));
        return ok;
    }
    if(m=="GetDirect3DViewport"){need(c.arg(1)!=0,err_badvalue);c.put(c.arg(1),0);return err_baddevice;}
    return std::nullopt;
}
Task viewport_async(Ctx& c){
    const auto v=std::static_pointer_cast<Viewport>(c.self);
    const auto m=c.method;
    if(!v->initialized)co_return std::uint64_t{err_badobject};
    if(m=="Clear")co_return co_await clear_viewport(c,v,c.version>=2?c.u(1):3U);
    if(m=="Render"){
        const auto frame=frame_at(c,c.arg(1));
        if(!frame)co_return std::uint64_t{err_badobject};
        co_return co_await render_viewport(c,v,frame);
    }
    co_return std::uint64_t{e_notimpl};
}

// ---- 貼圖表面 ----
Task texture_async(Ctx& c){
    const auto t=std::static_pointer_cast<Texture>(c.self);
    const auto m=c.method;
    if(m=="InitFromSurface"){
        if(t->initialized)co_return std::uint64_t{err_badobject};
        if(!c.arg(1))co_return std::uint64_t{err_badvalue};
        Image image;
        const auto hr=co_await read_surface(c,c.arg(1),image,nullptr);
        if(failed(hr))co_return hr;
        t->image=std::move(image);t->surface=c.arg(1);t->initialized=true;++t->generation;t->touch();
        (void)co_await com_add_ref(c,t->surface);
        co_return std::uint64_t{ok};
    }
    if(m=="GetSurface"){
        if(!c.arg(2))co_return std::uint64_t{err_badvalue};
        c.put(c.arg(2),0);
        if(!t->surface)co_return std::uint64_t{err_notcreatedfromdds};
        (void)co_await com_add_ref(c,t->surface);
        c.put(c.arg(2),t->surface);
        co_return std::uint64_t{ok};
    }
    if(m=="Changed"){
        // 表面貼圖：重新讀取表面內容。
        Image image;
        const auto hr=co_await read_surface(c,t->surface,image,nullptr);
        if(!failed(hr))t->image=std::move(image);
        ++t->generation;t->touch();
        co_return std::uint64_t{ok};
    }
    co_return std::uint64_t{e_notimpl};
}

// 物件銷毀前放開客體 COM 參考與配置的客體記憶體。
Task release_external(Ctx& c,std::shared_ptr<Object> o){
    switch(o->kind){
    case Kind::Device:{
        auto& d=static_cast<Device&>(*o);
        const auto clipper=d.clipper,surface=d.surface,ddraw=d.ddraw,d3d=d.d3d,device=d.d3d_device;
        d.clipper=d.surface=d.ddraw=d.d3d=d.d3d_device=0;
        if(d.bits){c.h.release(d.bits);d.bits=0;d.bits_size=0;}
        (void)co_await com_release(c,clipper);(void)co_await com_release(c,surface);(void)co_await com_release(c,ddraw);
        (void)co_await com_release(c,device);(void)co_await com_release(c,d3d);
        break;
    }
    case Kind::Texture:{
        auto& t=static_cast<Texture&>(*o);
        release_texture_memory(c,t);
        const auto surface=t.surface;t.surface=0;
        (void)co_await com_release(c,surface);
        break;
    }
    case Kind::Frame:{
        auto& f=static_cast<Frame&>(*o);
        const auto surface=f.background_depth_surface;f.background_depth_surface=0;
        (void)co_await com_release(c,surface);
        break;
    }
    default:break;
    }
    co_return std::uint64_t{0};
}
}
}
