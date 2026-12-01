#pragma once
#include "mccs_capabilities.hpp"
#include "x64arm/windows_abi.hpp"

namespace x64arm::mccs {
enum class Action {range,write_range,capabilities,temperature,set_temperature,technology,trigger,save};
struct Control {
    WindowsServiceDescriptor descriptor;
    Action action;
    Byte first{},count{1},stride{};
};
constexpr Control controls[]{
#define MCCS_RANGE(name,code,count,stride) \
    {{"dxva2.dll","GetMonitor" name,4+(count>1)},Action::range,code,count,stride}, \
    {{"dxva2.dll","SetMonitor" name,2+(count>1)},Action::write_range,code,count,stride}
    MCCS_RANGE("Brightness",0x10,1,0),
    MCCS_RANGE("Contrast",0x12,1,0),
    MCCS_RANGE("DisplayAreaPosition",0x20,2,0x10),
    MCCS_RANGE("DisplayAreaSize",0x22,2,0x10),
    MCCS_RANGE("RedGreenOrBlueDrive",0x6c,3,2),
    MCCS_RANGE("RedGreenOrBlueGain",0x16,3,2),
#undef MCCS_RANGE
    {{"dxva2.dll","GetMonitorCapabilities",3},Action::capabilities},
    {{"dxva2.dll","GetMonitorColorTemperature",2},Action::temperature},
    {{"dxva2.dll","SetMonitorColorTemperature",2},Action::set_temperature},
    {{"dxva2.dll","GetMonitorTechnologyType",2},Action::technology,0xb6},
    {{"dxva2.dll","DegaussMonitor",1},Action::trigger,0x01},
    {{"dxva2.dll","RestoreMonitorFactoryDefaults",1},Action::trigger,0x04},
    {{"dxva2.dll","RestoreMonitorFactoryColorDefaults",1},Action::trigger,0x08},
    {{"dxva2.dll","SaveCurrentMonitorSettings",1},Action::save}
};
inline const Control* control(const WindowsServiceDescriptor& service){
    if(service.family=="dxva2.dll")
        for(const auto& item:controls)if(item.descriptor.symbol==service.symbol)return &item;
    return nullptr;
}
inline unsigned technology(Channel& channel,unsigned& value){
    Feature feature;
    const auto status=ddcci::get_feature(channel,0xb6,feature);
    if(status!=Status::ok)return ddcci::windows_error(status);
    const auto type=feature.current&255; // SH 另表示顯示方式，不屬於 Windows 的列舉。
    if(type<1 || type>9)return invalid_technology;
    value=std::min(8u,type)-1; // 動態與靜態 MEM 都對應 MC_MICROELECTROMECHANICAL。
    return 0;
}
inline unsigned capability_flags(const Profile& profile,unsigned temperatures){
    const auto& f=profile.features;
    return (f[0xb6]?1:0) | (f[0x10]?2:0) | (f[0x12]?4:0) | (temperatures?8:0)
        | (f[0x16] && f[0x18] && f[0x1a]?0x10:0) | (f[0x6c] && f[0x6e] && f[0x70]?0x20:0)
        | (f[0x01]?0x40:0) | (f[0x20] && f[0x30]?0x80:0) | (f[0x22] && f[0x32]?0x100:0)
        | (f[0x04]?0x400:0) | (f[0x08]?0x800:0);
}
inline unsigned monitor_call(const Control& item,const WindowsCall& arg,GuestMemory& memory,Channel* channel){
    constexpr unsigned bad_argument=87;
    const auto action=item.action;
    const unsigned selection=item.count>1?static_cast<unsigned>(arg(1)):0;
    if(selection>=item.count)return bad_argument;
    const auto feature=static_cast<Byte>(item.first+selection*item.stride);
    const unsigned data=item.count>1?2:1;
    const auto value=[&]{return static_cast<std::uint32_t>(arg(data));};
    const auto write=[&](unsigned n,unsigned v){memory.store(GuestAddress{arg(n)},32,v);};
    unsigned outputs=0;
    switch(action){
    case Action::range:outputs=3;break;
    case Action::capabilities:outputs=2;break;
    case Action::technology:case Action::temperature:outputs=1;break;
    case Action::set_temperature:if(!value() || value()>kelvin.size())return bad_argument;break;
    case Action::write_range:if(value()>0xffff)return bad_argument;break;
    default:break;
    }
    for(unsigned i=0;i<outputs;++i){
        if(!arg(data+i))return bad_argument;
        memory.check(GuestAddress{arg(data+i)},4,Access::Write);
    }
    if(!channel)return ddcci::windows_error(Status::no_bus);
    std::lock_guard lock(channel->mutex);
    if(action==Action::range || action==Action::write_range){
        Feature actual;
        auto status=ddcci::get_feature(*channel,feature,actual);
        if(status!=Status::ok)return ddcci::windows_error(status);
        if(actual.type!=1 || actual.current>actual.maximum)return invalid_value;
        if(action==Action::write_range){
            if(value()>actual.maximum)return bad_argument;
            return ddcci::windows_error(ddcci::set_feature(*channel,feature,value()));
        }
        write(data,0);write(data+1,actual.current);write(data+2,actual.maximum);
        return 0;
    }
    if(action==Action::technology){
        unsigned type;
        if(const auto error=technology(*channel,type))return error;
        write(data,type);return 0;
    }
    Profile profile;
    if(const auto error=read_profile(*channel,profile))return error;
    if(action==Action::trigger){
        if(!profile.features[feature])return ddcci::windows_error(Status::unsupported_code);
        return ddcci::windows_error(ddcci::set_feature(*channel,feature,1));
    }
    if(action==Action::save){
        if(profile.command_list && !profile.commands[0x0c])return 50; // ERROR_NOT_SUPPORTED
        return ddcci::windows_error(ddcci::save(*channel));
    }
    Temperature colors;
    const auto color_error=read_temperature(*channel,profile,colors);
    if(action==Action::capabilities){
        if(color_error && color_error!=ddcci::windows_error(Status::unsupported_code))return color_error;
        auto flags=capability_flags(profile,colors.mask);
        if(flags&1){
            unsigned type;
            const auto error=technology(*channel,type);
            if(error==invalid_technology || error==ddcci::windows_error(Status::unsupported_code))flags&=~1u;
            else if(error)return error;
        }
        write(1,flags);write(2,colors.mask);return 0;
    }
    if(color_error)return color_error;
    if(!profile.features[0x14] && !(profile.features[0x0b] && profile.features[0x0c]))
        return ddcci::windows_error(Status::unsupported_code);
    if(action==Action::temperature){write(1,colors.current);return 0;}
    const unsigned index=value()-1,bit=1u<<index;
    if(!(colors.mask&bit))return unsupported_temperature;
    if(colors.fixed&bit)return ddcci::windows_error(ddcci::set_feature(*channel,0x14,index+3));
    return ddcci::windows_error(ddcci::set_feature(*channel,0x0c,(kelvin[index]-3000)/colors.step));
}
}
