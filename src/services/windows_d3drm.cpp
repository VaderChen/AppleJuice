// Direct3D Retained Mode（d3drm.dll 的 Direct3DRMCreate 與其傳回的整組 COM 物件）。
// - 每個物件配置一個客體區塊，內含各介面版本的 vtable 指標槽（例如 Frame／Frame2／Frame3／Object2），介面指標＝區塊＋槽×指標大小；
//   方法表由 d3drm_interfaces.inc（依 mingw-w64 標頭產生）建立，宿主依介面名稱與方法名稱分派。
// - 參考計數以物件為單位。物件之間的持有關係由 d3drm::references 列出，每次修改後與上次的持有集合比對增減計數；
//   計數歸零的物件排入銷毀佇列，在本次呼叫結束前依序呼叫客體的銷毀回呼，再釋放其持有的物件與客體區塊。
// - 場景模型與幾何運算在 d3drm_scene.*；點陣化與呈現在 d3drm_raster.*（以裁剪器的視窗或 DirectDraw 表面呈現）。
// - 浮點參數：x64 前四個位置取 XMM，其餘與 x86 都取堆疊槽的低 32 位元；D3DVALUE 回傳值 x86 推入 x87、x64 放 XMM0。
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_runtime.hpp"
#include "x64arm/x87_fp.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "d3drm_scene.hpp"
#include "d3drm_raster.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
extern "C" {
#include "softfloat.h"
}

