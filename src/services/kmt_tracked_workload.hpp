#pragma once
#include "kmt_pinned_read.hpp"
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>

namespace x64arm {
struct DXCoreState;
void release_kmt_context_workloads(const std::shared_ptr<DXCoreState>&,std::uint32_t context);

namespace kmt_tracked {
constexpr std::uint32_t invalid=0xc000000dU,unsupported=0xc00000bbU,no_memory=0xc0000017U,
                        busy=0x80000011U,removed=0xc00002b6U,fault=0xc0000005U;
constexpr unsigned max_pairs=32;
using Timestamps=std::array<std::uint64_t,2*max_pairs>;

struct Statistics {
    std::uint64_t count{},missed{};
    std::int64_t minimum{},maximum{},origin{};
    __int128 sum{};
    long double mean{},sum_deviations{};
    bool saturated{};
    void add(std::int64_t offset,bool unable_to_meet){
        minimum=count?std::min(minimum,offset):offset;
        maximum=count?std::max(maximum,offset):offset;
        if(!count)origin=offset;
        ++count;
        sum+=offset;
        const auto centered=static_cast<long double>(static_cast<__int128>(offset)-origin);
        const auto delta=centered-mean;
        mean+=delta/static_cast<long double>(count);
        sum_deviations+=delta*(centered-mean);
        missed+=offset>0;
        saturated=unable_to_meet;
    }
    std::int64_t variance()const{
        if(!count)return 0;
        const auto v=sum_deviations/static_cast<long double>(count);
        return v>=static_cast<long double>(INT64_MAX)?INT64_MAX:static_cast<std::int64_t>(std::max(0.L,v));
    }
};
struct Pair {
    unsigned begin,end;
    bool resume,suspend;
    std::uint64_t id,fence,deadline,frequency,gpu_clock,cpu_clock;
    // 此相容層的 QPC 頻率為 10 MHz，與 HundredNs 單位相同。
    std::optional<std::uint64_t> qpc(std::uint64_t sample)const{
        const __int128 ns=static_cast<__int128>(cpu_clock)+(static_cast<__int128>(sample)-gpu_clock)*10000000/frequency;
        if(ns<0 || ns>UINT64_MAX)return {};
        return static_cast<std::uint64_t>(ns);
    }
};
struct Instance {
    bool suspended{};
    unsigned pairs{};
    std::uint64_t start{},last_end{},active_ticks{};
};
struct Model {
    unsigned max_instances{},max_instance_pairs{};
    enum class Slot {Free,Reserved,Pending};
    std::array<Slot,2*max_pairs> slots{};
    std::map<std::uint64_t,Instance> instances;
    std::vector<Pair> pending;
    Statistics stats;

    std::uint32_t submit(const Pair& pair){
        const auto count=2*max_instance_pairs;
        if(!pair.frequency || pair.begin>=count || pair.end>=count || pair.begin==pair.end ||
           slots[pair.begin]!=Slot::Reserved || slots[pair.end]!=Slot::Reserved)return invalid;
        auto instance=instances.find(pair.id);
        if(pair.resume){
            if(instance==instances.end() || !instance->second.suspended)return invalid;
        }else{
            if(instance!=instances.end())return invalid;
            if(instances.size()>=max_instances)return busy;
            instance=instances.try_emplace(pair.id).first;
        }
        auto& work=instance->second;
        if(++work.pairs>max_instance_pairs)return invalid;
        work.suspended=pair.suspend;
        slots[pair.begin]=slots[pair.end]=Slot::Pending;
        pending.push_back(pair);
        return 0;
    }
    std::optional<unsigned> reserve_slot(){
        const auto end=slots.begin()+2*max_instance_pairs;
        const auto it=std::find(slots.begin(),end,Slot::Free);
        if(it==end)return {};
        *it=Slot::Reserved;
        return static_cast<unsigned>(it-slots.begin());
    }
    std::uint32_t retire(std::uint64_t completed,const Timestamps& ticks){
        // 同一實例的各次 suspend/resume 按提交順序計算；另一實例可以獨立先完成。
        std::set<std::uint64_t> blocked;
        for(auto it=pending.begin();it!=pending.end();){
            const auto& pair=*it;
            if(pair.fence>completed || blocked.contains(pair.id)){blocked.insert(pair.id);++it;continue;}
            const auto start=pair.qpc(ticks[pair.begin]),end=pair.qpc(ticks[pair.end]);
            auto& instance=instances.at(pair.id);
            if(!start || !end || *end<*start || (pair.resume && *start<instance.last_end))return invalid;
            if(!pair.resume)instance.start=*start;
            instance.active_ticks+=*end-*start;
            instance.last_end=*end;
            if(!pair.suspend){
                const auto offset=static_cast<__int128>(*end)-pair.deadline;
                if(offset<INT64_MIN || offset>INT64_MAX)return invalid;
                // 扣除 suspend 空檔後仍無法在期限內執行完，才將這次量到的工作標成飽和。
                const bool saturated=instance.start>pair.deadline || instance.active_ticks>pair.deadline-instance.start;
                stats.add(static_cast<std::int64_t>(offset),saturated);
                instances.erase(pair.id);
            }
            slots[pair.begin]=slots[pair.end]=Slot::Free;
            it=pending.erase(it);
        }
        return 0;
    }
};
struct Workload {
    std::uint32_t device{};
    std::set<std::uint32_t> contexts;
    std::vector<GuestMemory::PinnedSlice> pages;
    Model model;
};
}
}
