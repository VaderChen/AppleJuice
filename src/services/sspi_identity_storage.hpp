#pragma once
#include "ansi_codepage.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_abi.hpp"
#include <array>
#include <optional>

namespace x64arm::sspi {
struct Identity {
    std::optional<std::u16string> user, domain, password;
};

// 呼叫端提供清零的固定 LocalAlloc 區塊，字串緊接在 SEC_WINNT_AUTH_IDENTITY_W 之後。
inline std::uint64_t store_identity(GuestMemory& memory,const Identity& identity,
                                    const auto& allocate,const auto& release) {
    const bool x86=memory.execution_mode()==ExecutionMode::X86;
    const unsigned unit=x86?4U:8U, header=x86?28U:48U;
    const std::uint8_t bits=x86?32:64;
    const std::array fields{&identity.user,&identity.domain,&identity.password};
    std::size_t bytes=header;
    for (const auto *part:fields)
        if (*part) bytes+=((*part)->size()+1)*sizeof(char16_t);
    const auto block=allocate(bytes);
    if (!block) return 0;
    try {
        memory.check(GuestAddress{block},bytes,Access::Write);
        auto cursor=block+header;
        for (unsigned i=0;i<fields.size();++i) {
            if (!*fields[i]) continue;
            const auto& text=fields[i]->value();
            const auto field=block+i*unit*2;
            memory.store(GuestAddress{field},bits,cursor);
            memory.store(GuestAddress{field+unit},32,text.size());
            memory.write(GuestAddress{cursor},utf16_bytes(text));
            cursor+=(text.size()+1)*2;
        }
        memory.store(GuestAddress{block+header-4},32,2);
    } catch (...) {
        release(block);
        throw;
    }
    return block;
}

inline unsigned directory_identity_service(const WindowsCall& call,GuestMemory& memory,std::string_view name,
                                           const auto& allocate,const auto& release,const auto& allocation_size) {
    if (name=="DsFreePasswordCredentials") {
        const auto block=call(0);
        if (block) {
            const auto bytes=allocation_size(block);
            if (bytes) memory.fill(GuestAddress{block},0,static_cast<std::size_t>(bytes));
            release(block);
        }
        return 0;
    }
    const bool wide=name.ends_with('W');
    const auto output=call(3);
    if (!output) return 87;
    const std::uint8_t bits=memory.execution_mode()==ExecutionMode::X86?32:64;
    memory.check(GuestAddress{output},bits/8,Access::Write);
    if (!call(0)) {
        if (call(1) || call(2)) return 87;
        memory.store(GuestAddress{output},bits,0);
        return 0;
    }
    const auto field=[&](std::uint64_t p)->std::u16string {
        if (!p) return {};
        return wide?read_utf16(memory,GuestAddress{p}):ansi_to_utf16_lossy(read_ansi(memory,p));
    };
    const Identity identity{field(call(0)),field(call(1)),field(call(2))};
    const auto block=store_identity(memory,identity,allocate,release);
    if (!block) return 8;
    try {
        memory.store(GuestAddress{output},bits,block);
    } catch (...) {
        release(block);
        throw;
    }
    return 0;
}

}