namespace x64arm {
namespace d3drm {
namespace {
struct InterfaceRow {std::string_view iface,method;unsigned argc;std::uint32_t floats;char ret;};
constexpr InterfaceRow interface_rows[]{
#include "d3drm_interfaces.inc"
};
struct RawGuid {std::uint32_t a;std::uint16_t b,c;std::uint8_t d[8];};
struct GuidRow {std::string_view name;RawGuid g;};
constexpr GuidRow guid_rows[]{
#include "d3drm_guids.inc"
};
using Guid=std::array<std::uint8_t,16>;
Guid bytes_of(const RawGuid& g){
    Guid r{};
    for(unsigned i=0;i<4;++i)r[i]=static_cast<std::uint8_t>(g.a>>(8*i));
    r[4]=static_cast<std::uint8_t>(g.b);r[5]=static_cast<std::uint8_t>(g.b>>8);r[6]=static_cast<std::uint8_t>(g.c);r[7]=static_cast<std::uint8_t>(g.c>>8);
    for(unsigned i=0;i<8;++i)r[8+i]=g.d[i];
    return r;
}
std::optional<Guid> guid_named(std::string_view name){
    for(const auto& row:guid_rows)if(row.name==name)return bytes_of(row.g);
    return std::nullopt;
}
constexpr Guid iid_unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};

constexpr std::uint32_t ok=0,e_nointerface=0x80004002U,e_pointer=0x80004003U,e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_notimpl=0x80004001U;
constexpr std::uint32_t class_e_noaggregation=0x80040110U;
constexpr std::uint32_t rmerr(unsigned code){return 0x88760000U|code;}
const std::uint32_t err_badobject=rmerr(781),err_faceused=rmerr(784),err_notfound=rmerr(785),
    err_filenotfound=rmerr(787),err_badfile=rmerr(788),err_baddevice=rmerr(789),err_badvalue=rmerr(790),err_boxnotset=rmerr(804),
    err_badpmdata=rmerr(805),err_clientnotregistered=rmerr(806),err_notcreatedfromdds=rmerr(807),err_nosuchkey=rmerr(808),
    err_incompatablekey=rmerr(809);
struct Failure {std::uint32_t code;};
void need(bool condition,std::uint32_t code){if(!condition)throw Failure{code};}

// Direct3DRM 本身：搜尋路徑、預設貼圖參數、選項與已登錄的用戶端。
struct Root final:Object {
    Root():Object(Kind::Rm){}
    std::string search_path;
    std::uint32_t texture_colors{8},texture_shades{16},options{1}; // D3DRMOPTIONS_RIGHTHANDED=1? 預設為左手（見 SetOptions）
    std::map<Guid,std::uint32_t> clients;std::uint32_t next_client{1};
    std::vector<std::weak_ptr<Object>> created;
};

// 物件各介面槽（第 0 槽是 QueryInterface IUnknown／IDirect3DRMObject 的回傳）。
const std::vector<std::string_view>& slots_of(const Object& o){
    static const std::map<Kind,std::vector<std::string_view>> table{
        {Kind::Rm,{"IDirect3DRM","IDirect3DRM2","IDirect3DRM3"}},
        {Kind::Frame,{"IDirect3DRMFrame","IDirect3DRMFrame2","IDirect3DRMFrame3","IDirect3DRMObject2"}},
        {Kind::Mesh,{"IDirect3DRMMesh","IDirect3DRMObject2"}},
        {Kind::MeshBuilder,{"IDirect3DRMMeshBuilder","IDirect3DRMMeshBuilder2","IDirect3DRMMeshBuilder3","IDirect3DRMObject2"}},
        {Kind::Face,{"IDirect3DRMFace","IDirect3DRMFace2","IDirect3DRMObject2"}},
        {Kind::Light,{"IDirect3DRMLight","IDirect3DRMObject2"}},
        {Kind::Material,{"IDirect3DRMMaterial","IDirect3DRMMaterial2","IDirect3DRMObject2"}},
        {Kind::Texture,{"IDirect3DRMTexture","IDirect3DRMTexture2","IDirect3DRMTexture3","IDirect3DRMObject2"}},
        {Kind::Device,{"IDirect3DRMDevice","IDirect3DRMDevice2","IDirect3DRMDevice3","IDirect3DRMObject2"}},
        {Kind::Viewport,{"IDirect3DRMViewport","IDirect3DRMViewport2","IDirect3DRMObject2"}},
        {Kind::Animation,{"IDirect3DRMAnimation","IDirect3DRMAnimation2","IDirect3DRMObject2"}},
        {Kind::AnimationSet,{"IDirect3DRMAnimationSet","IDirect3DRMAnimationSet2","IDirect3DRMObject2"}},
        {Kind::Wrap,{"IDirect3DRMWrap","IDirect3DRMObject2"}},
        {Kind::UserVisual,{"IDirect3DRMUserVisual","IDirect3DRMObject2"}},
        {Kind::Shadow,{"IDirect3DRMShadow","IDirect3DRMShadow2","IDirect3DRMObject2"}},
        {Kind::ProgressiveMesh,{"IDirect3DRMProgressiveMesh","IDirect3DRMObject2"}},
        {Kind::ClippedVisual,{"IDirect3DRMClippedVisual","IDirect3DRMObject2"}},
        {Kind::FrameArray,{"IDirect3DRMFrameArray"}},{Kind::LightArray,{"IDirect3DRMLightArray"}},
        {Kind::VisualArray,{"IDirect3DRMVisualArray"}},{Kind::DeviceArray,{"IDirect3DRMDeviceArray"}},
        {Kind::ViewportArray,{"IDirect3DRMViewportArray"}},{Kind::FaceArray,{"IDirect3DRMFaceArray"}},
        {Kind::AnimationArray,{"IDirect3DRMAnimationArray"}},{Kind::ObjectArray,{"IDirect3DRMObjectArray"}},
        {Kind::PickedArray,{"IDirect3DRMPickedArray"}},{Kind::Picked2Array,{"IDirect3DRMPicked2Array"}},
    };
    // 插值器另有目標物件介面的記錄槽（rec:）。
    static const std::map<Kind,std::vector<std::string_view>> interpolators{
        {Kind::Frame,{"IDirect3DRMInterpolator","IDirect3DRMObject2","rec:IDirect3DRMFrame3"}},
        {Kind::Mesh,{"IDirect3DRMInterpolator","IDirect3DRMObject2","rec:IDirect3DRMMesh"}},
        {Kind::Light,{"IDirect3DRMInterpolator","IDirect3DRMObject2","rec:IDirect3DRMLight"}},
        {Kind::Material,{"IDirect3DRMInterpolator","IDirect3DRMObject2","rec:IDirect3DRMMaterial2"}},
        {Kind::Texture,{"IDirect3DRMInterpolator","IDirect3DRMObject2","rec:IDirect3DRMTexture3"}},
        {Kind::Viewport,{"IDirect3DRMInterpolator","IDirect3DRMObject2","rec:IDirect3DRMViewport2"}},
    };
    if(o.kind==Kind::Interpolator)return interpolators.at(static_cast<const Interpolator&>(o).target);
    return table.at(o.kind);
}
bool visual_kind(Kind k){
    return k==Kind::Frame || k==Kind::Mesh || k==Kind::MeshBuilder || k==Kind::Texture || k==Kind::UserVisual || k==Kind::Shadow ||
           k==Kind::ProgressiveMesh || k==Kind::ClippedVisual;
}
std::string_view class_name(const Object& o){
    switch(o.kind){
    case Kind::Frame:return "Frame";case Kind::Mesh:return "Mesh";case Kind::MeshBuilder:return "Builder";case Kind::Face:return "Face";
    case Kind::Light:return "Light";case Kind::Material:return "Material";case Kind::Texture:return "Texture";case Kind::Device:return "Device";
    case Kind::Viewport:return "Viewport";case Kind::Animation:return "Animation";case Kind::AnimationSet:return "AnimationSet";
    case Kind::Wrap:return "Wrap";case Kind::UserVisual:return "UserVisual";case Kind::Shadow:return "Shadow";
    case Kind::ProgressiveMesh:return "ProgressiveMesh";case Kind::ClippedVisual:return "ClippedVisual";
    case Kind::Interpolator:
        switch(static_cast<const Interpolator&>(o).target){
        case Kind::Frame:return "FrameInterpolator";case Kind::Mesh:return "MeshInterpolator";case Kind::Light:return "LightInterpolator";
        case Kind::Material:return "MaterialInterpolator";case Kind::Texture:return "TextureInterpolator";default:return "ViewportInterpolator";
        }
    default:return "Direct3DRM";
    }
}
}

// 宿主服務的掛鉤（WindowsServices 的私有成員經此提供）。
struct Hooks {
    std::function<std::uint64_t(std::uint64_t)> allocate;
    std::function<void(std::uint64_t)> release;
    std::function<std::uint64_t(std::string_view,std::string_view)> resolve;
    std::function<std::uint64_t(std::string_view,std::string_view,std::vector<std::uint64_t>)> service;
    std::function<std::string(std::uint64_t,std::size_t)> ansi;
    std::function<std::optional<std::vector<std::uint8_t>>(const std::string&)> read_file;
    std::function<bool(const std::string&,const std::string&)> write_file;
    std::function<std::optional<std::vector<std::uint8_t>>(std::uint64_t,std::uint64_t,std::uint64_t)> resource;
};
}

