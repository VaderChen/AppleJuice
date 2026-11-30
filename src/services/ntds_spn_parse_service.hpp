#pragma once
#include "ntds_spn_parse.h"
#include "rtl_ip_literal.hpp"
#include "x64arm/windows_abi.hpp"
#include <vector>

namespace x64arm {

inline unsigned ntds_crack_spn_service(const WindowsCall& call,GuestMemory& memory,std::string_view symbol) {
    const auto input=call(0);
    if (!input) return 87;
    const unsigned width=symbol.ends_with('W')?2:1;
    const bool counted=symbol.starts_with("DsCrackSpn2");
    try {
        std::vector<std::uint8_t> text;
        if (counted) {
            const auto count=static_cast<std::uint32_t>(call(1));
            const auto bytes=static_cast<std::size_t>(count)*width;
            if (!bytes) return 87;
            memory.check(GuestAddress{input},bytes,Access::Read);
            text.resize(bytes);
            memory.read(GuestAddress{input},text);
        } else {
            for (std::size_t i=0;;++i) {
                auto ch=memory.load(GuestAddress{input+i*width},static_cast<std::uint8_t>(width*8));
                if (!ch) break;
                if (i==UINT32_MAX) return 534;
                text.push_back(static_cast<std::uint8_t>(ch));
                if (width==2) text.push_back(static_cast<std::uint8_t>(ch>>8));
            }
        }
        const auto numeric=[](const void *p,std::size_t count,unsigned width)->int {
            if (count>256) return 0;
            std::u16string literal;
            for (std::size_t i=0;i<count;++i) literal.push_back(static_cast<char16_t>(ntds_spn_unit(p,i,width)));
            return rtl_ip_literal(literal);
        };
        NtdsSpnParts parts;
        auto status=ntds_parse_spn(text.data(),text.size()/width,width,numeric,&parts);
        if (status) return status;
        const unsigned first=counted?2:1;
        std::uint64_t lengths[3],buffers[3];
        unsigned capacity[3]{};
        for (unsigned i=0;i<3;++i) {
            lengths[i]=call(first+2*i);
            buffers[i]=call(first+2*i+1);
            if (lengths[i] && buffers[i])
                capacity[i]=static_cast<unsigned>(memory.load(GuestAddress{lengths[i]},32));
        }
        status=ntds_spn_output_status(&parts,capacity);
        const auto port=call(first+6);
        if (!status && port) memory.check(GuestAddress{port},2,Access::Write);
        for (unsigned i=0;i<3;++i) {
            if (!capacity[i]) continue;
            memory.check(GuestAddress{lengths[i]},4,Access::Write);
            if (!status) memory.check(GuestAddress{buffers[i]},(parts.field[i].count+1)*width,Access::Write);
        }
        for (unsigned i=0;i<3;++i) {
            if (!capacity[i]) continue;
            const auto field=parts.field[i];
            memory.store(GuestAddress{lengths[i]},32,field.count+1);
            if (status) continue;
            memory.write(GuestAddress{buffers[i]},std::span{text}.subspan(field.start*width,field.count*width));
            memory.store(GuestAddress{buffers[i]+field.count*width},static_cast<std::uint8_t>(width*8),0);
        }
        if (!status && port) memory.store(GuestAddress{port},16,parts.port);
        return status;
    } catch (const std::bad_alloc&) {return 8;}
}

}
