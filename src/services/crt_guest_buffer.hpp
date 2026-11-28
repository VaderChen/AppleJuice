#pragma once
#include "x64arm/windows_runtime.hpp"
#include "x64arm/memory.hpp"

namespace x64arm {
// 傳統 _iobuf 公開 _ptr／_cnt／_base。UCRT 透過 _get_stream_buffer_pointers 取得同一組欄位。
struct CrtFileLayout {unsigned count,base,flags,descriptor,character,capacity,stride;};
constexpr CrtFileLayout crt_file_layout(bool x86){
    return x86?CrtFileLayout{4,8,12,16,20,24,32}:CrtFileLayout{8,16,24,28,32,36,48};
}
inline std::uint64_t crt_field_address(const CrtFile& file,bool x86,std::uint64_t iob){
    if(file.descriptor<3 && file.stream_address==iob+file.descriptor*128U)
        return iob+file.descriptor*crt_file_layout(x86).stride;
    return file.stream_address;
}
inline std::uint64_t crt_standard_alias(const CrtFile& file,bool x86,std::uint64_t iob){
    if(file.descriptor>=3 || file.stdio_slot!=file.descriptor)return 0;
    const auto address=iob+file.descriptor*crt_file_layout(x86).stride;
    return address==crt_field_address(file,x86,iob)?0:address;
}
inline void import_crt_buffer(GuestMemory& memory,CrtFile& file,bool x86,std::uint64_t iob){
    auto& buffer=file.buffer;if(!buffer.capacity || !file.stream_address || buffer.direction==CrtFile::Buffer::Direction::None)return;
    const auto width=static_cast<std::uint8_t>(x86?32:64);const auto layout=crt_file_layout(x86);
    const std::array views{crt_field_address(file,x86,iob),crt_standard_alias(file,x86,iob)};
    const bool writing=buffer.direction==CrtFile::Buffer::Direction::Write;
    auto& current=writing?buffer.used:buffer.cursor;
    for(const auto fields:views){
        if(!fields)continue;
        const auto next=memory.load(GuestAddress{fields},width);
        if(next<buffer.address || next-buffer.address>buffer.capacity)continue;
        const auto offset=static_cast<std::uint32_t>(next-buffer.address);
        if(offset==current)continue;
        const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{fields+layout.count},32));
        const auto end=writing?buffer.capacity:buffer.visible_end;
        // putc／getc 在呼叫滿／空緩衝服務前已先遞減 _cnt；此時 _ptr 仍指向正確的交界。
        if(offset>end || (count!=end-offset && !(count==UINT32_MAX && (writing || offset==end))))continue;
        current=offset;
        for(const auto other:views)if(other && other!=fields){
            memory.store(GuestAddress{other},width,next);memory.store(GuestAddress{other+layout.count},32,count);
        }
        break;
    }
}
}
