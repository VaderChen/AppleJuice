#pragma once
#include "ntds_rdn_value.h"
#include "ansi_codepage.hpp"
#include "x64arm/windows_abi.hpp"
#include <array>
#include <new>
#include <vector>

namespace x64arm {
inline unsigned ntds_get_rdn_service(const WindowsCall& call,GuestMemory& memory,std::string_view) {
    const unsigned unit=memory.execution_mode()==ExecutionMode::X86?4:8;
    const auto pointer_bits=static_cast<std::uint8_t>(unit*8);
    std::array<std::uint64_t,6> addresses{};
    for (unsigned i=0;i<addresses.size();++i) {
        addresses[i]=call(i);
        if (!addresses[i]) return 87;
    }
    const auto dn=memory.load(GuestAddress{addresses[0]},pointer_bits);
    const auto n=static_cast<unsigned>(memory.load(GuestAddress{addresses[1]},32));
    if (!dn) return 87;
    if (!n) return 8350;
    const auto bytes=static_cast<std::size_t>(n)*2;
    memory.check(GuestAddress{dn},bytes,Access::Read);
    try {
        std::vector<std::uint8_t> source(bytes);
        memory.read(GuestAddress{dn},source);
        NtdsRdnParts parts{};
        const auto status=ntds_first_rdn(source.data(),n,&parts);
        if (status) return status;
        const auto pointer=[&](unsigned pos){return dn+2ULL*pos;};
        const std::array<std::uint64_t,6> values={pointer(parts.rest),n-parts.rest,pointer(parts.key),
            parts.key_length,pointer(parts.value),parts.value_length};
        for (unsigned i=0;i<addresses.size();++i)
            memory.check(GuestAddress{addresses[i]},i%2?4:unit,Access::Write);
        for (unsigned i=0;i<addresses.size();++i)
            memory.store(GuestAddress{addresses[i]},i%2?32:pointer_bits,values[i]);
        return 0;
    } catch (const std::bad_alloc&) {return 8;}
}
inline unsigned ntds_rdn_service(const WindowsCall& call,GuestMemory& memory,std::string_view name) {
    unsigned width=name.ends_with('W')?2:1;
    auto convert=name.starts_with("DsQuote")?ntds_quote:ntds_unquote;
    auto length=static_cast<std::uint32_t>(call(0));
    auto input=call(1),length_address=call(2),output=call(3);
    if (!length_address || (!input && length)) return 87;
    auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{length_address},32));
    auto bytes=static_cast<std::size_t>(length)*width;
    try {
        if (bytes) memory.check(GuestAddress{input},bytes,Access::Read);
        std::vector<std::uint8_t> source(bytes);
        if (bytes) memory.read(GuestAddress{input},source);
        // DBCS 的尾位元組可能等於反斜線。先依程序 ACP 解碼，再按 UTF-16 處理逸出。
        if (width==1 && length && !process_ansi_is_utf8()) {
            auto decoded=ansi_to_utf16_lossy({reinterpret_cast<const char*>(source.data()),length});
            const auto *wide=reinterpret_cast<const unsigned char*>(decoded.data());
            auto count=static_cast<unsigned>(decoded.size());
            unsigned used=0;
            auto status=convert(wide,count,2,&used,nullptr);
            if (status!=0 && status!=111) return status;
            std::u16string converted(used,0);
            status=convert(wide,count,2,&used,reinterpret_cast<unsigned char*>(converted.data()));
            if (status) return status;
            const auto encoded=utf16_to_ansi(converted);
            if (encoded.size()>UINT32_MAX) return 8;
            memory.check(GuestAddress{length_address},4,Access::Write);
            if (!encoded.empty()) {
                if (!output || capacity<encoded.size()) status=111;
                else memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()});
            }
            memory.store(GuestAddress{length_address},32,encoded.size());
            return status;
        }
        unsigned needed=0;
        auto status=convert(source.data(),length,width,&needed,nullptr);
        if (status!=0 && status!=111) return status;
        memory.check(GuestAddress{length_address},4,Access::Write);
        if (needed && output && capacity>=needed) {
            auto output_bytes=static_cast<std::size_t>(needed)*width;
            memory.check(GuestAddress{output},output_bytes,Access::Write);
            std::vector<std::uint8_t> result(output_bytes);
            status=convert(source.data(),length,width,&needed,result.data());
            if (status) return status;
            memory.write(GuestAddress{output},result);
        }
        memory.store(GuestAddress{length_address},32,needed);
        return status;
    } catch (const std::bad_alloc&) {return 8;}
}
}