struct D3drmState {
    std::map<std::uint64_t,std::shared_ptr<d3drm::Object>> blocks;
    std::map<std::string,std::uint64_t,std::less<>> vtables;
    std::map<const d3drm::Object*,std::weak_ptr<d3drm::Object>> creator;
    std::map<const d3drm::Object*,std::map<std::uint32_t,std::uint64_t>> client_data;
    std::deque<std::shared_ptr<d3drm::Object>> pending;
    std::uint64_t ticks{};
};

namespace d3drm {
namespace {
// 一次方法呼叫的環境。
struct Ctx {
    Ctx(D3drmState& shared,Hooks& hooks,GuestState& guest,GuestMemory& mem):s(shared),h(hooks),state(guest),memory(mem){}
    D3drmState& s;Hooks& h;GuestState& state;GuestMemory& memory;
    bool x86{};unsigned unit{};std::uint8_t bits{};
    std::string_view iface,method;unsigned version{};bool recording{};
    std::vector<std::uint64_t> a;std::vector<float> fl;
    std::shared_ptr<Object> self;unsigned slot{};
    std::optional<float> float_return;
    std::uint64_t arg(unsigned i)const{return i<a.size()?a[i]:0;}
    std::uint32_t u(unsigned i)const{return static_cast<std::uint32_t>(arg(i));}
    std::int32_t i32(unsigned i)const{return static_cast<std::int32_t>(u(i));}
    float f(unsigned i)const{return i<fl.size()?fl[i]:0.0f;}
    void put(std::uint64_t p,std::uint64_t v)const{memory.store(GuestAddress{p},bits,v);}
    std::uint64_t get(std::uint64_t p)const{return memory.load(GuestAddress{p},bits);}
    void put32(std::uint64_t p,std::uint32_t v)const{memory.store(GuestAddress{p},32,v);}
    std::uint32_t get32(std::uint64_t p)const{return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));}
    float getf(std::uint64_t p)const{return std::bit_cast<float>(get32(p));}
    void putf(std::uint64_t p,float v)const{put32(p,std::bit_cast<std::uint32_t>(v));}
    Vec getv(std::uint64_t p)const{return vec(getf(p),getf(p+4),getf(p+8));}
    void putv(std::uint64_t p,Vec v)const{putf(p,v.x);putf(p+4,v.y);putf(p+8,v.z);}
    Mat getm(std::uint64_t p)const{Mat m{};for(int r=0;r<4;++r)for(int c=0;c<4;++c)m.m[r][c]=getf(p+static_cast<std::uint64_t>((r*4+c)*4));return m;}
    void putm(std::uint64_t p,const Mat& m)const{for(int r=0;r<4;++r)for(int c=0;c<4;++c)putf(p+static_cast<std::uint64_t>((r*4+c)*4),m.m[r][c]);}
    Guid guid(std::uint64_t p)const{Guid g{};memory.read(GuestAddress{p},g);return g;}
};

