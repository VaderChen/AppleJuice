#pragma once
#include "windows_esent_state.hpp"
#include "windows_locale_data.hpp"

namespace x64arm::ese_api {

// 所有結構、指標陣列與名稱共用一塊客體配置。取得基址後才換算客體指標。
class InstanceInfoImage {
    esent::Binary bytes_;
    std::vector<std::pair<std::size_t,std::size_t>> pointers_;
    unsigned word_;

    void word(std::size_t offset,std::uint64_t value){
        for(unsigned i=0;i<word_;++i)bytes_[offset+i]=static_cast<std::uint8_t>(value>>(8*i));
    }
    void name(std::size_t field,std::u16string_view value,bool wide){
        pointers_.emplace_back(field,bytes_.size());
        if(wide){
            const auto data=utf16_bytes(value);
            bytes_.insert(bytes_.end(),data.begin(),data.end());
        }else{
            const auto data=windows_nls_encode(value,process_ansi_codepage(),false,"?");
            require(data && !data->used_default,-602);
            bytes_.insert(bytes_.end(),data->bytes.begin(),data->bytes.end());
            bytes_.push_back(0);
        }
    }
    std::size_t count_{};
public:
    // only：只列出這些實例（JetOSSnapshotFreeze／GetFreezeInfo）；nullptr 為執行中（已 JetInit）的全部實例。
    InstanceInfoImage(const EsentState& bridge,bool wide,unsigned word_size,const std::set<std::uint64_t>* only=nullptr):word_(word_size){
        const auto included=[&](std::uint64_t id){
            const auto found=bridge.instances.find(id);if(found==bridge.instances.end())return false;
            return only?only->contains(id):found->second.initialized;};
        for(const auto& [id,instance]:bridge.instances)if(included(id))++count_;
        std::map<std::uint64_t,std::vector<const EsentState::Document*>> attached;
        std::size_t array=count_*6*word_;
        std::size_t arrays_end=array;
        for(const auto& [id,doc]:bridge.documents){
            if(!included(doc.instance))continue;   // 也排除實例已不存在的文件
            const auto& instance=bridge.instances.find(doc.instance)->second;
            // 清單只包含已附加且啟用日誌的資料庫。
            constexpr unsigned read_only=1,recovery_off=8;
            if((doc.flags&(read_only|recovery_off)) || instance.parameters.at(34).text==u"off")continue;
            attached[doc.instance].push_back(&doc);
            arrays_end+=3*word_;
        }
        bytes_.resize(arrays_end);
        std::size_t row=0;
        for(const auto& [id,instance]:bridge.instances){
            if(!included(id))continue;
            const auto& databases=attached[id];
            word(row,id);
            word(row+2*word_,databases.size());
            if(!instance.name.empty())name(row+word_,instance.name,wide);
            if(!databases.empty() || !wide){
                pointers_.emplace_back(row+3*word_,array);
                pointers_.emplace_back(row+4*word_,array+databases.size()*word_);
            }
            for(const auto* doc:databases){
                name(array,doc->path,wide);
                array+=word_;
            }
            // 顯示名稱陣列的元素與已廢棄的 SLV 欄位皆為 NULL。
            array+=2*databases.size()*word_;
            row+=6*word_;
        }
    }
    std::size_t size()const{return bytes_.size();}
    std::size_t count()const{return count_;}
    void write(GuestMemory& memory,std::uint64_t base){
        if(word_==4)require(base<=UINT32_MAX && bytes_.size()<=UINT32_MAX-base,-1011);
        for(const auto& [field,offset]:pointers_)word(field,base+offset);
        if(!bytes_.empty())memory.write(GuestAddress{base},bytes_);
    }
};
}
