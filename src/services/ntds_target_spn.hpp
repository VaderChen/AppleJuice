#pragma once
#include "ansi_codepage.hpp"
#include "ntds_spn_format.h"
#include "socket_address_text.hpp"
#include "socket_database.hpp"
#include "x64arm/windows_abi.hpp"
#include "x64arm/windows_default_environment.hpp"
#include "x64arm/windows_guid.hpp"
#include <netdb.h>
#include <type_traits>

namespace x64arm {

// 回傳空值時沿用 Winsock 的 resolver 等待與喚醒流程，輸出留到查詢完成才寫入。
inline std::optional<std::uint32_t> ntds_target_spn(const WindowsCall& call,GuestMemory& memory,bool wide,
                                                   bool external_io,const auto& resolve) {
    if (!call(0) || !call(1) || !call(2)) return 87;
    const auto read=[&](std::uint64_t ptr) {
        return wide?read_utf16(memory,GuestAddress{ptr}):ansi_to_utf16_lossy(read_ansi(memory,ptr,32767U*4));
    };
    try {
        const auto cls=read(call(0));
        auto host=read(call(1));
        if (cls.empty() || host.empty() || cls.find(u'/')!=cls.npos || host.find(u'/')!=host.npos) return 87;
        const auto capacity=static_cast<unsigned>(memory.load(GuestAddress{call(2)},32));
        auto upper=host;
        for (auto& c:upper) if (c>=u'a' && c<=u'z') c-=32;
        if (upper.size()>44 && upper.compare(36,8,u"._MSDCS.")==0 && parse_windows_guid(std::u16string_view(upper).substr(0,36),false))
            return 87;
        if (upper==guest_computer_name) host=guest_computer_name;
        else {
            if (!external_io) throw HostCallFault("比較模式不執行伺服器 SPN 的 DNS 查詢");
            socket_database::Query query;
            const auto node=utf16_to_utf8(host);
            auto address=socket_detail::parse_address_text(2,node);
            if (!address) address=socket_detail::parse_address_text(23,node);
            if (address) {
                query.kind=socket_database::Kind::NameInfo;
                query.flags=NI_NAMEREQD;
                const auto bytes=reinterpret_cast<const std::uint8_t*>(&address->storage);
                query.address.assign(bytes,bytes+address->size);
                query.number=NI_MAXHOST;
            } else {
                query.kind=socket_database::Kind::AddressInfo;
                query.flags=AI_CANONNAME;
                query.family=AF_UNSPEC;
                query.has_name=true;
                query.name=node;
            }
            auto job=resolve(std::move(query));
            if (!job) return {};
            const auto& answer=job->result;
            if (address) {
                if (answer.error) return answer.error;
                if (answer.name.empty()) return 11001;
                host=utf8_to_utf16(answer.name);
            } else if (answer.error) {
                // 具名服務沒有 DNS 記錄時，仍可用呼叫者提供的名稱建立 SPN。
                if (answer.error!=11001 && answer.error!=11004) return answer.error;
            } else if (answer.address_info && answer.address_info->ai_canonname && *answer.address_info->ai_canonname)
                host=utf8_to_utf16(answer.address_info->ai_canonname);
        }
        const auto render=[&](const auto& service_class,const auto& target) -> unsigned {
            using Unit=typename std::decay_t<decltype(target)>::value_type;
            NtdsSpnLayout layout;
            unsigned status=ntds_measure_spn(service_class.c_str(),target.c_str(),0,nullptr,sizeof(Unit),&layout);
            if (status) return status;
            memory.check(GuestAddress{call(2)},4,Access::Write);
            if (!call(3) || capacity<layout.length) status=111;
            else {
                std::vector<std::uint8_t> output(static_cast<std::size_t>(layout.length)*sizeof(Unit));
                ntds_write_spn(&layout,output.data());
                memory.write(GuestAddress{call(3)},output);
            }
            memory.store(GuestAddress{call(2)},32,layout.length);
            return status;
        };
        if (wide) return render(cls,host);
        return render(utf16_to_ansi(cls),utf16_to_ansi(host));
    } catch (const std::bad_alloc&) {return 8;}
      catch (const std::invalid_argument&) {return 87;}
}
}