// ---- 物件表 ----
std::uint64_t vtable(Ctx& c,std::string_view slot_name){
    if(const auto found=c.s.vtables.find(slot_name);found!=c.s.vtables.end())return found->second;
    const bool rec=slot_name.starts_with("rec:");
    const auto iface=rec?slot_name.substr(4):slot_name;
    std::vector<std::string_view> methods;
    for(const auto& row:interface_rows)if(row.iface==iface)methods.push_back(row.method);
    need(!methods.empty(),err_badobject);
    const auto table=c.h.allocate(methods.size()*c.unit);need(table!=0,e_outofmemory);
    const std::string family=std::string(rec?"internal-d3drm-rec-":"internal-d3drm-")+std::string(iface);
    for(std::size_t i=0;i<methods.size();++i)c.put(table+i*c.unit,c.h.resolve(family,methods[i]));
    c.s.vtables.emplace(std::string(slot_name),table);
    return table;
}
std::uint64_t pointer_of(const Ctx& c,const Object& o,unsigned slot){return o.block+static_cast<std::uint64_t>(slot)*c.unit;}
std::uint64_t pointer_of(const Ctx& c,const Object& o,std::string_view iface){
    const auto& list=slots_of(o);
    for(unsigned i=0;i<list.size();++i)if(list[i]==iface)return pointer_of(c,o,i);
    return pointer_of(c,o,0U);
}
void add_ref(Object& o){if(o.refs<0xffffffffU)++o.refs;}
std::shared_ptr<Object> register_object(Ctx& c,std::shared_ptr<Object> o,const std::shared_ptr<Object>& root){
    need(c.s.blocks.size()<(1U<<20),e_outofmemory);
    const auto& list=slots_of(*o);
    const auto block=c.h.allocate(list.size()*c.unit);need(block!=0,e_outofmemory);
    for(std::size_t i=0;i<list.size();++i)c.put(block+i*c.unit,vtable(c,list[i]));
    o->block=block;o->refs=1;
    c.s.blocks.emplace(block,o);
    if(root){
        c.s.creator[o.get()]=root;
        // 由 IDirect3DRM 建立的物件（陣列與面除外）持有建立者的參考，finalize 時放開。
        if(root->kind==Kind::Rm && o->kind!=Kind::Rm && o->kind!=Kind::Face && o->kind<Kind::FrameArray)add_ref(*root);
        if(root->kind==Kind::Rm){auto& created=static_cast<Root&>(*root).created;
            std::erase_if(created,[](const std::weak_ptr<Object>& w){return w.expired();});created.push_back(o);}
    }
    return o;
}
// 介面指標 → 物件與槽。
std::optional<std::pair<std::shared_ptr<Object>,unsigned>> lookup(const Ctx& c,std::uint64_t p){
    if(!p)return std::nullopt;
    auto it=c.s.blocks.upper_bound(p);
    if(it==c.s.blocks.begin())return std::nullopt;
    --it;
    const auto offset=p-it->first;
    const auto count=slots_of(*it->second).size();
    if(offset%c.unit || offset/c.unit>=count)return std::nullopt;
    return std::pair{it->second,static_cast<unsigned>(offset/c.unit)};
}
template<class T> std::shared_ptr<T> object_as(const Ctx& c,std::uint64_t p,std::initializer_list<Kind> kinds){
    const auto found=lookup(c,p);
    if(!found)return nullptr;
    for(const auto k:kinds)if(found->first->kind==k)return std::static_pointer_cast<T>(found->first);
    return nullptr;
}
Ref ref_of(const Ctx& c,std::uint64_t p){
    const auto found=lookup(c,p);
    if(!found)return {};
    return {found->first,found->second};
}
std::shared_ptr<Frame> frame_at(const Ctx& c,std::uint64_t p){return object_as<Frame>(c,p,{Kind::Frame});}
std::shared_ptr<Root> root_of(const Ctx& c,const Object& o){
    if(o.kind==Kind::Rm)return nullptr;
    const auto found=c.s.creator.find(&o);
    if(found==c.s.creator.end())return nullptr;
    auto r=found->second.lock();
    return r && r->kind==Kind::Rm?std::static_pointer_cast<Root>(r):nullptr;
}

