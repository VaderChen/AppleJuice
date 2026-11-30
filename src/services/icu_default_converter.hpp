#pragma once
#include "ansi_codepage.hpp"
#include "crt_bounded_length.hpp"
#include "icu_guest_abi.hpp"
#include <array>
#include <memory>
#include <unicode/ucnv.h>

namespace x64arm::icu_default_converter {
using Converter = std::unique_ptr<UConverter, decltype(&ucnv_close)>;

inline Converter open(const char* name) {
    UErrorCode status=U_ZERO_ERROR;
    return Converter(ucnv_open(name,&status),ucnv_close);
}

// 依客體 ACP 選取初值。ICU 的系統碼頁名稱無對應資料時使用 US-ASCII。
inline std::string initial_name() {
    const auto page=process_ansi_codepage();
    const auto requested=page && page<20000 ? "windows-"+std::to_string(page) : std::string("UTF-8");
    auto converter=open(requested.c_str());
    UErrorCode status=U_ZERO_ERROR;
    return converter ? ucnv_getName(converter.get(),&status) : "US-ASCII";
}

inline std::uint32_t convert_bytes(GuestMemory& memory,const WindowsCall& call,const std::string& selected){
    using namespace icu_abi;
    IcuStatus status(memory,call(6));
    if(U_FAILURE(status.value))return 0;
    const auto capacity=signed_argument(call(3)),length=signed_argument(call(5));
    if(!call(4) || length< -1 || capacity<0 || (!call(2) && capacity)){
        status.value=U_ILLEGAL_ARGUMENT_ERROR;
        status.commit();
        return 0;
    }
    IcuTextInput<char> input(memory,call(4),length,status.value);
    // 空輸入不會開啟轉碼器，名稱指標也不需讀取。
    const bool nonempty=length>0 || (length<0 && *input.get());
    const auto to=nonempty && call(0)?read_ansi(memory,call(0)):selected;
    const auto from=nonempty && call(1)?read_ansi(memory,call(1)):selected;
    return icu_output<char>(memory,call(2),capacity,status,IcuOutput::TruncatedString,
        [&](char* dest,std::int32_t size,UErrorCode* error){
            return ucnv_convert(to.c_str(),from.c_str(),dest,size,input.get(),length,error);
        });
}

template<class Input,class Output,class Convert>
void copy(GuestMemory& memory,UConverter* converter,std::uint64_t dest,std::uint64_t src,
          std::int32_t limit,bool bounded,Convert convert) {
    if(limit<=0)return;
    const auto length=(bounded && !src)?0:crt_bounded_length(memory,src,static_cast<std::uint32_t>(limit),sizeof(Input));
    std::basic_string<Input> input(static_cast<std::size_t>(length),0);
    if(length)memory.read(GuestAddress{src},{reinterpret_cast<std::uint8_t*>(input.data()),input.size()*sizeof(Input)});
    const Input* cursor=input.data();
    const Input* end=cursor+length;
    // 有長度的 ICU 入口也會對空輸入沖洗轉碼器；無長度入口則直接結束空字串。
    std::int32_t written=0;
    if(converter && (length || bounded)){
        std::array<Output,256> buffer;
        for(;;){
            const auto capacity=std::min<std::int32_t>(limit-written,buffer.size());
            Output* target=buffer.data();
            UErrorCode error=U_ZERO_ERROR;
            convert(converter,&target,buffer.data()+capacity,&cursor,end,nullptr,true,&error);
            const auto count=static_cast<std::size_t>(target-buffer.data());
            if(count)memory.write(GuestAddress{dest+static_cast<std::uint64_t>(written)*sizeof(Output)},
                                  icu_abi::icu_bytes(buffer.data(),count));
            written+=static_cast<std::int32_t>(count);
            if(U_FAILURE(error) && error!=U_BUFFER_OVERFLOW_ERROR){memory.store(GuestAddress{dest},sizeof(Output)*8,0);break;}
            if(error!=U_BUFFER_OVERFLOW_ERROR || written==limit)break;
        }
    }
    if(written<limit)memory.store(GuestAddress{dest+static_cast<std::uint64_t>(written)*sizeof(Output)},sizeof(Output)*8,0);
}
}
