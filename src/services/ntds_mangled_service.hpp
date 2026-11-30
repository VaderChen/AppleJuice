#pragma once
#include "crt_bounded_length.hpp"
#include "ntds_mangled_name.h"
#include "x64arm/windows_abi.hpp"

namespace x64arm {
inline unsigned ntds_mangled_service(const WindowsCall& call,GuestMemory& memory,std::string_view name) {
    const unsigned width=name.ends_with('W')?2U:1U;
    const auto form=name.starts_with("DsCrack")?NtdsUnquotedValue:
        name.starts_with("DsIsMangledDn")?NtdsDistinguishedName:NtdsRdnValue;
    const auto input=call(0);
    unsigned result=0;
    const auto desired=form==NtdsUnquotedValue?0U:static_cast<std::uint32_t>(call(form==NtdsDistinguishedName?1:2));
    if (form!=NtdsUnquotedValue && desired!=1 && desired!=2) return 0;
    if (input) {
        auto length=form==NtdsDistinguishedName?crt_bounded_length(memory,input,memory.limit()/width,width):
            static_cast<std::size_t>(static_cast<std::uint32_t>(call(1)));
        auto start=input;
        if (form==NtdsUnquotedValue && length>=41) {
            const auto skip=(length-41)*width;
            if (skip>UINT64_MAX-start) throw MemoryFault(GuestAddress{input},Access::Read,length,"RDN 位址溢位");
            start+=skip;
            length=41;
        }
        if (length>=41 && length<=memory.limit()/width) {
            memory.check(GuestAddress{start},length*width,Access::Read);
            std::vector<std::uint8_t> bytes(length*width);
            memory.read(GuestAddress{start},bytes);
            NtdsMangledName parsed{};
            const auto kind=ntds_mangled_name(bytes.data(),length,width,form,&parsed);
            if (kind && form==NtdsUnquotedValue) {
                if (call(2)) memory.check(GuestAddress{call(2)},16,Access::Write);
                if (call(3)) memory.check(GuestAddress{call(3)},4,Access::Write);
                if (call(2)) memory.write(GuestAddress{call(2)},parsed.guid);
                if (call(3)) memory.store(GuestAddress{call(3)},32,kind);
                result=1;
            } else if (kind) {
                result=kind==desired;
            }
        }
    }
    return result;
}
}