void release(Ctx& c,const std::shared_ptr<Object>& o){
    if(!o || !o->refs)return;
    if(--o->refs==0 && !o->destroying)c.s.pending.push_back(o);
}
// 依目前的持有關係調整被持有者的計數。
void sync(Ctx& c,Object& o){
    std::vector<std::shared_ptr<Object>> now;references(o,now);
    auto before=o.held;
    const auto less=[](const std::shared_ptr<Object>& x,const std::shared_ptr<Object>& y){return x.get()<y.get();};
    std::sort(now.begin(),now.end(),less);std::sort(before.begin(),before.end(),less);
    std::vector<std::shared_ptr<Object>> added,removed;
    std::set_difference(now.begin(),now.end(),before.begin(),before.end(),std::back_inserter(added),less);
    std::set_difference(before.begin(),before.end(),now.begin(),now.end(),std::back_inserter(removed),less);
    for(const auto& x:added)add_ref(*x);
    o.held=std::move(now);
    for(const auto& x:removed)release(c,x);
}
// 物件真正銷毀（銷毀回呼已執行）：放開持有的物件、解除結構關係、釋放客體區塊。
void finalize(Ctx& c,const std::shared_ptr<Object>& o){
    if(o->kind==Kind::Frame){
        auto& f=static_cast<Frame&>(*o);
        for(const auto& child:f.children)child->parent.reset();
        f.children.clear();f.visuals.clear();f.lights.clear();f.background_image.reset();f.texture.reset();f.material.reset();
        if(const auto parent=f.parent.lock()){std::erase(parent->children,std::static_pointer_cast<Frame>(o));}
    }
    if(o->kind==Kind::Face){
        auto& face=static_cast<FaceObject&>(*o);
        if(const auto owner=face.owner.lock();owner && face.index<owner->faces.size())owner->faces[face.index].object.reset();
    }
    auto held=std::move(o->held);o->held.clear();
    for(const auto& x:held)release(c,x);
    std::shared_ptr<Object> owner;
    if(const auto found=c.s.creator.find(o.get());found!=c.s.creator.end())owner=found->second.lock();
    if(owner && owner->kind==Kind::Rm && o->kind!=Kind::Rm && o->kind!=Kind::Face && o->kind<Kind::FrameArray)release(c,owner);
    c.s.blocks.erase(o->block);c.s.creator.erase(o.get());c.s.client_data.erase(o.get());
    c.h.release(o->block);o->block=0;
}

// ---- 字串與陣列 ----
std::uint32_t write_name(const Ctx& c,std::uint64_t size_ptr,std::uint64_t buffer,const std::string& text,bool optional_empty){
    need(size_ptr!=0,e_invalidarg);
    const auto required=text.empty() && optional_empty?0U:static_cast<std::uint32_t>(text.size()+1);
    const auto have=c.get32(size_ptr);
    if(buffer){
        need(have>=required,e_invalidarg);
        if(!text.empty()){std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);c.memory.write(GuestAddress{buffer},bytes);}
        else if(have)c.memory.store(GuestAddress{buffer},8,0);
    }
    c.put32(size_ptr,required);
    return ok;
}
std::uint64_t make_array(Ctx& c,Kind kind,std::vector<Ref> items,const std::shared_ptr<Object>& root){
    auto array=std::make_shared<Array>(kind);
    array->items=std::move(items);
    register_object(c,array,root);
    sync(c,*array);
    return pointer_of(c,*array,0U);
}
}

