#pragma once

#include "windows_activation_manifest.hpp"
#include "x64arm/memory.hpp"

namespace x64arm::activation {
constexpr std::uint32_t context_magic=0x43617853;
constexpr unsigned context_private_bytes=12;
constexpr std::uint32_t context_zombified=1;
constexpr std::uint32_t guid_magic=0x64487347;
constexpr std::uint32_t frame_heap_allocated=8;
constexpr std::uint64_t caller_frame_tag=1;

struct ContextLayout {
    unsigned unit;
    explicit constexpr ContextLayout(bool x86):unit(x86?4:8){}
    constexpr std::uint8_t bits() const {return static_cast<std::uint8_t>(unit*8);}
    constexpr unsigned size() const {return unit==4?0x12c:0x208;}
    constexpr unsigned data() const {return 8+2*unit;}
    constexpr unsigned callback() const {return data()+unit;}
    constexpr unsigned callback_context() const {return callback()+unit;}
    constexpr unsigned embedded_stack() const {return unit==4?0x184:0x290;}
    constexpr unsigned stack_pointer() const {return unit==4?0x1a8:0x2c8;}
    constexpr unsigned frame_cookie() const {return 3*unit;}
    constexpr unsigned caller_frame() const {return 2*unit;}
};

enum class Notification : std::uint32_t {Destroy=1,Zombify=2,Used=3};

inline std::uint32_t word(const GuestMemory& memory,std::uint64_t address){
    return static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));
}

inline std::u16string short_text(const GuestMemory& memory,std::uint64_t address,std::uint32_t bytes){
    if((bytes&1) || bytes>UINT16_MAX)throw SecurityDescriptorError{87};
    std::u16string text(bytes/2,0);
    for(std::size_t i=0;i<text.size();++i)text[i]=static_cast<char16_t>(memory.load(GuestAddress{address+i*2},16));
    return text;
}

inline bool fits(std::uint64_t size,std::uint64_t offset,std::uint64_t length){
    return offset<=size && length<=size-offset;
}

// 檢查數位清單的直接目錄索引。各查詢再驗證所使用的 section 內容。
inline bool valid_native_data(const GuestMemory& memory,std::uint64_t body) {
    if(word(memory,body)!=data_magic || word(memory,body+8)!=1)return false;
    const auto header=word(memory,body+4),size=word(memory,body+12);
    if(header<32 || size<header)return false;
    memory.check(GuestAddress{body},size,Access::Read);
    const auto check_table=[&](std::uint32_t offset,unsigned minimum,unsigned entry_size,unsigned count_at,
                               unsigned entries_at)->std::optional<std::pair<unsigned,unsigned>>{
        if(!offset)return std::pair{0U,0U};
        if(offset<header || !fits(size,offset,minimum))return {};
        const auto count=word(memory,body+offset+count_at),entries=word(memory,body+offset+entries_at);
        const auto table_header=word(memory,body+offset);
        if(table_header<minimum || !fits(size,offset,table_header) ||
           (count && (entries<header || !fits(size,entries,std::uint64_t{count}*entry_size))))return {};
        return std::pair{count,entries};
    };
    const auto toc=check_table(word(memory,body+16),16,16,4,8);
    const auto extended=check_table(word(memory,body+20),16,24,4,8);
    const auto roster=check_table(word(memory,body+24),20,24,8,12);
    if(!toc || !extended || !roster)return false;
    for(unsigned i=0;i<toc->first;++i){
        const auto entry=body+toc->second+std::uint64_t{i}*16;
        const auto offset=word(memory,entry+4),length=word(memory,entry+8);
        if(offset<header || !fits(size,offset,length))return false;
    }
    return true;
}

struct KeyedData {
    std::uint64_t base{},data{},global{};
    std::uint32_t size{},data_size{},global_size{},assembly{},version{};
};

