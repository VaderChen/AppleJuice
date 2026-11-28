#pragma once
#include "msvcp_filebuf_layout.hpp"
#include "msvcp_fstream_slots.hpp"
#include "x64arm/windows_address_layout.hpp"
#include "msvcp_stringbuf.hpp"
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::msvcp_filebuf {
struct Access {
    std::string dll,symbol,routine;
    unsigned displacement;
    bool is_open,win32;
};
struct Init {
    std::string dll,traits,symbol,cell,routine,setbuf,sync,underflow,uflow,pbackfail,overflow,endwrite,seekoff,seekpos;
    unsigned version,row,kind;
    bool win32;
};
inline const auto& initializers(){
    static const auto exports=[]{
        std::vector<Init> list;
        constexpr unsigned versions[]{60,70,71,80,90};
        constexpr std::string_view units[]{"D","G","_W"};
        for(unsigned row=0;row<5;++row)for(bool win32:{true,false}){
            const unsigned ver=versions[row];
            if(!win32 && (ver==70 || ver==71))continue;
            for(unsigned k=0;k<(ver==60?2U:3U);++k){
                const std::string unit(units[k]);
                const auto traits=unit+"U?$char_traits@"+unit+"@std@@@";
                const auto scope="@?$basic_filebuf@"+traits+"std@@";
                const auto stem="?_Init"+scope+(win32?"IAEXPAU":"IEAAXPEAU")+"_iobuf@@W4_Initfl@";
                const auto virt=scope+(win32?"MAE":"MEAA");
                const auto setbuf="?setbuf"+virt+(win32?"PAV":"PEAV")+"?$basic_streambuf@"+traits+"2@"+
                    (win32?"PA":"PEA")+unit+(win32?"H":"_J")+"@Z";
                const auto position=virt+"?AV?$fpos@H@2@";
                list.push_back({"msvcp"+std::to_string(ver)+".dll",traits,stem+"12@@Z","?_Stinit@?1?"+stem+"23@@Z@4HA",
                    "fb_init"+std::to_string(ver)+"_"+std::to_string(k),setbuf,"?sync"+virt+"HXZ",
                    "?underflow"+virt+(k?"GXZ":"HXZ"),"?uflow"+virt+(k?"GXZ":"HXZ"),
                    "?pbackfail"+virt+(k?"GG@Z":"HH@Z"),"?overflow"+virt+(k?"GG@Z":"HH@Z"),
                    ver==60?"":"?_Endwrite"+scope+(win32?"IAE_NXZ":"IEAA_NXZ"),
                    "?seekoff"+position+(win32?"J":"_J")+(ver==60?"W4seekdir@ios_base@2@":"H")+"H@Z",
                    "?seekpos"+position+"V32@H@Z",ver,row,k,win32});
            }
        }
        return list;
    }();
    return exports;
}
inline const Init& initializer(unsigned version,unsigned kind,bool win32){
    for(const auto& e:initializers())if(e.version==version && e.kind==kind && e.win32==win32)return e;
    throw std::logic_error("缺少 filebuf 初始化 ABI");
}
constexpr auto stream_image_address(bool win32){
    constexpr unsigned slot=40;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(win32?ExecutionMode::X86:ExecutionMode::X64,slot);
}
struct Attachment {
    std::string dll,symbol,routine;
    unsigned arguments;
    bool win32,stream;
};
inline bool attachment_family(std::string_view name){
    if(!name.starts_with("?open@?$basic_") && !name.starts_with("?close@?$basic_"))return false;
    const auto type=name.substr(name.find("?$basic_")+8);
    return type.starts_with("filebuf@") || type.starts_with("ofstream@") ||
           type.starts_with("ifstream@") || type.starts_with("fstream@");
}
inline const auto& attachments(){
    static const auto entries=[]{
        std::vector<Attachment> result;
        constexpr std::string_view owners[]{"filebuf","ofstream","ifstream","fstream"};
        constexpr std::string_view prefixes[]{"","out_","in_","both_"};
        for(const auto& e:initializers())for(unsigned owner=0;owner<4;++owner){
            const auto member="@?$basic_"+std::string(owners[owner])+"@"+e.traits+"std@@"+
                (owner?(e.win32?"QAEX":"QEAAX"):(e.win32?"QAEPAV12@":"QEAAPEAV12@"));
            const auto profile=std::to_string(e.version)+"_"+std::to_string(e.kind);
            const auto add=[&](std::string name,std::string routine,unsigned args){
                result.push_back({e.dll,std::move(name),std::string(prefixes[owner])+routine+profile,args+unsigned(!e.win32),e.win32,owner!=0});
            };
            add("?close"+member+"XZ","file_close",0);
            for(const std::string_view path:{"D","G","_W"}){
                if(e.version<80 && path!="D")continue;
                const auto prefix="?open"+member+(e.win32?"PB":"PEB")+std::string(path);
                const std::string routine=path=="D"?"file_open_a":"file_open_w";
                if(e.version==60)add(prefix+"F@Z","file_open_short",2);
                if(e.version<=70)add(prefix+"H@Z",routine,2);
                if(e.version>=70)add(prefix+"I@Z",routine,2);
                if(e.version>=71)add(prefix+"HH@Z",routine+"_share",3);
            }
        }
        return result;
    }();
    return entries;
}
inline const Attachment* attachment(std::string_view dll,std::string_view name,bool win32){
    if(attachment_family(name))for(const auto& e:attachments())
        if(e.win32==win32 && e.dll==dll && e.symbol==name)return &e;
    return nullptr;
}
inline bool transfer_family(std::string_view symbol){
    return symbol.starts_with("?underflow@?$basic_filebuf@") || symbol.starts_with("?uflow@?$basic_filebuf@") ||
           symbol.starts_with("?pbackfail@?$basic_filebuf@") || symbol.starts_with("?overflow@?$basic_filebuf@") ||
           symbol.starts_with("?_Endwrite@?$basic_filebuf@") || symbol.starts_with("?seekoff@?$basic_filebuf@") ||
           symbol.starts_with("?seekpos@?$basic_filebuf@");
}
inline const Init* transfer(std::string_view dll,std::string_view symbol,bool win32){
    if(transfer_family(symbol))for(const auto& e:initializers())
        if(e.win32==win32 && e.dll==dll && (symbol==e.underflow || symbol==e.uflow || symbol==e.pbackfail || symbol==e.overflow || symbol==e.endwrite ||
                symbol==e.seekoff || symbol==e.seekpos))return &e;
    return nullptr;
}
inline std::string transfer_routine(const Init& e,std::string_view name){
    const char* op=name==e.underflow?"file_peek":name==e.uflow?"file_get":name==e.pbackfail?"file_back":
                   name==e.overflow?"file_put":name==e.endwrite?"file_end":name==e.seekoff?"file_seekoff":"file_seekpos";
    return op+std::to_string(e.version)+"_"+std::to_string(unsigned(e.kind!=0));
}
inline bool buffering_family(std::string_view symbol){
    return symbol.starts_with("?setbuf@?$basic_filebuf@") || symbol.starts_with("?sync@?$basic_filebuf@");
}
inline const Init* buffering(std::string_view dll,std::string_view symbol,bool win32){
    if(buffering_family(symbol))for(const auto& e:initializers())
        if(e.win32==win32 && e.dll==dll && (symbol==e.setbuf || symbol==e.sync))return &e;
    return nullptr;
}
inline const Init* initializer(std::string_view dll,std::string_view symbol,bool win32){
    if(symbol.starts_with("?_Init@?$basic_filebuf@"))
        for(const auto& e:initializers())if(e.win32==win32 && e.dll==dll && e.symbol==symbol)return &e;
    return nullptr;
}
inline const auto& accessors(){
    static const auto exports=[]{
        std::vector<Access> all;
        for(unsigned version:{60U,70U,71U,80U,90U})for(bool win32:{true,false}){
            if(!win32 && (version==70 || version==71))continue;
            const unsigned p=win32?4:8;
            const std::string dll="msvcp"+std::to_string(version)+".dll";
            const auto view=win32?"QBE":"QEBA";
            const std::string_view owners[]{"filebuf","ofstream","ifstream","fstream"};
            for(unsigned i=0;i<4;++i){
                const unsigned buffer=msvcp_stringbuf::offset(static_cast<msvcp_stringbuf::Owner>(i),p);
                const auto profile=std::to_string(version==80?90:version)+"_"+std::to_string(i);
                for(std::string unit:{"D","G","_W"}){
                    if(version==60 && unit=="_W")continue;
                    const auto traits=unit+"U?$char_traits@"+unit+"@std@@@";
                    const auto scope="@?$basic_"+std::string(owners[i])+"@"+traits+"std@@"+view;
                    all.push_back({dll,"?is_open"+scope+"_NXZ","fb_open"+profile,buffer+file_offset(version,p),true,win32});
                    if(i)all.push_back({dll,"?rdbuf"+scope+(win32?"PAV":"PEAV")+"?$basic_filebuf@"+traits+"2@XZ",
                        "sbuf_"+std::to_string(i)+"_ptr",buffer,false,win32});
                }
            }
        }
        return all;
    }();
    return exports;
}
inline bool access_family(std::string_view symbol){
    if(!(symbol.starts_with("?is_open@?$basic_") || symbol.starts_with("?rdbuf@?$basic_")))return false;
    const auto type=symbol.substr(symbol.find("?$basic_")+8);
    return type.starts_with("filebuf@") || type.starts_with("ifstream@") || type.starts_with("ofstream@") || type.starts_with("fstream@");
}
inline const Access* access(std::string_view dll,std::string_view symbol,bool win32){
    if(access_family(symbol))for(const auto& e:accessors())if(e.dll==dll && e.win32==win32 && e.symbol==symbol)return &e;
    return nullptr;
}
}
