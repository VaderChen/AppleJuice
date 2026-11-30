#pragma once
#include "ansi_codepage.hpp"
#include "x64arm/windows_abi.hpp"
#include "x64arm/windows_default_environment.hpp"
#include "ntds_spn_format.h"
#include "rtl_ip_literal.hpp"

namespace x64arm {

inline unsigned ntds_make_spn_service(const WindowsCall& call,GuestMemory& memory,std::string_view symbol) {
    if (!call(0) || !call(1) || !call(5)) return 87;
    const bool wide=symbol.ends_with('W');
    const auto read=[&](std::uint64_t p) {
        if (wide) return utf16_bytes(read_utf16(memory,GuestAddress{p}));
        const auto raw=read_ansi(memory,p,32767U*4);
        std::vector<std::uint8_t> bytes(raw.begin(),raw.end());
        bytes.push_back(0);
        return bytes;
    };
    try {
        const unsigned width=wide?2:1;
        const auto cls=read(call(0)),service=read(call(1));
        const auto instance=call(2)?read(call(2)):std::vector<std::uint8_t>{};
        const auto port=static_cast<std::uint16_t>(call(3));
        const auto capacity=static_cast<unsigned>(memory.load(GuestAddress{call(5)},32));
        const auto* host=instance.empty()?service.data():instance.data();
        const auto* suffix=instance.empty()?nullptr:service.data();
        std::vector<std::uint8_t> referrer;
        if (call(4) && service.size()/width<=257) {
            std::u16string literal;
            for (std::size_t i=0;i+1<service.size()/width;++i)
                literal.push_back(static_cast<char16_t>(ntds_spn_unit(service.data(),i,width)));
            if (rtl_ip_literal(literal)) { referrer=read(call(4)); suffix=referrer.data(); }
        }
        NtdsSpnLayout layout;
        auto status=ntds_measure_spn(cls.data(),host,port,suffix,width,&layout);
        if (status) return status;
        memory.check(GuestAddress{call(5)},4,Access::Write);
        if (call(6) && capacity>=layout.length) {
            std::vector<std::uint8_t> output(static_cast<std::size_t>(layout.length)*width);
            ntds_write_spn(&layout,output.data());
            memory.write(GuestAddress{call(6)},output);
        } else status=111;
        memory.store(GuestAddress{call(5)},32,layout.length);
        return status;
    } catch (const std::bad_alloc&) {return 8;}
}

inline unsigned ntds_spn_service(const WindowsCall& call, GuestMemory& memory, std::string_view symbol,
                                 const auto& allocate, const auto& release) {
    const unsigned unit=memory.execution_mode()==ExecutionMode::X86?4U:8U;
    const auto bits=static_cast<std::uint8_t>(unit*8);
    if (symbol.starts_with("DsFreeSpnArray")) {
        const auto count=static_cast<std::uint32_t>(call(0));
        const auto list=call(1);
        if (list) {
            memory.check(GuestAddress{list},static_cast<std::size_t>(count)*unit,Access::Read);
            for (std::uint32_t i=0;i<count;++i) {
                const auto entry=memory.load(GuestAddress{list+static_cast<std::uint64_t>(i)*unit},bits);
                if (entry) release(entry);
            }
            release(list);
        }
        return 0;
    }

    const auto type=static_cast<std::uint32_t>(call(0));
    const auto service_class=call(1), service_name=call(2);
    const auto default_port=static_cast<std::uint16_t>(call(3));
    const auto instances=static_cast<std::uint16_t>(call(4));
    const auto names=call(5), ports=call(6), count_out=call(7), list_out=call(8);
    if (!count_out || !list_out) return 87;
    memory.check(GuestAddress{count_out},4,Access::Write);
    memory.check(GuestAddress{list_out},unit,Access::Write);
    memory.store(GuestAddress{count_out},32,0);
    memory.store(GuestAddress{list_out},bits,0);
    if (type>5 || !service_class || (type>=3)!=bool(service_name) || (instances && !names)) return 87;
    const bool wide=symbol.ends_with('W');
    const auto read=[&](std::uint64_t pointer) {
        return wide?read_utf16(memory,GuestAddress{pointer}):ansi_to_utf16_lossy(read_ansi(memory,pointer,32767U*4));
    };
    const auto valid=[](const std::u16string& part) {
        return !part.empty() && part.find(u'/')==part.npos;
    };
    const unsigned count=instances?instances:1;
    std::vector<std::uint64_t> blocks;
    const auto discard=[&] {
        while (!blocks.empty()) {
            const auto block=blocks.back();
            blocks.pop_back();
            release(block);
        }
    };
    try {
        auto prefix=read(service_class);
        if (!valid(prefix)) return 87;
        std::u16string suffix;
        if (service_name) {
            suffix=read(service_name);
            if (!valid(suffix)) return 87;
        }
        if (instances) {
            memory.check(GuestAddress{names},static_cast<std::size_t>(instances)*unit,Access::Read);
            if (ports) memory.check(GuestAddress{ports},static_cast<std::size_t>(instances)*2,Access::Read);
        }
        blocks.reserve(count+1);
        const auto list=allocate(static_cast<std::size_t>(count)*unit);
        if (!list) return 8;
        blocks.push_back(list);
        for (unsigned i=0;i<count;++i) {
            std::u16string host;
            auto port=default_port;
            if (instances) {
                const auto at=memory.load(GuestAddress{names+i*unit},bits);
                if (at) host=read(at);
                if (!valid(host)) { discard(); return 87; }
                port=ports?static_cast<std::uint16_t>(memory.load(GuestAddress{ports+2*i},16)):0;
            } else host=guest_computer_name;
            const auto* tail=service_name?suffix.c_str():nullptr;
            NtdsSpnLayout layout;
            const auto status=ntds_measure_spn(prefix.c_str(),host.c_str(),port,tail,2,&layout);
            if (status) { discard(); return status; }
            std::vector<std::uint8_t> bytes;
            if (wide) {
                bytes.resize(static_cast<std::size_t>(layout.length)*2);
                ntds_write_spn(&layout,bytes.data());
            } else {
                std::u16string spn(layout.length,0);
                ntds_write_spn(&layout,spn.data());
                const auto encoded=utf16_to_ansi(std::u16string_view(spn).substr(0,layout.length-1));
                bytes.assign(encoded.begin(),encoded.end());
                bytes.push_back(0);
            }
            const auto entry=allocate(bytes.size());
            if (!entry) { discard(); return 8; }
            blocks.push_back(entry);
            memory.write(GuestAddress{entry},bytes);
            memory.store(GuestAddress{list+i*unit},bits,entry);
        }
        memory.store(GuestAddress{list_out},bits,list);
        memory.store(GuestAddress{count_out},32,count);
        return 0;
    } catch (const std::bad_alloc&) {
        discard();
        return 8;
    } catch (...) {
        discard();
        throw;
    }
}
}