// ---- 參數與回呼 ----
namespace {
struct Callback {std::uint64_t target{};std::vector<std::uint64_t> args;std::uint32_t floats{};};
using Task=service_callback::Task<std::uint64_t>;
service_callback::BasicCall<std::uint64_t> invoke(Callback cb){
    GuestCallback spec{};spec.target=cb.target;spec.arguments=std::move(cb.args);spec.floating_arguments=cb.floats;
    return service_callback::call_native(std::move(spec));
}
// d3drm_device.inc：放開物件持有的客體 COM 參考與客體記憶體。
Task release_external(Ctx& c,std::shared_ptr<Object> o);
// 銷毀佇列：依序呼叫銷毀回呼（回呼參數：物件介面、內容），放開外部參考，再 finalize。
Task drain(Ctx& c){
    unsigned guard=0;
    while(!c.s.pending.empty() && guard++<(1U<<20)){
        const auto o=c.s.pending.front();c.s.pending.pop_front();
        // 排入後又被加回參考（例如 AddChild 先放開舊父框架再加入新父框架）的物件不銷毀。
        if(!o->block || o->refs || o->destroying)continue;
        o->destroying=true;
        const auto callbacks=o->destroy_callbacks;
        const auto self=pointer_of(c,*o,0U);
        for(const auto& [fn,ctx]:callbacks){if(!o->block)break;(void)co_await invoke({fn,{self,ctx}});}
        o->destroying=false;
        // 銷毀回呼中 AddRef 保留的物件繼續存在；回呼已呼叫過，不再重複。
        if(!o->block)continue;
        if(o->refs){o->destroy_callbacks.clear();continue;}
        o->destroying=true;
        (void)co_await release_external(c,o);
        o->destroying=false;
        if(!o->block || o->refs)continue;
        finalize(c,o);
    }
    co_return 0;
}
}
}

// 實作依物件種類分檔，與本檔共用上方的環境與輔助函式。
#include "d3drm_common.inc"
#include "d3drm_frame.inc"
#include "d3drm_mesh.inc"
#include "d3drm_misc.inc"
#include "d3drm_device.inc"
#include "d3drm_root.inc"

std::span<const WindowsServiceDescriptor> d3drm_service_descriptors(){
    static const std::vector<WindowsServiceDescriptor> rows=[]{
        static std::deque<std::string> names;
        std::vector<WindowsServiceDescriptor> out;
        out.push_back({"d3drm.dll","Direct3DRMCreate",1});
        static constexpr std::string_view recorded[]{"IDirect3DRMFrame3","IDirect3DRMMesh","IDirect3DRMLight","IDirect3DRMMaterial2","IDirect3DRMTexture3","IDirect3DRMViewport2"};
        std::string current;std::string_view family;
        for(const auto& row:d3drm::interface_rows){
            if(row.iface!=current){current=std::string(row.iface);names.push_back("internal-d3drm-"+current);family=names.back();}
            out.push_back({family,row.method,row.argc});
        }
        for(const auto iface:recorded){
            names.push_back("internal-d3drm-rec-"+std::string(iface));const std::string_view rec=names.back();
            for(const auto& row:d3drm::interface_rows)if(row.iface==iface)out.push_back({rec,row.method,row.argc});
        }
        return out;
    }();
    return rows;
}

namespace {
// FLOAT 回傳值：x86 推入 x87 ST(0)，x64 放 XMM0 低 32 位元。
void d3drm_float_result(GuestState& state,bool x86,float value){
    if(x86){
        const auto top=((state.x87_status>>11)+7U)&7U;
        const auto converted=f64_to_extF80({std::bit_cast<std::uint64_t>(static_cast<double>(value))});
        state.x87[top]={converted.signif,converted.signExp};
        state.x87_status=static_cast<std::uint16_t>((state.x87_status&~0x3800U)|(top<<11));
        state.x87_tag=static_cast<std::uint16_t>((state.x87_tag&~(3U<<(top*2)))|(x87_tag(state.x87[top])<<(top*2)));
    }else{
        const auto raw=std::bit_cast<std::uint32_t>(value);
        for(unsigned i=0;i<4;++i)state.xmm[0][i]=static_cast<std::uint8_t>(raw>>(8*i));
    }
}
}

