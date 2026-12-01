#pragma once
#include <string_view>

namespace x64arm::concrt_resource {
using std::string_view;
enum class Query { ContextId,SchedulerId,Processors,Nodes,OsVersion,Log2 };
struct Entry {
    Query query;
    string_view win32,win64,routine;
    string_view symbol(bool x86) const {return x86?win32:win64;}
};
inline constexpr Entry entries[]{
    {Query::ContextId,"?GetExecutionContextId@Concurrency@@YAIXZ","?GetExecutionContextId@Concurrency@@YAIXZ","resource_context_id"},
    {Query::SchedulerId,"?GetSchedulerId@Concurrency@@YAIXZ","?GetSchedulerId@Concurrency@@YAIXZ","resource_scheduler_id"},
    {Query::Processors,"?GetProcessorCount@Concurrency@@YAIXZ","?GetProcessorCount@Concurrency@@YAIXZ","resource_processor_count"},
    {Query::Nodes,"?GetProcessorNodeCount@Concurrency@@YAIXZ","?GetProcessorNodeCount@Concurrency@@YAIXZ","resource_nodes"},
    {Query::OsVersion,"?GetOSVersion@Concurrency@@YA?AW4OSVersion@IResourceManager@1@XZ","?GetOSVersion@Concurrency@@YA?AW4OSVersion@IResourceManager@1@XZ","resource_os_version"},
    {Query::Log2,"?Log2@details@Concurrency@@YAKI@Z","?Log2@details@Concurrency@@YAK_K@Z","resource_log2"}
};
inline constexpr string_view providers[]{"msvcr100.dll","msvcr110.dll","msvcr120.dll","msvcr120_app.dll","concrt140.dll"};
inline const Entry* find(string_view name){
    if(!name.starts_with("?Get") && !name.starts_with("?Log2@"))return nullptr;
    for(const auto& e:entries)if(e.win32==name || e.win64==name)return &e;
    return nullptr;
}
inline bool supported(string_view dll){
    for(const auto name:providers)if(name==dll)return true;
    return false;
}
inline string_view routine(const Entry& entry,string_view dll){
    return entry.query==Query::OsVersion && dll=="msvcr100.dll"?"resource_os_version10":entry.routine;
}
unsigned node_count(unsigned processors);
}
