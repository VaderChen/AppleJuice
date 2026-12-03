// Shell 的 BagMRU 每層以數字值記錄一段 PIDL，同名子機碼保存其子項目。
// NodeSlot 對應 Bags 下的編號。只有寫入才配置槽位，讀取不製造空白設定。
#pragma once
#include "registry_direct_write.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <optional>

namespace x64arm::shell_view {
using Item = std::vector<std::uint8_t>;
inline std::u16string decimal(std::uint32_t n){
    const auto s=std::to_string(n);return {s.begin(),s.end()};
}
inline std::optional<std::uint32_t> number(std::u16string_view name){
    if(name.empty() || (name.size()>1 && name.front()==u'0'))return {};
    std::uint32_t n=0;
    for(auto c:name){
        if(c<u'0' || c>u'9' || n>(UINT32_MAX-(c-u'0'))/10)return {};
        n=n*10+(c-u'0');
    }
    return n;
}
inline std::uint32_t word(const Item& b,std::size_t i){
    return b[i]|(std::uint32_t(b[i+1])<<8)|(std::uint32_t(b[i+2])<<16)|(std::uint32_t(b[i+3])<<24);
}
inline void append_word(Item& b,std::uint32_t n){
    for(unsigned i=0;i<4;++i)b.push_back(static_cast<std::uint8_t>(n>>(8*i)));
}
inline bool same_item(const Item& stored,const Item& item){
    if(stored.size()!=item.size() && !(stored.size()==item.size()+2 && !stored[item.size()] && !stored.back()))return false;
    if(std::equal(item.begin(),item.end(),stored.begin()))return true;
    if(item.size()<6 || item.size()%2 || (item[2]!=0x2f && item[2]!=0x31) ||
       !std::equal(item.begin(),item.begin()+4,stored.begin()))return false;
    for(std::size_t i=4;i<item.size();i+=2){
        auto ch=[i](const Item& data){return unicode_case_unit(static_cast<char16_t>(data[i]|(data[i+1]<<8)),false);};
        if(ch(item)!=ch(stored))return false;
    }
    return true;
}
inline void remove_value(RegistryState& reg,const std::u16string& key,const std::u16string& name){
    auto& values=reg.keys.at(key);
    if(auto it=values.find(name);it!=values.end()){
        reg.bytes-=it->second.bytes.size();--reg.values;values.erase(it);
    }
}
// 只淘汰有 NodeSlot 的資料夾。預設值與其子資料夾各有獨立生命週期。
template<class Access>
void prune_empty(RegistryState& reg,const std::u16string& tree,std::u16string node,
                 const std::u16string& keep,Access access,std::uint64_t now){
    while(node!=tree && !(keep==node || keep.starts_with(node+u"\\"))){
        const auto& values=reg.keys.at(node);
        if(values.size()>(values.contains(u"mrulistex")?1U:0U))break;
        const auto child=reg.keys.lower_bound(node+u"\\");
        if(child!=reg.keys.end() && child->first.starts_with(node+u"\\"))break;
        const auto last=node.rfind(u'\\');
        const auto parent=node.substr(0,last),name=node.substr(last+1);
        const auto id=number(name);
        if(!id || !access(node,0x10000) || !access(parent,2))break;
        registry_direct::erase_tree(reg,node);
        remove_value(reg,parent,name);
        const auto* old=registry_direct::find_value(reg,parent,u"MRUListEx");
        Item order;
        if(old && old->type==3)for(std::size_t i=0;i+4<=old->bytes.size();i+=4){
            const auto sibling=word(old->bytes,i);
            if(sibling==UINT32_MAX)break;
            if(sibling!=*id)append_word(order,sibling);
        }
        append_word(order,UINT32_MAX);
        registry_direct::put_value(reg,parent,u"MRUListEx",3,std::move(order),now);
        node=parent;
    }
}
template<class Access>
std::uint32_t reserve_slot(RegistryState& reg,const std::u16string& base,const std::u16string& node,
                           Access access,std::uint64_t now,std::uint32_t& slot){
    const auto bags=base+u"\\bags",tree=base+u"\\bagmru";
    const auto* limit=registry_direct::find_value(reg,base,u"BagMRU Size");
    const auto capacity=limit && limit->type==4 && limit->bytes.size()==4?std::max(1U,word(limit->bytes,0)):5000U;
    std::vector<std::pair<std::uint64_t,std::u16string>> owners;
    std::uint32_t highest=0;
    auto it=reg.keys.lower_bound(tree);
    for(;it!=reg.keys.end() && it->first.starts_with(tree);++it){
        if(it->first!=tree && it->first[tree.size()]!=u'\\')continue;
        const auto v=it->second.find(u"nodeslot");
        if(v==it->second.end() || v->second.type!=4 || v->second.bytes.size()!=4)continue;
        highest=std::max(highest,word(v->second.bytes,0));
        const auto stamp=reg.modified_times.find(it->first);
        owners.emplace_back(stamp==reg.modified_times.end()?0:stamp->second,it->first);
    }
    if(!access(bags,4))return 5;
    do{
        if(highest==UINT32_MAX)return 8;
        slot=++highest;
    }while(reg.keys.contains(bags+u"\\"+decimal(slot)));
    if(owners.size()>=capacity){
        std::sort(owners.begin(),owners.end());
        for(std::size_t i=0;i<=owners.size()-capacity;++i){
            const auto& old=owners[i].second;
            const auto* old_slot=registry_direct::find_value(reg,old,u"NodeSlot");
            auto key=bags+u"\\"+decimal(word(old_slot->bytes,0));
            if(!access(old,2) || !access(key,0x10000))return 5;
            const auto prefix=key+u"\\";
            for(auto k=reg.keys.lower_bound(prefix);k!=reg.keys.end() && k->first.starts_with(prefix);++k)
                if(!access(k->first,0x10000))return 5;
            registry_direct::erase_tree(reg,key);
            remove_value(reg,old,u"nodeslot");
            prune_empty(reg,tree,old,node,access,now);
        }
    }
    Item data;append_word(data,slot);
    registry_direct::put_value(reg,node,u"NodeSlot",4,std::move(data),now);
    registry_direct::ensure_key(reg,bags+u"\\"+decimal(slot),now);
    return 0;
}
// slots 包含桌面與每一層祖先，未設 NodeSlot 的層級以零表示。
template<class Access>
std::uint32_t folder_slots(RegistryState& reg,const std::u16string& base,const std::vector<Item>& items,
                           bool write,std::uint64_t now,Access access,std::vector<std::uint32_t>& slots,
                           std::u16string& leaf){
    auto node=base+u"\\bagmru";
    for(std::size_t depth=0;;++depth){
        if(!access(node,write?7:1))return 5;
        const auto* value=registry_direct::find_value(reg,node,u"NodeSlot");
        auto slot=value && value->type==4 && value->bytes.size()==4?word(value->bytes,0):0;
        if(depth==items.size() && write && !slot){
            if(auto error=reserve_slot(reg,base,node,access,now,slot))return error;
        }
        if(depth==items.size() && write)reg.modified_times[node]=now;
        slots.push_back(slot);
        if(depth==items.size()){leaf=node;return 0;}
        const auto it=reg.keys.find(node);
        std::uint32_t id=0,next=0;bool found=false;
        if(it!=reg.keys.end())for(const auto& [name,v]:it->second){
            const auto n=number(name);
            if(!n || *n==UINT32_MAX)continue;
            next=std::max(next,*n+1);
            if(v.type==3 && same_item(v.bytes,items[depth])){id=*n;found=true;break;}
        }
        if(!found){
            if(!write){slots.resize(items.size()+1,0);return 0;}
            if(next==UINT32_MAX)return 8;
            id=next;
            Item data=items[depth];data.resize(data.size()+2);
            registry_direct::put_value(reg,node,decimal(id),3,std::move(data),now);
        }
        if(write){
            Item order;append_word(order,id);
            const auto* old=registry_direct::find_value(reg,node,u"MRUListEx");
            if(old && old->type==3)for(std::size_t i=0;i+4<=old->bytes.size();i+=4){
                const auto sibling=word(old->bytes,i);
                if(sibling==UINT32_MAX)break;
                if(sibling!=id)append_word(order,sibling);
            }
            append_word(order,UINT32_MAX);
            registry_direct::put_value(reg,node,u"MRUListEx",3,std::move(order),now);
        }
        node+=u"\\"+decimal(id);
    }
}
}
