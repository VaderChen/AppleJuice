#pragma once
#include "icu_converter_object_layout.hpp"
#include "icu_default_converter.hpp"
#include <limits>

namespace x64arm::icu_converter_object {
using icu_abi::icu_bytes;
using icu_abi::signed_argument;
struct Object {
    icu_default_converter::Converter native{nullptr,ucnv_close};
    bool allocated{};
};

// ICU 的兩個串流方向都限制單次範圍在 INT32_MAX 位元組內，指標的差由客體 ABI 決定。
template<class T>
bool extent(std::uint64_t address,std::uint64_t end,std::size_t& count){
    if(end<address || end-address>INT32_MAX || (end-address)%sizeof(T))return false;
    count=static_cast<std::size_t>((end-address)/sizeof(T));
    return !count || address;
}

template<class Input,class Output,class Convert>
void stream(GuestMemory& memory,const WindowsCall& call,std::uint8_t bits,UConverter* converter,
            UErrorCode& status,Convert convert){
    if(!call(1) || !call(3)){status=U_ILLEGAL_ARGUMENT_ERROR;return;}
    const auto target_cell=GuestAddress{call(1)},source_cell=GuestAddress{call(3)};
    const auto dest=memory.load(target_cell,bits),src=memory.load(source_cell,bits);
    std::size_t length{},capacity{};
    if(!extent<Input>(src,call(4),length) || !extent<Output>(dest,call(2),capacity)){
        status=U_ILLEGAL_ARGUMENT_ERROR;return;
    }
    // 只複製 ICU 真正產生的輸出。單一原生呼叫保留跨字元、溢出及 offsets 的契約。
    auto input=std::make_unique_for_overwrite<Input[]>(std::max<std::size_t>(length,1));
    if(length)memory.read(GuestAddress{src},{reinterpret_cast<std::uint8_t*>(input.get()),length*sizeof(Input)});
    auto output=std::make_unique_for_overwrite<Output[]>(std::max<std::size_t>(capacity,1));
    auto offsets=call(5)?std::make_unique_for_overwrite<std::int32_t[]>(std::max<std::size_t>(capacity,1)):nullptr;
    auto* target=output.get();
    const Input* source=input.get();
    convert(converter,&target,output.get()+capacity,&source,input.get()+length,offsets.get(),
            static_cast<UBool>(call(6)),&status);
    const auto copied=static_cast<std::size_t>(target-output.get()),consumed=static_cast<std::size_t>(source-input.get());
    if(copied){
        memory.write(GuestAddress{dest},icu_bytes(output.get(),copied));
        if(offsets)memory.write(GuestAddress{call(5)},icu_bytes(offsets.get(),copied));
    }
    memory.store(source_cell,bits,src+consumed*sizeof(Input));
    memory.store(target_cell,bits,dest+copied*sizeof(Output));
}

inline UChar32 next(GuestMemory& memory,const WindowsCall& call,std::uint8_t bits,UConverter* converter,UErrorCode& status){
    if(!call(1)){status=U_ILLEGAL_ARGUMENT_ERROR;return 0xffff;}
    const auto cell=GuestAddress{call(1)};
    const auto start=memory.load(cell,bits);
    std::size_t length{};
    if(!extent<char>(start,call(2),length)){status=U_ILLEGAL_ARGUMENT_ERROR;return 0xffff;}
    // 逐字讀取很長的輸入時，優先借用已檢查的單一映射，避免每次複製整個剩餘字串。
    std::string snapshot;
    const char* begin=length?static_cast<const char*>(memory.native_pointer(GuestAddress{start},
        static_cast<unsigned>(length),permission(Access::Read))):"";
    if(!begin){
        snapshot.resize(length);
        memory.read(GuestAddress{start},{reinterpret_cast<std::uint8_t*>(snapshot.data()),length});
        begin=snapshot.data();
    }
    const char* cursor=begin;
    const auto result=ucnv_getNextUChar(converter,&cursor,begin+length,&status);
    memory.store(cell,bits,start+static_cast<std::size_t>(cursor-begin));
    return result;
}

inline void convert_ex(GuestMemory& memory,const WindowsCall& call,std::uint8_t bits,UConverter* to,
                       UConverter* from,UErrorCode& error){
    if(!from || !call(2) || !call(4)){error=U_ILLEGAL_ARGUMENT_ERROR;return;}
    const GuestAddress target_cell{call(2)},source_cell{call(4)};
    const auto dest=memory.load(target_cell,bits),src=memory.load(source_cell,bits);
    std::size_t length{},capacity{};
    if(!dest || !src || !extent<char>(dest,call(3),capacity) ||
       (call(5) && !extent<char>(src,call(5),length))){error=U_ILLEGAL_ARGUMENT_ERROR;return;}
    const auto base=call(6);
    const bool reset=static_cast<UBool>(call(10))!=0,flush=static_cast<UBool>(call(11))!=0;
    std::vector<UChar> pivot,original;
    UChar *read=nullptr,*write=nullptr;
    if(base){
        std::size_t size{},first{},last{};
        if(!call(7) || !call(8) || !extent<UChar>(base,call(9),size) || !size){
            error=U_ILLEGAL_ARGUMENT_ERROR;return;
        }
        const auto r=memory.load(GuestAddress{call(7)},bits),w=memory.load(GuestAddress{call(8)},bits);
        if(!r || !w || (!reset && (!extent<UChar>(base,r,first) || !extent<UChar>(base,w,last) ||
                                    first>last || last>size))){error=U_ILLEGAL_ARGUMENT_ERROR;return;}
        original.resize(size);
        memory.read(GuestAddress{base},{reinterpret_cast<std::uint8_t*>(original.data()),size*sizeof(UChar)});
        pivot=original;
        read=pivot.data()+first;
        write=pivot.data()+last;
    }else if(!flush){error=U_ILLEGAL_ARGUMENT_ERROR;return;}
    const icu_abi::IcuTextInput<char> input(memory,src,call(5)?static_cast<std::int32_t>(length):-1,error);
    const char* source=input.get();
    auto out=std::make_unique_for_overwrite<char[]>(std::max<std::size_t>(capacity,1));
    char* target=out.get();
    ucnv_convertEx(to,from,&target,out.get()+capacity,&source,call(5)?input.get()+length:nullptr,
                   base?pivot.data():nullptr,&read,&write,base?pivot.data()+pivot.size():nullptr,reset,flush,&error);
    const auto made=static_cast<std::size_t>(target-out.get());
    if(made)memory.write(GuestAddress{dest},icu_bytes(out.get(),made));
    if(flush && U_SUCCESS(error) && made<capacity)memory.store(GuestAddress{dest+made},8,0);
    memory.store(target_cell,bits,dest+made);
    memory.store(source_cell,bits,src+static_cast<std::size_t>(source-input.get()));
    if(base){
        for(std::size_t i=0;i<pivot.size();){
            const auto begin=i;
            while(i<pivot.size() && pivot[i]!=original[i])++i;
            if(i>begin)memory.write(GuestAddress{base+2*begin},icu_bytes(pivot.data()+begin,i-begin));
            else ++i;
        }
        memory.store(GuestAddress{call(7)},bits,base+2*static_cast<std::size_t>(read-pivot.data()));
        memory.store(GuestAddress{call(8)},bits,base+2*static_cast<std::size_t>(write-pivot.data()));
    }
}

template<class T,class Convert>
std::uint32_t output(GuestMemory& memory,std::uint64_t dest,std::int32_t capacity,UErrorCode& status,Convert convert){
    if(capacity<0 || (!dest && capacity)){status=U_ILLEGAL_ARGUMENT_ERROR;return 0;}
    const auto size=static_cast<std::size_t>(capacity);
    auto buffer=std::make_unique_for_overwrite<T[]>(std::max<std::size_t>(size,1));
    const auto length=convert(buffer.get(),capacity,&status);
    if(length>=0 && (U_SUCCESS(status) || status==U_BUFFER_OVERFLOW_ERROR)){
        const auto used=std::min(size,static_cast<std::size_t>(length)+1);
        if(used)memory.write(GuestAddress{dest},icu_bytes(buffer.get(),used));
    }
    return static_cast<std::uint32_t>(length);
}

template<class T,class Get>
void short_buffer(GuestMemory& memory,const WindowsCall& call,UConverter* c,UErrorCode& error,Get get){
    if(!call(1) || !call(2)){error=U_ILLEGAL_ARGUMENT_ERROR;return;}
    const auto size=GuestAddress{call(2)};
    auto length=std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(memory.load(size,8)));
    std::array<T,128> value{};
    get(c,value.data(),&length,&error);
    if(U_SUCCESS(error)){
        if(length>0)memory.write(GuestAddress{call(1)},icu_bytes(value.data(),static_cast<std::size_t>(length)));
        memory.store(size,8,static_cast<std::uint8_t>(length));
    }
}
}
