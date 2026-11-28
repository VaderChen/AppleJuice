#pragma once
#include "msvcp_lockit_exports.hpp"

namespace x64arm::msvcp_mutex {
enum class Action {Construct, Uninitialized, Destroy, Lock, Unlock};
enum class Storage {Object, Handle, InPlace};
struct Entry {
    std::string_view x86,x64,resident;
    Action action;
    bool member;
    Storage storage{Storage::Object};
};
inline constexpr Entry entries[]{
    {"??0_Mutex@std@@QAE@XZ","??0_Mutex@std@@QEAA@XZ","",Action::Construct,true},
    {"??0_Mutex@std@@QAE@W4_Uninitialized@1@@Z","??0_Mutex@std@@QEAA@W4_Uninitialized@1@@Z","guest_mutex_uninitialized",Action::Uninitialized,true},
    {"??1_Mutex@std@@QAE@XZ","??1_Mutex@std@@QEAA@XZ","",Action::Destroy,true},
    {"?_Lock@_Mutex@std@@QAEXXZ","?_Lock@_Mutex@std@@QEAAXXZ","guest_mutex_enter",Action::Lock,true},
    {"?_Unlock@_Mutex@std@@QAEXXZ","?_Unlock@_Mutex@std@@QEAAXXZ","guest_mutex_leave",Action::Unlock,true},
    {"?_Mutex_ctor@_Mutex@std@@CAXPAV12@@Z","?_Mutex_ctor@_Mutex@std@@CAXPEAV12@@Z","",Action::Construct,false},
    {"?_Mutex_dtor@_Mutex@std@@CAXPAV12@@Z","?_Mutex_dtor@_Mutex@std@@CAXPEAV12@@Z","",Action::Destroy,false},
    {"?_Mutex_Lock@_Mutex@std@@CAXPAV12@@Z","?_Mutex_Lock@_Mutex@std@@CAXPEAV12@@Z","guest_mutex_enter_static",Action::Lock,false},
    {"?_Mutex_Unlock@_Mutex@std@@CAXPAV12@@Z","?_Mutex_Unlock@_Mutex@std@@CAXPEAV12@@Z","guest_mutex_leave_static",Action::Unlock,false},
    {"?_Mtx_new@threads@stdext@@YAXAAPAX@Z","?_Mtx_new@threads@stdext@@YAXAEAPEAX@Z","",Action::Construct,false,Storage::Handle},
    {"?_Mtx_delete@threads@stdext@@YAXPAX@Z","?_Mtx_delete@threads@stdext@@YAXPEAX@Z","",Action::Destroy,false,Storage::Handle},
    {"?_Mtx_lock@threads@stdext@@YAXPAX@Z","?_Mtx_lock@threads@stdext@@YAXPEAX@Z","enter_cs",Action::Lock,false,Storage::Handle},
    {"?_Mtx_unlock@threads@stdext@@YAXPAX@Z","?_Mtx_unlock@threads@stdext@@YAXPEAX@Z","leave_cs",Action::Unlock,false,Storage::Handle},
    {"_Mtxinit","_Mtxinit","",Action::Construct,false,Storage::InPlace},
    {"_Mtxdst","_Mtxdst","",Action::Destroy,false,Storage::InPlace},
    {"_Mtxlock","_Mtxlock","enter_cs",Action::Lock,false,Storage::InPlace},
    {"_Mtxunlock","_Mtxunlock","leave_cs",Action::Unlock,false,Storage::InPlace}
};
inline bool supports(const msvcp_lockit::Module& module,const Entry& e,bool x86){
    if(e.storage!=Storage::Object){
        const unsigned first=e.storage==Storage::Handle?100U:80U;
        return !module.managed && module.version>=first;
    }
    if(module.version<70 || module.version>100 || (module.managed && e.member))return false;
    if(e.action==Action::Uninitialized)return module.version==100;
    return module.version>=80 || (e.member && x86);
}
inline const Entry* find(std::string_view symbol){
    if(symbol.find("_Mutex@std@@")==symbol.npos && !symbol.starts_with("?_Mtx_") && !symbol.starts_with("_Mtx"))return nullptr;
    for(const auto& e:entries)if(e.x86==symbol || e.x64==symbol)return &e;
    return nullptr;
}
}
