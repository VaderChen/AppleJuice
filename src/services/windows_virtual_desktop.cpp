#include "x64arm/windows_services.hpp"
#include <array>
#include <map>

namespace x64arm {
// 虛擬桌面查詢（CLSID_VirtualDesktopManager）。macOS 桌面由宿主管理，客體只能查詢：視窗在宿主目前呈現的桌面時屬於「目前桌面」，
// 否則屬於另一個桌面；兩者以固定的識別碼區分，不把宿主的桌面識別碼交給客體。
// 參考：https://learn.microsoft.com/windows/win32/api/shobjidl_core/nn-shobjidl_core-ivirtualdesktopmanager
struct VirtualDesktopState {
    struct Object {bool factory{};std::uint32_t references{1};};
    std::map<std::uint64_t,Object> objects;
    std::uint64_t manager_table{},factory_table{};
};
namespace {
constexpr std::uint32_t no_interface=0x80004002U,pointer_error=0x80004003U,not_implemented=0x80004001U,access_denied=0x80070005U,
    invalid=0x80070057U,no_memory=0x8007000eU,no_aggregation=0x80040110U,class_not_registered=0x80040154U,not_initialized=0x800401f0U,
    element_not_found=0x8002802bU,unexpected=0x8000ffffU;
using Guid=std::array<std::uint8_t,16>;
constexpr Guid manager_clsid{0x86,0x90,0x50,0xaa,0xa9,0x5c,0x25,0x4c,0x8f,0x95,0x58,0x9d,0x3c,0x07,0xb4,0x8a};
constexpr Guid iid_unknown{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
constexpr Guid iid_factory{0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
constexpr Guid iid_manager{0xff,0x92,0xcd,0xa5,0xbe,0x29,0x4c,0x45,0x8d,0x04,0xd8,0x28,0x79,0xfb,0x3f,0x1b};
constexpr Guid current_desktop{0x6b,0x1d,0x52,0x8e,0x40,0xa7,0x3c,0x4f,0x9a,0x21,0x5e,0x07,0xc4,0x9d,0x18,0x01};
constexpr Guid other_desktop{0x6b,0x1d,0x52,0x8e,0x40,0xa7,0x3c,0x4f,0x9a,0x21,0x5e,0x07,0xc4,0x9d,0x18,0x02};
constexpr WindowsServiceDescriptor manager_methods[]{
    {"internal-virtual-desktop","QueryInterface",3},{"internal-virtual-desktop","AddRef",1},{"internal-virtual-desktop","Release",1},
    {"internal-virtual-desktop","IsWindowOnCurrentVirtualDesktop",3},{"internal-virtual-desktop","GetWindowDesktopId",3},
    {"internal-virtual-desktop","MoveWindowToDesktop",3},
};
constexpr WindowsServiceDescriptor factory_methods[]{
    {"internal-virtual-desktop","QueryInterface",3},{"internal-virtual-desktop","AddRef",1},{"internal-virtual-desktop","Release",1},
    {"internal-virtual-desktop","CreateInstance",4},{"internal-virtual-desktop","LockServer",2},
};
Guid read_guid(const GuestMemory& memory,std::uint64_t address){Guid value{};memory.read(GuestAddress{address},value);return value;}
}
std::span<const WindowsServiceDescriptor> virtual_desktop_service_descriptors(){
    static const auto descriptors=[]{
        std::vector<WindowsServiceDescriptor> out(std::begin(manager_methods),std::end(manager_methods));
        out.push_back(factory_methods[3]);out.push_back(factory_methods[4]);return out;
    }();
    return descriptors;
}
bool WindowsServices::begin_virtual_desktop_com(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    if(!arg(0) || read_guid(memory,arg(0))!=manager_clsid)return false;
    (void)invoke_virtual_desktop(state,memory,service);return true;
}
std::optional<std::uint32_t> WindowsServices::invoke_virtual_desktop(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!virtual_desktops_)virtual_desktops_=std::make_shared<VirtualDesktopState>();
    else if(virtual_desktops_.use_count()>1)virtual_desktops_=std::make_shared<VirtualDesktopState>(*virtual_desktops_);
    auto& bridge=*virtual_desktops_;
    const auto create=[&](bool factory)->std::uint64_t{
        auto& table=factory?bridge.factory_table:bridge.manager_table;
        if(!table){
            const auto methods=factory?std::span<const WindowsServiceDescriptor>(factory_methods):std::span<const WindowsServiceDescriptor>(manager_methods);
            const auto address=runtime_allocate(memory,{},methods.size()*unit);
            for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{address+i*unit},bits,resolve(methods[i].family,methods[i].symbol).value);
            table=address;
        }
        const auto pointer=allocate_heap(memory,unit);if(!pointer)return 0;
        memory.store(GuestAddress{pointer},bits,table);bridge.objects.emplace(pointer,VirtualDesktopState::Object{factory});return pointer;
    };
    const auto instantiate=[&](bool factory,std::uint64_t riid,std::uint64_t out){
        if(!riid)return invalid;
        const auto iid=read_guid(memory,riid);
        if(iid!=iid_unknown && iid!=(factory?iid_factory:iid_manager))return no_interface;
        const auto object=create(factory);if(!object)return no_memory;
        memory.store(GuestAddress{out},bits,object);return 0U;
    };
    if(name=="CoCreateInstance" || name=="CoGetClassObject"){
        const bool instance=name=="CoCreateInstance";const auto out=arg(4);
        if(!out)return finish(pointer_error);
        memory.store(GuestAddress{out},bits,0);
        // ThreadingModel 為 Both：單執行緒與多執行緒套間都直接建立。
        if(!com_apartment(threads_.current) && !mta_alive())return finish(not_initialized);
        if(!(static_cast<std::uint32_t>(arg(instance?2:1))&1U))return finish(class_not_registered);
        if(instance && arg(1))return finish(no_aggregation);
        if(!instance && arg(2))return finish(not_implemented);
        return finish(instantiate(!instance,arg(3),out));
    }
    const auto self=arg(0);const auto found=bridge.objects.find(self);
    if(found==bridge.objects.end())return finish(unexpected);
    auto& object=found->second;
    if(name=="QueryInterface"){
        if(!arg(2))return finish(pointer_error);
        memory.store(GuestAddress{arg(2)},bits,0);
        if(!arg(1))return finish(invalid);
        const auto iid=read_guid(memory,arg(1));
        if(iid!=iid_unknown && iid!=(object.factory?iid_factory:iid_manager))return finish(no_interface);
        ++object.references;memory.store(GuestAddress{arg(2)},bits,self);return finish(0);
    }
    if(name=="AddRef")return finish(++object.references);
    if(name=="Release"){
        const auto remaining=--object.references;
        if(!remaining){bridge.objects.erase(found);(void)free_heap(memory,self,state);}
        return finish(remaining);
    }
    if(object.factory){
        if(name=="LockServer")return finish(0);
        if(name!="CreateInstance")return finish(not_implemented);
        if(!arg(3))return finish(pointer_error);
        memory.store(GuestAddress{arg(3)},bits,0);
        return finish(arg(1)?no_aggregation:instantiate(false,arg(2),arg(3)));
    }
    // 只有頂層視窗屬於某個桌面。
    const auto handle=arg(1);const auto window=shared_gui_window(handle,false);
    const auto local=gui_.windows.find(handle);
    if((!window && local==gui_.windows.end()) || (window?window->parent:local->second.parent))return finish(element_not_found);
    const bool current=!window_cloaked(handle);
    if(name=="IsWindowOnCurrentVirtualDesktop"){
        if(!arg(2))return finish(invalid);
        memory.store(GuestAddress{arg(2)},32,current?1U:0U);return finish(0);
    }
    if(name=="GetWindowDesktopId"){
        if(!arg(2))return finish(invalid);
        memory.write(GuestAddress{arg(2)},current?current_desktop:other_desktop);return finish(0);
    }
    if(name=="MoveWindowToDesktop"){
        if(local==gui_.windows.end())return finish(access_denied);
        if(!arg(2))return finish(invalid);
        // 宿主桌面由使用者切換；已在指定桌面時成立，其他識別碼不對應可移入的桌面。
        return finish(read_guid(memory,arg(2))==(current?current_desktop:other_desktop)?0U:element_not_found);
    }
    return finish(not_implemented);
}
}
