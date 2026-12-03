#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm { struct RegistryState; }
namespace x64arm::cng_config {
inline constexpr std::u16string_view storage_provider=u"Microsoft Software Key Storage Provider";
std::vector<std::u16string> storage_provider_names(const RegistryState&);
struct Interface {
    std::uint32_t id{},flags{};
    std::vector<std::u16string> functions;
};
struct Image {
    std::u16string path;
    std::vector<Interface> interfaces;
};
struct Provider {
    std::u16string name;
    std::vector<std::u16string> aliases;
    std::array<std::optional<Image>,2> images;
};
struct Reference {
    std::uint32_t interface_id{};
    std::u16string function,provider;
    std::map<std::u16string,std::span<const std::uint8_t>> properties;
    std::array<std::optional<std::pair<std::u16string,std::uint32_t>>,2> images;
};

// Windows 以單一 BCryptFreeBuffer 區塊交付多層指標。先用偏移配置欄位，
// 待宿主知道客體緩衝區位址後才寫入指標，配置與呼叫者緩衝區共用版面。
class ProviderBuffer {
    const unsigned unit_;
    const std::size_t limit_;
    std::vector<std::uint8_t> bytes_;
    std::vector<std::pair<std::size_t,std::size_t>> links_;

    std::size_t reserve(std::size_t size,unsigned alignment){
        const auto start=(bytes_.size()+alignment-1)&~std::size_t(alignment-1);
        if(start>limit_ || size>limit_-start)throw std::length_error("CNG 提供者資料超過客體容量");
        bytes_.resize(start+size);
        return start;
    }
    void number(std::size_t at,std::uint64_t value,unsigned width){
        for(unsigned i=0;i<width;++i)bytes_[at+i]=static_cast<std::uint8_t>(value>>(8*i));
    }
    std::size_t child(std::size_t pointer,std::size_t size,unsigned alignment){
        const auto at=reserve(size,alignment);
        links_.emplace_back(pointer,at);
        return at;
    }
    void string(std::size_t pointer,const std::u16string& name){
        auto at=child(pointer,(name.size()+1)*2,2);
        for(char16_t c:name){number(at,c,2);at+=2;}
    }
    template<class Range,class Write>
    void list(std::size_t count,std::size_t pointer,const Range& entries,const Write& write){
        number(count,entries.size(),4);
        if(entries.empty())return;
        auto slot=child(pointer,entries.size()*unit_,unit_);
        for(const auto& entry:entries){write(slot,entry);slot+=unit_;}
    }
public:
    ProviderBuffer(unsigned unit,std::size_t limit):unit_(unit),limit_(std::min<std::size_t>(limit,UINT32_MAX)){}
    std::size_t size() const {return bytes_.size();}
    std::span<const std::uint8_t> at(std::uint64_t base){
        for(const auto& [pointer,offset]:links_)number(pointer,base+offset,unit_);
        return bytes_;
    }
    void storage_names(const std::vector<std::u16string>& names){
        // 每列是名稱與選用註解兩個客體指標。登錄的 KSP 沒有提供註解欄。
        const auto row_size=2U*unit_;
        auto row=reserve(names.size()*row_size,unit_);
        for(const auto& name:names){
            string(row,name);
            row+=row_size;
        }
    }
    void registration(const Provider& provider){
        const auto root=reserve(4*unit_,unit_);
        list(root,root+unit_,provider.aliases,[&](auto slot,const auto& alias){string(slot,alias);});
        for(unsigned i=0;i<provider.images.size();++i){
            if(!provider.images[i])continue;
            const auto& image=*provider.images[i];
            const auto desc=child(root+(2+i)*unit_,3*unit_,unit_);
            string(desc,image.path);
            list(desc+unit_,desc+2*unit_,image.interfaces,[&](auto slot,const Interface& iface){
                const unsigned array_offset=unit_==4?12:16;
                const auto data=child(slot,array_offset+unit_,unit_);
                number(data,iface.id,4);number(data+4,iface.flags,4);
                list(data+8,data+array_offset,iface.functions,[&](auto field,const auto& name){string(field,name);});
            });
        }
    }
    void references(const std::vector<Reference>& refs){
        const auto root=reserve(2*unit_,unit_);
        list(root,root+unit_,refs,[&](auto slot,const Reference& ref){
            const auto row=child(slot,7*unit_,unit_);
            number(row,ref.interface_id,4);string(row+unit_,ref.function);string(row+2*unit_,ref.provider);
            list(row+3*unit_,row+4*unit_,ref.properties,[&](auto field,const auto& item){
                const auto prop=child(field,3*unit_,unit_);
                string(prop,item.first);number(prop+unit_,item.second.size(),4);
                if(!item.second.empty()){
                    const auto at=child(prop+2*unit_,item.second.size(),1);
                    std::copy(item.second.begin(),item.second.end(),std::span(bytes_).subspan(at).begin());
                }
            });
            for(unsigned i=0;i<ref.images.size();++i)if(ref.images[i]){
                const auto image=child(row+(5+i)*unit_,2*unit_,unit_);
                string(image,ref.images[i]->first);number(image+unit_,ref.images[i]->second,4);
            }
        });
    }
};
}