std::optional<std::uint32_t> WindowsServices::invoke_d3drm(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!d3drm_)d3drm_=std::make_shared<D3drmState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(gs,m,service);
        const auto holder=d3drm_;
        d3drm::Hooks hooks;
        hooks.allocate=[this,&m](std::uint64_t size){const auto p=allocate_heap(m,std::max<std::uint64_t>(size,1));if(p)m.fill(GuestAddress{p},0,static_cast<std::size_t>(std::max<std::uint64_t>(size,1)));return p;};
        hooks.release=[this,&gs,&m](std::uint64_t p){if(p)(void)free_heap(m,p,gs);};
        // 介面家族名稱含大寫（internal-d3drm-IDirect3DRM…），resolve() 會先轉成小寫而找不到：先以原名取服務入口。
        hooks.resolve=[this](std::string_view family,std::string_view symbol){const auto stub=host_service_stub(family,symbol);return stub.value?stub.value:resolve(family,symbol).value;};
        hooks.service=[this,&gs,&m](std::string_view family,std::string_view symbol,std::vector<std::uint64_t> args){
            return nested_service(gs,m,family,symbol,std::span<const std::uint64_t>(args.data(),args.size()));};
        hooks.ansi=[&m](std::uint64_t p,std::size_t limit){return read_ansi(m,p,limit);};
        hooks.read_file=[this,&gs,&m](const std::string& path){return read_guest_file(gs,m,utf8_to_utf16_lossy(path),0,256U*1024U*1024U);};
        hooks.write_file=[this,&gs,&m](const std::string& path,const std::string& text){
            GuestScratch scratch(*this,m,gs);
            const auto name=scratch.text(utf8_to_utf16_lossy(path));const auto count=scratch.allocate(8);
            const auto data=scratch.allocate(std::max<std::size_t>(text.size(),1));
            if(!name || !count || !data)return false;
            m.write(GuestAddress{data},std::span(reinterpret_cast<const std::uint8_t*>(text.data()),text.size()));
            const auto file=nested_service(gs,m,"kernel32.dll","CreateFileW",{name,0x40000000U,0,0,2,0x80,0});
            if(!file || file==(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX))return false;
            const bool written=nested_service(gs,m,"kernel32.dll","WriteFile",{file,data,text.size(),count,0})!=0 && m.load(GuestAddress{count},32)==text.size();
            (void)nested_service(gs,m,"kernel32.dll","CloseHandle",{file});
            return written;
        };
        hooks.resource=[this,&gs,&m](std::uint64_t module,std::uint64_t name,std::uint64_t type)->std::optional<std::vector<std::uint8_t>>{
            const auto found=type?nested_service(gs,m,"kernel32.dll","FindResourceA",{module,name,type}):name;
            if(!found)return std::nullopt;
            const auto size=nested_service(gs,m,"kernel32.dll","SizeofResource",{module,found});
            const auto loaded=nested_service(gs,m,"kernel32.dll","LoadResource",{module,found});
            const auto data=loaded?nested_service(gs,m,"kernel32.dll","LockResource",{loaded}):0;
            if(!data || !size || size>256U*1024U*1024U)return std::nullopt;
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));m.read(GuestAddress{data},bytes);return bytes;
        };
        d3drm::Ctx c(*holder,hooks,gs,m);
        c.x86=x86_;c.unit=x86_?4U:8U;c.bits=static_cast<std::uint8_t>(c.unit*8);
        std::string_view family=service.family;
        c.method=service.symbol;
        std::uint32_t floats=0;char ret='h';
        if(family.starts_with("internal-d3drm-rec-")){c.recording=true;c.iface=family.substr(19);}
        else if(family.starts_with("internal-d3drm-"))c.iface=family.substr(15);
        if(!c.iface.empty())for(const auto& row:d3drm::interface_rows)if(row.iface==c.iface && row.method==c.method){floats=row.floats;ret=row.ret;break;}
        for(unsigned i=0;i<service.arguments;++i){
            const auto raw=call(i);c.a.push_back(raw);
            float value=0;
            if(floats&(1U<<i)){
                if(!x86_ && i<4){std::uint32_t bitsv=0;for(unsigned b=0;b<4;++b)bitsv|=std::uint32_t{gs.xmm[i][b]}<<(b*8);value=std::bit_cast<float>(bitsv);}
                else value=std::bit_cast<float>(static_cast<std::uint32_t>(raw));
            }
            c.fl.push_back(value);
        }
        if(!c.iface.empty()){
            const char last=c.iface.back();
            c.version=last>='2' && last<='9'?static_cast<unsigned>(last-'0'):1U;
        }
        std::uint64_t result=0;
        if(family=="d3drm.dll")result=co_await d3drm::create_root(c);
        else result=co_await d3drm::dispatch(c,ret);
        (void)co_await d3drm::drain(c);
        call.return_to(gs,result);
        if(c.float_return)d3drm_float_result(gs,x86_,*c.float_return);
        co_return std::nullopt;
    });
}
}
