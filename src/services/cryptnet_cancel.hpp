#pragma once

#include <cstdint>
#include <map>
#include <mutex>

namespace x64arm {
class WindowsServices;

namespace cryptnet_cancel {
struct Callback {
    std::uint64_t function{},argument{};
    bool running{};
};

// 由客體執行緒識別碼區分回呼，與實際承載的宿主 worker 無關。
inline std::mutex callbacks_lock;
inline std::map<const WindowsServices*,std::map<std::uint64_t,Callback>> callbacks;

inline void install(const WindowsServices* owner,std::uint64_t thread,std::uint64_t function,std::uint64_t argument){
    std::lock_guard lock(callbacks_lock);
    auto& callback=callbacks[owner][thread];
    callback.function=function;
    callback.argument=argument;
}

inline void clear(const WindowsServices* owner,std::uint64_t thread=0){
    std::lock_guard lock(callbacks_lock);
    auto found=callbacks.find(owner);
    if(found==callbacks.end())return;
    if(!thread){callbacks.erase(found);return;}
    const auto entry=found->second.find(thread);
    if(entry!=found->second.end()){
        if(entry->second.running){entry->second.function=0;entry->second.argument=0;}
        else found->second.erase(entry);
    }
    if(found->second.empty())callbacks.erase(found);
}

inline bool available(const WindowsServices* owner,std::uint64_t thread){
    std::lock_guard lock(callbacks_lock);
    const auto found=callbacks.find(owner);
    if(found==callbacks.end())return false;
    const auto entry=found->second.find(thread);
    return entry!=found->second.end() && entry->second.function && !entry->second.running;
}

class Invocation {
public:
    Invocation(const WindowsServices* owner,std::uint64_t thread):owner_(owner),thread_(thread){
        std::lock_guard lock(callbacks_lock);
        const auto found=callbacks.find(owner_);
        if(found==callbacks.end())return;
        const auto entry=found->second.find(thread_);
        if(entry==found->second.end() || entry->second.running || !entry->second.function)return;
        entry->second.running=true;
        callback=entry->second;
    }
    Invocation(const Invocation&)=delete;
    Invocation& operator=(const Invocation&)=delete;
    ~Invocation(){
        if(!callback.function)return;
        std::lock_guard lock(callbacks_lock);
        const auto found=callbacks.find(owner_);
        if(found==callbacks.end())return;
        const auto entry=found->second.find(thread_);
        if(entry==found->second.end())return;
        if(entry->second.function)entry->second.running=false;
        else found->second.erase(entry);
        if(found->second.empty())callbacks.erase(found);
    }
    Callback callback;
private:
    const WindowsServices* owner_;
    std::uint64_t thread_;
};
}
}
