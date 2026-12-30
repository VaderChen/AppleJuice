#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm {
// 應用程式自帶、部分匯出改由內建實作承接的元件：元件本身照常載入，不屬於內建範圍的呼叫轉回這裡記下的原函式。
class AppProviderModules {
public:
    void remember(std::uint64_t base,std::uint64_t size,std::string_view symbol,std::uint64_t entry){
        auto found=std::find_if(modules_.begin(),modules_.end(),[&](const Module& module){return module.base==base;});
        if(found==modules_.end())found=modules_.insert(found,{base,size,{}});
        found->entries.insert_or_assign(std::string(symbol),entry);
    }
    void forget(std::uint64_t base){std::erase_if(modules_,[&](const Module& module){return module.base==base;});}
    // 依登錄順序找第一份自帶元件。載入器元件會再呼叫其他提供者元件：由呼叫者所在元件的下一份接手，避免轉回自己。
    [[nodiscard]] std::uint64_t original(std::string_view symbol,std::uint64_t caller)const{
        std::size_t first=0;
        for(std::size_t at=0;at<modules_.size();++at)if(caller>=modules_[at].base && caller-modules_[at].base<modules_[at].size)first=at+1;
        for(;first<modules_.size();++first)if(const auto found=modules_[first].entries.find(symbol);found!=modules_[first].entries.end())return found->second;
        return 0;
    }
private:
    struct Module {std::uint64_t base{},size{};std::map<std::string,std::uint64_t,std::less<>> entries;};
    std::vector<Module> modules_;
};
}
