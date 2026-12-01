#pragma once
#include <string_view>

namespace x64arm::concrt_timer {
using std::string_view;
enum Method { Construct, Destruct, Destruct10, Start, Stop, GetQueue };
struct Entry {Method method;string_view win32,win64;};
inline constexpr Entry methods[]{
    {Construct,"??0_Timer@details@Concurrency@@IAE@I_N@Z","??0_Timer@details@Concurrency@@IEAA@I_N@Z"},
    {Destruct,"??1_Timer@details@Concurrency@@MAE@XZ","??1_Timer@details@Concurrency@@MEAA@XZ"},
    {Destruct10,"??1_Timer@details@Concurrency@@IAE@XZ","??1_Timer@details@Concurrency@@IEAA@XZ"},
    {Start,"?_Start@_Timer@details@Concurrency@@IAEXXZ","?_Start@_Timer@details@Concurrency@@IEAAXXZ"},
    {Stop,"?_Stop@_Timer@details@Concurrency@@IAEXXZ","?_Stop@_Timer@details@Concurrency@@IEAAXXZ"},
    {GetQueue,"?GetSharedTimerQueue@details@Concurrency@@YAPAXXZ","?GetSharedTimerQueue@details@Concurrency@@YAPEAXXZ"}
};
struct Provider {string_view dll;bool vc10;string_view queue;};
inline constexpr Provider providers[]{
    {"msvcr100.dll",true,"timer_queue100"},{"msvcr110.dll",false,"timer_queue110"},
    {"msvcr120.dll",false,"timer_queue120"},{"msvcr120_app.dll",false,"timer_queue120"},
    {"concrt140.dll",false,"timer_queue140"}
};
inline const Entry* find(string_view symbol){
    if(symbol.find("_Timer@details@Concurrency@@")==symbol.npos && !symbol.starts_with("?GetSharedTimerQueue@"))return nullptr;
    for(const auto& e:methods)if(symbol==e.win32 || symbol==e.win64)return &e;
    return nullptr;
}
inline const Provider* provider(string_view dll){
    for(const auto& p:providers)if(dll==p.dll)return &p;
    return nullptr;
}
inline bool supports(const Entry& e,const Provider& p){
    return (e.method!=Destruct || !p.vc10) && (e.method!=Destruct10 || p.vc10);
}
inline string_view routine(const Entry& e,const Provider& p){
    switch(e.method){
    case Construct:return p.vc10?"timer_construct10":"timer_construct";
    case Destruct:return "timer_destruct";
    case Destruct10:return "timer_destruct10";
    case Start:return p.vc10?"timer_start10":"timer_start";
    case Stop:return "timer_stop";
    case GetQueue:return p.queue;
    }
    return {};
}
}
