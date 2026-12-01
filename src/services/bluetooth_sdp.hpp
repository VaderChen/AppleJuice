#pragma once
#include "x64arm/windows_abi.hpp"
#include "bluetooth_sdp_wire.h"
#include <algorithm>
#include <array>
#include <vector>

namespace x64arm::bluetooth_sdp {
struct Invalid {};
using Element=SdpElement;
class Stream {
    SdpReader reader_;
public:
    explicit Stream(std::span<const std::uint8_t> bytes):reader_{bytes.data(),bytes.size(),65536}{}
    Element read(std::size_t at,std::size_t limit){
        Element item;if(!sdp_read(&reader_,at,limit,0,&item))throw Invalid{};return item;
    }
    std::array<std::uint8_t,24> packet(Element item,std::uint64_t base,unsigned unit)const{
        std::array<std::uint8_t,24> result{};sdp_packet(reader_.bytes,item,base,unit,result.data());return result;
    }
};
inline std::uint32_t invoke(GuestMemory& memory,const WindowsCall& arg,std::string_view symbol,bool x86){
    try{
        const bool single=symbol=="BluetoothSdpGetElementData",iterate=symbol=="BluetoothSdpGetContainerElementData";
        const auto base=arg(0),out=arg(single?2:3);const auto length=static_cast<std::uint32_t>(arg(1));
        if(!base || !length || !out || length>16U*1024U*1024U || base>UINT64_MAX-length || (iterate && !arg(2)))return 87;
        memory.check(GuestAddress{out},24,Access::Write);std::vector<std::uint8_t> bytes(length);memory.read(GuestAddress{base},bytes);
        Stream stream(bytes);const auto root=stream.read(0,bytes.size());auto selected=root;
        std::uint64_t next=0;const unsigned unit=x86?4:8;
        if(!single){
            if(root.type!=6 && (!iterate || root.type!=7))return 87;
            if(iterate){
                memory.check(GuestAddress{arg(2)},unit,Access::Write);
                const auto cookie=memory.load(GuestAddress{arg(2)},static_cast<std::uint8_t>(unit*8));
                const auto target=cookie?cookie:base+root.body;if(target<base+root.body || target>base+root.end)return 87;
                auto cursor=root.body;while(cursor<root.end && base+cursor<target)cursor=stream.read(cursor,root.end).end;
                if(base+cursor!=target)return 87;if(cursor==root.end)return 259;
                selected=stream.read(cursor,root.end);next=base+selected.end;
            }else{
                if(root.end!=bytes.size())return 87;bool found=false;
                for(auto cursor=root.body;cursor<root.end;){
                    const auto key=stream.read(cursor,root.end);if(key.type!=1 || key.specific!=0x110)return 87;
                    const auto value=stream.read(key.end,root.end);cursor=value.end;
                    const auto id=(unsigned{bytes[key.body]}<<8)|bytes[key.body+1];
                    if(!found && id==(arg(2)&65535)){selected=value;found=true;}
                }
                if(!found)return 2;
            }
        }
        memory.write(GuestAddress{out},stream.packet(selected,base,unit));
        if(iterate)memory.store(GuestAddress{arg(2)},static_cast<std::uint8_t>(unit*8),next);
        return 0;
    }catch(const Invalid&){return 87;}catch(const MemoryFault&){return 87;}catch(const std::bad_alloc&){return 8;}
}
}
