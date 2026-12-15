#pragma once
#include "ansi_codepage.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_abi.hpp"
#include <array>
#include <optional>
#include <stdexcept>
#include <vector>

namespace x64arm::sspi {
struct Identity {
    std::optional<std::u16string> user, domain, password;
};

// SEC_WINNT_AUTH_IDENTITY_W／A 與 SEC_WINNT_AUTH_IDENTITY_EXW／EXA（Version 0x200）的欄位：使用者、網域、密碼的指標與字元數，
// Flags（ANSI 1／UNICODE 2，以及 SEC_WINNT_AUTH_IDENTITY_FLAGS_*），EX 版另有 PackageList（逗號分隔，「!」前綴表示排除）。
// SEC_WINNT_AUTH_IDENTITY_* 已定義的 Flags：ANSI 1、UNICODE 2、MARSHALLED 4、ONLY 8、加密範圍 0x10～0x80、
// NULL_USER／NULL_DOMAIN／ID_PROVIDER 等 0xF0000、SSPIPFC 保留給呼叫端的 0xF0000000。
constexpr std::uint32_t identity_known_flags=0x3U|0x4U|0x8U|0xf0U|0xf0000U|0xf0000000U;
struct IdentityLayout {
    bool extended{};
    std::uint32_t flags{}, size{};
    std::uint64_t flags_at{}, packages{};
    std::uint32_t package_length{};
    std::array<std::uint64_t,3> pointers{};
    std::array<std::uint32_t,3> lengths{};
    unsigned width() const {return (flags&2U)?2U:1U;}
};
// 不認得的結構丟 std::invalid_argument；不可讀的記憶體丟 MemoryFault。
inline IdentityLayout identity_layout(const GuestMemory& memory,std::uint64_t at) {
    if (!at) throw std::invalid_argument("SSPI 身分為 NULL");
    const bool x86=memory.execution_mode()==ExecutionMode::X86;
    const unsigned unit=x86?4U:8U, step=x86?8U:16U;
    const std::uint8_t bits=x86?32:64;
    IdentityLayout out;
    out.extended=memory.load(GuestAddress{at},32)==0x200U && memory.load(GuestAddress{at+4},32)==(x86?44U:72U);
    out.size=out.extended?(x86?44U:72U):(x86?28U:48U);
    memory.check(GuestAddress{at},out.size,Access::Read);
    const unsigned base=out.extended?8U:0U;
    out.flags_at=at+(out.extended?(x86?32U:52U):(x86?24U:44U));
    out.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{out.flags_at},32));
    if ((out.flags&3U)==0 || (out.flags&3U)==3) throw std::invalid_argument("SSPI 身分字元格式");
    for (unsigned i=0;i<3;++i) {
        out.pointers[i]=memory.load(GuestAddress{at+base+i*step},bits);
        out.lengths[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{at+base+i*step+unit},32));
        if (out.lengths[i]>4096 || (out.lengths[i] && !out.pointers[i])) throw std::invalid_argument("SSPI 身分欄位");
    }
    if (out.extended) {
        out.packages=memory.load(GuestAddress{at+(x86?36U:56U)},bits);
        out.package_length=static_cast<std::uint32_t>(memory.load(GuestAddress{at+(x86?40U:64U)},32));
        if (out.package_length>4096 || (out.package_length && !out.packages)) throw std::invalid_argument("SSPI 套件清單");
    }
    return out;
}
// 欄位原始位元組（不含結尾 NUL）；指標為 NULL 時沒有值。
inline std::optional<std::vector<std::uint8_t>> identity_field(const GuestMemory& memory,const IdentityLayout& layout,unsigned index) {
    if (!layout.pointers[index]) return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(layout.lengths[index])*layout.width());
    if (!bytes.empty()) memory.read(GuestAddress{layout.pointers[index]},bytes);
    return bytes;
}
inline std::optional<std::vector<std::uint8_t>> identity_packages(const GuestMemory& memory,const IdentityLayout& layout) {
    if (!layout.extended) return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(layout.package_length)*layout.width());
    if (!bytes.empty()) memory.read(GuestAddress{layout.packages},bytes);
    return bytes;
}

// 原始欄位（依 Flags 的字元寬度）：加密的密碼與 ANSI 字串原樣保存。packages 有值時寫成 EX 版。
struct RawIdentity {
    std::uint32_t flags{2};
    std::array<std::optional<std::vector<std::uint8_t>>,3> fields;
    std::optional<std::vector<std::uint8_t>> packages;
};
// 呼叫端提供清零的固定 LocalAlloc 區塊，字串緊接在結構之後，各自以 NUL 結尾。
inline std::uint64_t store_raw_identity(GuestMemory& memory,const RawIdentity& identity,
                                        const auto& allocate,const auto& release) {
    const bool x86=memory.execution_mode()==ExecutionMode::X86;
    const bool extended=identity.packages.has_value();
    const unsigned unit=x86?4U:8U, step=x86?8U:16U, base=extended?8U:0U;
    const unsigned header=extended?(x86?44U:72U):(x86?28U:48U);
    const unsigned width=(identity.flags&2U)?2U:1U;
    const std::uint8_t bits=x86?32:64;
    std::size_t bytes=header;
    for (const auto& part:identity.fields)
        if (part) bytes+=part->size()+width;
    if (extended) bytes+=identity.packages->size()+width;
    const auto block=allocate(bytes);
    if (!block) return 0;
    try {
        memory.check(GuestAddress{block},bytes,Access::Write);
        auto cursor=block+header;
        const auto put=[&](std::uint64_t pointer_at,std::uint64_t length_at,const std::vector<std::uint8_t>& data) {
            memory.store(GuestAddress{pointer_at},bits,cursor);
            memory.store(GuestAddress{length_at},32,data.size()/width);
            if (!data.empty()) memory.write(GuestAddress{cursor},data);
            cursor+=data.size()+width;
        };
        for (unsigned i=0;i<identity.fields.size();++i)
            if (identity.fields[i]) put(block+base+i*step,block+base+i*step+unit,*identity.fields[i]);
        if (extended) {
            memory.store(GuestAddress{block},32,0x200);
            memory.store(GuestAddress{block+4},32,header);
            put(block+(x86?36U:56U),block+(x86?40U:64U),*identity.packages);
        }
        memory.store(GuestAddress{block+(extended?(x86?32U:52U):(x86?24U:44U))},32,identity.flags);
    } catch (...) {
        release(block);
        throw;
    }
    return block;
}

inline std::vector<std::uint8_t> identity_text_bytes(const std::u16string& text) {
    auto out=utf16_bytes(text);
    out.resize(text.size()*2);
    return out;
}

// UNICODE 的 SEC_WINNT_AUTH_IDENTITY_W。
inline std::uint64_t store_identity(GuestMemory& memory,const Identity& identity,
                                    const auto& allocate,const auto& release) {
    RawIdentity raw;
    const std::array fields{&identity.user,&identity.domain,&identity.password};
    for (unsigned i=0;i<fields.size();++i)
        if (*fields[i]) raw.fields[i]=identity_text_bytes(**fields[i]);
    return store_raw_identity(memory,raw,allocate,release);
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
