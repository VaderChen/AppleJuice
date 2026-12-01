#pragma once
#include "x64arm/monitor_control.hpp"
#include <CoreGraphics/CoreGraphics.h>
#include <ColorSync/ColorSyncDevice.h>
#include <IOKit/IOKitLib.h>
extern "C" {
#include <IOKit/i2c/IOI2CInterface.h>
}
#include <algorithm>
#include <chrono>
#include <dlfcn.h>
#include <thread>

namespace x64arm::ddcci {
namespace mac {
using Service=CFTypeRef;
struct AvFunctions {
    Service (*create)(CFAllocatorRef,io_service_t);
    IOReturn (*edid)(Service,CFDataRef*);
    IOReturn (*read)(Service,std::uint32_t,std::uint32_t,void*,std::uint32_t);
    IOReturn (*write)(Service,std::uint32_t,std::uint32_t,const void*,std::uint32_t);
};
inline const AvFunctions& av(){
    // IOAVService 的可用性依 OS 與顯示輸出而異；沒有此介面時仍可使用 IOFramebuffer。
    static const AvFunctions functions{
        reinterpret_cast<decltype(AvFunctions::create)>(dlsym(RTLD_DEFAULT,"IOAVServiceCreateWithService")),
        reinterpret_cast<decltype(AvFunctions::edid)>(dlsym(RTLD_DEFAULT,"IOAVServiceCopyEDID")),
        reinterpret_cast<decltype(AvFunctions::read)>(dlsym(RTLD_DEFAULT,"IOAVServiceReadI2C")),
        reinterpret_cast<decltype(AvFunctions::write)>(dlsym(RTLD_DEFAULT,"IOAVServiceWriteI2C"))};
    return functions;
}
inline bool matches_display(CGDirectDisplayID display,CFDataRef edid){
    if(!edid || CFDataGetLength(edid)<128)return false;
    const auto* b=CFDataGetBytePtr(edid);
    constexpr std::array<Byte,8> header{0,255,255,255,255,255,255,0};
    if(!std::equal(header.begin(),header.end(),b))return false;
    unsigned sum=0;for(unsigned i=0;i<128;++i)sum+=b[i];
    const auto vendor=word(b+8),model=b[10]|(unsigned(b[11])<<8);
    const std::uint32_t serial=b[12]|(unsigned(b[13])<<8)|(unsigned(b[14])<<16)|(unsigned(b[15])<<24);
    const auto cg_serial=CGDisplaySerialNumber(display);
    return (sum&255)==0 && vendor==CGDisplayVendorNumber(display) && model==CGDisplayModelNumber(display) &&
           (!cg_serial || !serial || cg_serial==serial);
}
inline Service find_av(CGDirectDisplayID display){
    const auto& fn=av();
    if(!fn.create || !fn.edid || !fn.read || !fn.write || CGDisplayIsBuiltin(display))return nullptr;
    io_iterator_t iterator=0;
    if(IOServiceGetMatchingServices(MACH_PORT_NULL,IOServiceMatching("DCPAVServiceProxy"),&iterator)!=KERN_SUCCESS)return nullptr;
    Service found=nullptr;
    while(const auto entry=IOIteratorNext(iterator)){
        auto location=IORegistryEntryCreateCFProperty(entry,CFSTR("Location"),kCFAllocatorDefault,0);
        const bool external=location && CFEqual(location,CFSTR("External"));
        if(location)CFRelease(location);
        auto service=external?fn.create(kCFAllocatorDefault,entry):nullptr;
        IOObjectRelease(entry);
        if(!service)continue;
        CFDataRef edid=nullptr;
        const bool match=fn.edid(service,&edid)==kIOReturnSuccess && matches_display(display,edid);
        if(edid)CFRelease(edid);
        if(!match){CFRelease(service);continue;}
        // 無序號的同型顯示器無法唯一識別時，不將其他螢幕當成這個 handle 的輸出。
        if(found){CFRelease(found);CFRelease(service);found=nullptr;break;}
        found=service;
    }
    IOObjectRelease(iterator);return found;
}
inline Status io_error(IOReturn error,bool reading){
    if(error==kIOReturnSuccess)return Status::ok;
    if(error==kIOReturnNoDevice || error==kIOReturnNotAttached || error==kIOReturnOffline)return Status::no_device;
    if(error==kIOReturnUnsupported || error==kIOReturnUnsupportedMode)return Status::no_bus;
    return reading?Status::read_error:Status::send_error;
}
class DisplayChannel final:public Channel {
    using Clock=std::chrono::steady_clock;
    CGDirectDisplayID display_;
    CFUUIDRef uuid_;
    Service service_{};
    Clock::time_point ready_{};
    Status framebuffer(std::span<const Byte> send,std::span<Byte> reply,std::size_t& received){
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        const auto fb=CGDisplayIOServicePort(display_);
#pragma clang diagnostic pop
        IOItemCount buses=0;
        if(!fb || IOFBGetI2CInterfaceCount(fb,&buses)!=kIOReturnSuccess || !buses)return Status::no_bus;
        auto result=Status::no_bus;
        for(unsigned bus=0;bus<buses;++bus){
            io_service_t interface=0;
            if(IOFBCopyI2CInterfaceForBus(fb,bus,&interface)!=kIOReturnSuccess)continue;
            IOI2CConnectRef connection=nullptr;
            const auto opened=IOI2CInterfaceOpen(interface,0,&connection);IOObjectRelease(interface);
            if(opened!=kIOReturnSuccess)continue;
            IOI2CRequest req{};
            req.sendAddress=0x6e;req.sendTransactionType=kIOI2CSimpleTransactionType;
            req.sendBuffer=reinterpret_cast<vm_address_t>(send.data());req.sendBytes=static_cast<UInt32>(send.size());
            auto rc=IOI2CSendRequest(connection,0,&req);
            result=io_error(rc==kIOReturnSuccess?req.result:rc,false);
            if(result==Status::ok && !reply.empty()){
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                req={};req.replyAddress=0x6f;req.replyTransactionType=kIOI2CDDCciReplyTransactionType;
                req.replyBuffer=reinterpret_cast<vm_address_t>(reply.data());req.replyBytes=static_cast<UInt32>(reply.size());
                rc=IOI2CSendRequest(connection,0,&req);
                if(rc==kIOReturnUnsupportedMode || req.result==kIOReturnUnsupportedMode){
                    req.result=kIOReturnSuccess;req.replyTransactionType=kIOI2CSimpleTransactionType;
                    req.replyBytes=static_cast<UInt32>(reply.size());rc=IOI2CSendRequest(connection,0,&req);
                }
                result=io_error(rc==kIOReturnSuccess?req.result:rc,true);
                if(result==Status::ok)received=req.replyBytes;
            }
            IOI2CInterfaceClose(connection,0);
            if(result!=Status::no_device && result!=Status::no_bus)break;
        }
        return result;
    }
public:
    explicit DisplayChannel(CGDirectDisplayID display):display_(display),uuid_(CGDisplayCreateUUIDFromDisplayID(display)){}
    ~DisplayChannel() override{if(service_)CFRelease(service_);if(uuid_)CFRelease(uuid_);}
    Status transfer(std::span<const Byte> send,std::span<Byte> reply,std::size_t& received) override{
        received=0;
        if(!CGDisplayIsOnline(display_))return Status::no_device;
        const auto current=CGDisplayCreateUUIDFromDisplayID(display_);
        const bool same=current && uuid_ && CFEqual(current,uuid_);
        if(current)CFRelease(current);
        if(!same)return Status::no_device;
        std::this_thread::sleep_until(ready_);
        if(!service_)service_=find_av(display_);
        Status status;
        if(service_){
            // IOAV 以 7 位元晶片位址與獨立資料位址傳送，其餘封包和 IOFramebuffer 相同。
            const auto& fn=av();
            status=io_error(fn.write(service_,0x37,send.front(),send.data()+1,static_cast<std::uint32_t>(send.size()-1)),false);
            if(status==Status::ok && !reply.empty()){
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                status=io_error(fn.read(service_,0x37,0,reply.data(),static_cast<std::uint32_t>(reply.size())),true);
                if(status==Status::ok)received=reply.size();
            }
        }else status=framebuffer(send,reply,received);
        ready_=Clock::now()+std::chrono::milliseconds(send[2]==0x0c?200:50);
        return status;
    }
};
}
}
