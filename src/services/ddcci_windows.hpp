#pragma once
#include "x64arm/monitor_control.hpp"
#include "x64arm/windows_abi.hpp"
#include <optional>

namespace x64arm::ddcci {
enum class Operation {get_feature,set_feature,save,cap_length,cap_string,timing};
struct Entry {WindowsServiceDescriptor descriptor;Operation operation;};
constexpr Entry entries[]{
#define MONITOR_ENTRY(family,name,n,op) {{family,name,n},Operation::op}
#define MONITOR_PAIR(public_name,private_name,n,op) \
    MONITOR_ENTRY("dxva2.dll",public_name,n,op), \
    MONITOR_ENTRY("gdi32.dll",private_name,n,op), \
    MONITOR_ENTRY("win32u.dll","NtGdi" private_name,n,op)
    MONITOR_PAIR("GetVCPFeatureAndVCPFeatureReply","DDCCIGetVCPFeature",5,get_feature),
    MONITOR_PAIR("SetVCPFeature","DDCCISetVCPFeature",3,set_feature),
    MONITOR_PAIR("SaveCurrentSettings","DDCCISaveCurrentSettings",1,save),
    MONITOR_PAIR("GetCapabilitiesStringLength","DDCCIGetCapabilitiesStringLength",2,cap_length),
    MONITOR_PAIR("CapabilitiesRequestAndCapabilitiesReply","DDCCIGetCapabilitiesString",3,cap_string),
    MONITOR_PAIR("GetTimingReport","DDCCIGetTimingReport",2,timing),
#undef MONITOR_PAIR
#undef MONITOR_ENTRY
};
inline std::optional<Operation> operation(const WindowsServiceDescriptor& service){
    for(const auto& item:entries)
        if(item.descriptor.family==service.family && item.descriptor.symbol==service.symbol)return item.operation;
    return {};
}
enum class PhysicalQuery {count,handles,description,destroy};
struct PhysicalEntry {WindowsServiceDescriptor descriptor;PhysicalQuery query;};
constexpr PhysicalEntry physical_entries[]{
#define PHYSICAL_ENTRY(gdi,nt,n,op) \
    {{"gdi32.dll",gdi,n},PhysicalQuery::op},{{"win32u.dll","NtGdi" nt,n},PhysicalQuery::op}
    PHYSICAL_ENTRY("GetNumberOfPhysicalMonitors","GetNumberOfPhysicalMonitors",2,count),
    PHYSICAL_ENTRY("GetPhysicalMonitors","GetPhysicalMonitors",4,handles),
    PHYSICAL_ENTRY("GetPhysicalMonitorDescription","GetPhysicalMonitorDescription",3,description),
    PHYSICAL_ENTRY("DestroyPhysicalMonitorInternal","DestroyPhysicalMonitor",1,destroy),
#undef PHYSICAL_ENTRY
};
inline std::optional<PhysicalQuery> physical_query(const WindowsServiceDescriptor& service){
    if(service.family=="gdi32.dll" || service.family=="win32u.dll")
        for(const auto& item:physical_entries)
            if(item.descriptor.family==service.family && item.descriptor.symbol==service.symbol)return item.query;
    return {};
}
inline Status monitor_call(Operation op,bool native,const WindowsCall& arg,GuestMemory& memory,Channel* channel){
    const auto get=[&](unsigned n){return static_cast<std::uint32_t>(arg(n));};
    const auto check=[&](unsigned n,std::size_t bytes){memory.check(GuestAddress{arg(n)},bytes,Access::Write);};
    const auto put=[&](unsigned n,std::uint32_t value){if(arg(n))memory.store(GuestAddress{arg(n)},32,value);};
    const bool feature=op==Operation::get_feature || op==Operation::set_feature;
    if(feature && native && get(1)>255)return Status::invalid_parameter;
    if(op==Operation::get_feature){
        if(native && !arg(3))return Status::invalid_parameter;
        for(unsigned n=2;n<=4;++n)if(arg(n))check(n,4);
    }else if(op==Operation::cap_length || op==Operation::timing || op==Operation::cap_string){
        if(!arg(1))return Status::invalid_parameter;
        if(op==Operation::cap_string){if(!get(2))return Status::small_buffer;}
        else check(1,op==Operation::timing?9:4);
    }
    if(op==Operation::set_feature && get(2)>0xffff)return Status::invalid_parameter;
    if(!channel)return Status::no_bus;
    std::lock_guard lock(channel->mutex);
    switch(op){
    case Operation::get_feature:{
        Feature v;const auto status=get_feature(*channel,static_cast<Byte>(get(1)),v);
        if(status==Status::ok){put(2,v.type);put(3,v.current);put(4,v.maximum);}
        return status;
    }
    case Operation::set_feature:return set_feature(*channel,static_cast<Byte>(get(1)),get(2));
    case Operation::save:return save(*channel);
    case Operation::cap_length:case Operation::cap_string:{
        std::string text;const auto status=capabilities(*channel,text);
        if(status!=Status::ok)return status;
        const auto size=static_cast<std::uint32_t>(text.size()+1);
        if(op==Operation::cap_length)put(1,size);
        else{
            if(get(2)<size)return Status::small_buffer;
            memory.write(GuestAddress{arg(1)},{reinterpret_cast<const Byte*>(text.c_str()),size});
        }
        return Status::ok;
    }
    case Operation::timing:{
        Timing value;const auto status=timing(*channel,value);
        if(status==Status::ok){
            const auto out=arg(1);memory.store(GuestAddress{out},32,value.horizontal);
            memory.store(GuestAddress{out+4},32,value.vertical);memory.store(GuestAddress{out+8},8,value.flags);
        }
        return status;
    }
    }
    return Status::invalid_parameter;
}
}
