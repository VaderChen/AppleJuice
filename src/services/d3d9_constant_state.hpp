#pragma once
#include "d3d9_constant_layout.h"
#include "x64arm/memory.hpp"
#include <array>
#include <vector>
#include <algorithm>
#include <utility>

namespace x64arm {
// 裝置使用客體常駐資料；複製到 stateblock 時取值，不複製對裝置的借用。
class D3D9ConstantState {
    GuestMemory* memory_{};
    std::uint64_t address_{};
    std::array<std::array<std::vector<std::uint8_t>,3>,2> saved_;
public:
    D3D9ConstantState()=default;
    D3D9ConstantState(const D3D9ConstantState& source){
        for(unsigned stage=0;stage<2;++stage)for(unsigned kind=0;kind<3;++kind)
            saved_[stage][kind]=source.read(stage,kind);
    }
    D3D9ConstantState& operator=(const D3D9ConstantState& source){
        if(this!=&source){D3D9ConstantState copy(source);*this=std::move(copy);}return *this;
    }
    D3D9ConstantState(D3D9ConstantState&&)=default;
    D3D9ConstantState& operator=(D3D9ConstantState&&)=default;
    void bind(GuestMemory& memory,std::uint64_t address){memory_=&memory;address_=address;mark_dirty();}
    // 宿主端寫入（狀態區塊、診斷路徑、清除）後標記全部組別；客體常式只標記自己寫的那一組。
    void mark_dirty(){if(memory_)for(unsigned i=0;i<6;++i)memory_->store(GuestAddress{address_-D9_CONSTANT_DATA+D9_CONSTANT_DIRTY+i},8,1);}
    // 繪製取用：回傳該組自上次取用後是否寫過，並清除旗標（先清再讀資料，之後才完成的寫入會再設回）。未綁定客體資料時一律視為寫過。
    bool take_dirty(unsigned stage,unsigned kind){
        if(!memory_)return true;
        const GuestAddress flag{address_-D9_CONSTANT_DATA+D9_CONSTANT_DIRTY+stage*3+kind};
        if(!memory_->load(flag,8))return false;
        memory_->store(flag,8,0);return true;
    }
    void read_into(unsigned stage,unsigned kind,unsigned first,std::span<std::uint8_t> result)const{
        if(memory_){
            // 多執行緒裝置的客體常式在寫入前後各遞增序號（奇數＝寫入中，見 guest_d3d9_constants.c）：序號前後相同且為偶數才是一致的快照。
            // 寫入者可能正停在全體靜止點，重試有上限，超過就照現況讀取（與單執行緒裝置相同，不阻塞）。其他裝置的序號恆為 0。
            const GuestAddress sequence{address_-D9_CONSTANT_DATA+D9_CONSTANT_SEQUENCE};
            for(unsigned attempt=0;;++attempt){
                const auto before=memory_->load(sequence,32);
                memory_->read(GuestAddress{address_+d9_constant_offset(stage,kind)+first},result);
                if(attempt>=64 || (!(before&1U) && memory_->load(sequence,32)==before))break;
            }
        }
        else if(const auto& saved=saved_[stage][kind];!saved.empty())std::copy_n(saved.begin()+first,result.size(),result.begin());
        else std::fill(result.begin(),result.end(),0);
    }
    std::vector<std::uint8_t> read(unsigned stage,unsigned kind,unsigned first=0,unsigned count=0)const{
        const auto size=d9_constant_limit(stage,kind)*d9_constant_stride(kind);
        if(!count)count=size-first;
        std::vector<std::uint8_t> result(count);
        read_into(stage,kind,first,result);
        return result;
    }
    void write(unsigned stage,unsigned kind,unsigned first,std::span<const std::uint8_t> bytes){
        if(memory_){memory_->write(GuestAddress{address_+d9_constant_offset(stage,kind)+first},bytes);memory_->store(GuestAddress{address_-D9_CONSTANT_DATA+D9_CONSTANT_DIRTY+stage*3+kind},8,1);}
        else {auto& saved=saved_[stage][kind];if(saved.empty())saved.resize(d9_constant_limit(stage,kind)*d9_constant_stride(kind));std::copy(bytes.begin(),bytes.end(),saved.begin()+first);}
    }
    void clear(){
        if(memory_){memory_->fill(GuestAddress{address_},0,D9_CONSTANT_BYTES);mark_dirty();}
        else for(auto& stage:saved_)for(auto& values:stage)values.clear();
    }
};
}
