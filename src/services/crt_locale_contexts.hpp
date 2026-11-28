#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace x64arm {
// 各 CRT 擁有自己的程序地區、執行緒地區與查詢緩衝。正在使用的一組留在既有 CRT／TEB 流程。
struct CrtLocaleContexts {
    struct State {
        std::uint64_t process{};
        std::map<std::uint64_t,std::uint64_t> threads,queries;
        bool operator==(const State&) const = default;
    };
    std::string_view active{"ucrtbase.dll"};
    std::map<std::string_view,State> saved;
    std::map<std::uint64_t,std::string_view> thread_owners;
    std::uint64_t compatibility_reader{};
    // 系統 CRT 與 VC10 的快照共用唯讀寬字串，釋放單一快照不會使其他指標失效。
    std::map<std::u16string,std::uint64_t> shared_time_strings;
    bool operator==(const CrtLocaleContexts&) const = default;
};
}
