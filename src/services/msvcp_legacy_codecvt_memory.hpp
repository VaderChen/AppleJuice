#pragma once
#include "windows_locale_data.hpp"
#include "msvcp_streambuf_host.hpp"

namespace x64arm::msvcp_legacy_cvt {
struct ConversionMemory {
    using Word=std::uint64_t;
    msvcp_streambuf::HostMemory memory;
    std::uint32_t page;
    Word errno_cell;
    std::optional<std::uint32_t> scratch;
    void pointer(Word at,Word p){memory.put_pointer(at,p);}
    unsigned read_unit(Word at){return static_cast<unsigned>(memory.guest.load(GuestAddress{at},16));}
    void write_unit(Word at,unsigned unit){memory.guest.store(GuestAddress{at},16,unit);}
    void write_byte(Word at,unsigned byte){memory.guest.store(GuestAddress{at},8,byte);}
    void invalid(){memory.guest.store(GuestAddress{errno_cell},32,42);}
    void save_state(Word address,std::uint32_t bits){
        if(scratch)scratch=bits;
        else if(address)memory.guest.store(GuestAddress{address},32,bits);
    }
    int decode(Word state,Word at,Word last,unsigned& unit){
        const auto first=static_cast<unsigned char>(memory.guest.load(GuestAddress{at},8));
        if(!page){unit=first;return 1;}
        const auto pending=scratch?*scratch:state?static_cast<std::uint32_t>(memory.guest.load(GuestAddress{state},32)):0;
        if(!pending && !first){unit=0;return 1;}
        std::array<std::uint8_t,4> bytes{};
        unsigned saved=0;
        // VC 的 mbstate_t 為四位元組；DBCS 的前導位元組保存在最低位元組。
        for(auto bits=pending;bits && saved<3;bits>>=8)bytes[saved++]=static_cast<std::uint8_t>(bits);
        unsigned n=saved;
        while(at<last && n<bytes.size()){
            bytes[n++]=static_cast<std::uint8_t>(memory.guest.load(GuestAddress{at++},8));
            const auto result=windows_crt_decode(std::span(bytes).first(n),page);
            if(result.status==CrtDecodedCharacter::Status::Partial)continue;
            if(pending)save_state(state,0);
            if(result.status!=CrtDecodedCharacter::Status::Complete || result.character>65535 || result.bytes!=n){invalid();return -1;}
            unit=result.character;return static_cast<int>(n-saved);
        }
        if(n>=bytes.size()){save_state(state,0);invalid();return -1;}
        std::uint32_t bits=0;
        for(unsigned i=0;i<n;++i)bits|=std::uint32_t{bytes[i]}<<(8*i);
        save_state(state,bits);return -2;
    }
    unsigned encode(unsigned unit,unsigned char* bytes){
        if(!page){
            if(unit>255){invalid();return 0;}
            bytes[0]=static_cast<unsigned char>(unit);return 1;
        }
        const char16_t value=static_cast<char16_t>(unit);
        const auto result=windows_nls_encode(std::u16string_view(&value,1),page,false,"?");
        if(!result || result->used_default || result->bytes.empty() || result->bytes.size()>8){invalid();return 0;}
        std::copy(result->bytes.begin(),result->bytes.end(),bytes);
        return static_cast<unsigned>(result->bytes.size());
    }
};
}