struct SectionView {std::uint64_t base;std::uint32_t size;};
inline std::optional<SectionView> select_section(const GuestMemory& memory,std::uint64_t body,unsigned id,unsigned format){
    if(!body || word(memory,body)!=data_magic)return {};
    const auto size=word(memory,body+12),toc=word(memory,body+16);
    if(!toc || !fits(size,toc,16))return {};
    const auto count=word(memory,body+toc+4),list=word(memory,body+toc+8);
    if(!fits(size,list,std::uint64_t{count}*16))return {};
    for(std::uint32_t i=0;i<count;++i){
        const auto item=body+list+std::uint64_t{i}*16;
        if(word(memory,item)!=id || word(memory,item+12)!=format)continue;
        const auto offset=word(memory,item+4),length=word(memory,item+8);
        if(fits(size,offset,length))return SectionView{body+offset,length};
        return {};
    }
    return {};
}

inline std::optional<KeyedData> find_string(const GuestMemory& memory,std::uint64_t body,unsigned id,
                                            std::u16string_view key,std::u16string_view ns={}) {
    const auto view=select_section(memory,body,id,1);
    if(view && view->size>=44 && word(memory,view->base)==string_magic){
        const auto [section,length]=*view;
        const auto elements=word(memory,section+20),entries=word(memory,section+24);
        if(!fits(length,entries,std::uint64_t{elements}*24))return {};
        const bool ignore_case=(word(memory,section+16)&1) && id!=settings_section;
        const auto target=ignore_case?fold(std::u16string(key)):std::u16string(key);
        for(std::uint32_t j=0;j<elements;++j){
            const auto entry=section+entries+std::uint64_t{j}*24;
            const auto key_offset=word(memory,entry+4),key_size=word(memory,entry+8);
            if(key_size!=key.size()*2 || !fits(length,key_offset,key_size))continue;
            auto name=short_text(memory,section+key_offset,key_size);
            if(ignore_case)name=fold(std::move(name));
            if(name!=target)continue;
            const auto data=word(memory,entry+12),data_size=word(memory,entry+16);
            if(!fits(length,data,data_size))return {};
            if(!ns.empty()){
                if(data_size<32)return {};
                const auto ns_length=word(memory,section+data+8),ns_offset=word(memory,section+data+12);
                if(ns_length!=ns.size()*2 || !fits(data_size,ns_offset,ns_length) ||
                   short_text(memory,section+data+ns_offset,ns_length)!=ns)continue;
            }
            const auto global=word(memory,section+36),global_size=word(memory,section+40);
            if(global_size && !fits(length,global,global_size))return {};
            return KeyedData{section,section+data,global_size?section+global:0,length,data_size,global_size,
                             word(memory,entry+20),word(memory,section+12)};
        }
    }
    return {};
}

inline std::optional<KeyedData> find_guid(const GuestMemory& memory,std::uint64_t body,unsigned id,
                                        const std::array<std::uint8_t,16>& key) {
    const auto view=select_section(memory,body,id,2);
    if(!view || view->size<40 || word(memory,view->base)!=guid_magic)return {};
    const auto [section,length]=*view;
    const auto count=word(memory,section+20),entries=word(memory,section+24);
    if(!fits(length,entries,std::uint64_t{count}*28))return {};
    for(unsigned i=0;i<count;++i){
        const auto entry=section+entries+std::uint64_t{i}*28;
        std::array<std::uint8_t,16> id_bytes{};
        memory.read(GuestAddress{entry},id_bytes);
        if(id_bytes!=key)continue;
        const auto data=word(memory,entry+16),size=word(memory,entry+20);
        const auto global=word(memory,section+32),global_size=word(memory,section+36);
        if(!fits(length,data,size) || (global_size && !fits(length,global,global_size)))return {};
        return KeyedData{section,section+data,global_size?section+global:0,length,size,global_size,
                         word(memory,entry+24),word(memory,section+12)};
    }
    return {};
}
}
