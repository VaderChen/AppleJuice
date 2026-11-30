#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>

namespace x64arm::mf {
// 每份請求各有生命週期。生效的最短期限以 100 ns 計，自工作提交至該佇列時起算。
class WorkDeadlines {
    struct Budget {
        std::uint64_t pre{UINT64_MAX},due{UINT64_MAX};
        void include(Budget rhs){
            pre=std::min(pre,rhs.pre);
            due=std::min(due,rhs.due);
        }
    };
    struct Request {std::uint32_t queue;Budget budget;};
    std::map<std::uint64_t,Request> requests_;
    std::map<std::uint32_t,Budget> budgets_;

    static std::uint64_t after(std::uint64_t start,std::uint64_t interval){
        return interval>UINT64_MAX-start?UINT64_MAX:start+interval;
    }
    static std::uint32_t canonical(std::uint32_t queue){return queue?queue:1U;}
public:
    bool empty() const {return requests_.empty();}
    bool add(std::uint64_t handle,std::uint32_t queue,std::uint64_t due,std::uint64_t pre){
        queue=canonical(queue);
        const Budget budget{pre?std::min(pre,due):due,due};
        if(!requests_.emplace(handle,Request{queue,budget}).second)return false;
        try{budgets_[queue].include(budget);}
        catch(...){requests_.erase(handle);throw;}
        return true;
    }
    bool cancel(std::uint64_t handle){
        const auto found=requests_.find(handle);
        if(found==requests_.end())return false;
        const auto queue=found->second.queue;
        requests_.erase(found);
        Budget remaining;
        bool any=false;
        for(const auto& [id,r]:requests_)
            if(r.queue==queue){remaining.include(r.budget);any=true;}
        if(any)budgets_.at(queue)=remaining;
        else budgets_.erase(queue);
        return true;
    }
    bool remove_queue(std::uint32_t queue){
        queue=canonical(queue);
        if(!budgets_.erase(queue))return false;
        std::erase_if(requests_,[&](const auto& r){return r.second.queue==queue;});
        return true;
    }
    void clear(){requests_.clear();budgets_.clear();}
    std::pair<std::uint64_t,std::uint64_t> targets(std::uint32_t queue,std::uint64_t start) const {
        const auto found=budgets_.find(canonical(queue));
        if(found==budgets_.end())return {UINT64_MAX,UINT64_MAX};
        return {after(start,found->second.pre),after(start,found->second.due)};
    }
    unsigned boost(std::uint32_t queue,std::uint64_t start,std::uint64_t now) const {
        if(!budgets_.contains(canonical(queue)))return 0;
        const auto [pre,due]=targets(queue,start);
        return now>=due?3:now>=pre?2:1;
    }

    // 工作本身的優先權先於期限。同優先權採最早期限，相同期限維持原有順序。
    template<class Items,class Available>
    auto next(Items& items,std::uint64_t now,Available available) const {
        auto best=items.end();
        std::pair<std::uint64_t,std::uint64_t> earliest;
        for(auto it=items.begin();it!=items.end();++it){
            if(best!=items.end() && it->priority<best->priority)break;
            if(!available(it->queue))continue;
            const auto [pre,due]=targets(it->queue,it->submitted);
            const auto when=std::pair{now<pre?pre:due,due};
            if(best==items.end() || when<earliest){best=it;earliest=when;}
        }
        return best;
    }
};
}
