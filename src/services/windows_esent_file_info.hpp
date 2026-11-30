#pragma once
#include "windows_esent_state.hpp"

namespace x64arm::ese_api {
enum class FileInfo : std::uint32_t { Size=10, Upgrade=13, Misc=14, InUse=15, PageSize=17, Type=19, SizeOnDisk=21 };

inline void validate_file_query(GuestMemory& memory,const EsentState::FileQuery& query){
    const auto size=query.capacity;
    switch(static_cast<FileInfo>(query.level)){
    case FileInfo::Size:case FileInfo::SizeOnDisk:require(size==8,-1047);break;
    case FileInfo::Type:case FileInfo::PageSize:case FileInfo::InUse:require(size==4,-1047);break;
    case FileInfo::Upgrade:require(size==28,-1047);break;
    case FileInfo::Misc:{
        constexpr std::array<unsigned,7> versions{216,296,300,348,380,400,416};
        require(std::find(versions.begin(),versions.end(),size)!=versions.end(),-1047);
        break;
    }
    default:throw Error{-1003};
    }
    writable(memory,query.output,size);
    if(query.level==static_cast<unsigned>(FileInfo::Upgrade))require(memory.load(GuestAddress{query.output},32)==size);
}

inline std::uint32_t header_word(std::span<const std::uint8_t> header,unsigned offset){
    return std::uint32_t{header[offset]} | std::uint32_t{header[offset+1]}<<8 |
           std::uint32_t{header[offset+2]}<<16 | std::uint32_t{header[offset+3]}<<24;
}

// 依客體要求的 JET_DBINFOMISC 版本寫入，欄位只取自已通過校驗的主或備援標頭。
inline void write_database_misc(GuestMemory& memory,const EsentState::FileQuery& query,std::span<const std::uint8_t> header){
    const auto address=query.output;
    const auto copy=[&](unsigned target,unsigned source,unsigned size){
        memory.write(GuestAddress{address+target},header.subspan(source,size));
    };
    const auto word=[&](unsigned target,std::uint32_t value){memory.store(GuestAddress{address+target},32,value);};
    const auto backup=[&](unsigned target,unsigned source,unsigned type){
        copy(target,source,24);
        const auto flag=(header[source+15]&0xfeU) | (header_word(header,type)==1);
        memory.store(GuestAddress{address+target+15},8,flag);
    };
    copy(0,8,4);                       // 格式版本與更新號
    copy(4,232,4);
    copy(8,24,80);                     // 資料庫簽章、狀態及最近掛載位置
    copy(88,108,28);                   // 日誌簽章
    backup(116,136,356);
    backup(140,160,360);
    copy(164,184,24);
    word(188,header[208]&1U);
    copy(196,216,16);                  // OS 版本；保留的 fUpgradeDb 不寫入
    word(212,static_cast<std::uint32_t>(header.size()));
    if(query.capacity==216)return;
    copy(216,296,8);                   // 必要日誌範圍與建立時間
    copy(224,348,8);
    copy(232,240,12);                  // 修復與校驗統計
    copy(244,364,52);
    if(query.capacity==296)return;
    copy(296,416,4);
    if(query.capacity==300)return;
    backup(300,420,468);
    backup(324,444,472);
    if(query.capacity==348)return;
    copy(348,476,32);                  // 增量重建及頁面修補統計
    if(query.capacity==380)return;
    copy(380,516,16);
    const auto next=header_word(header,532);
    word(396,next?next-1:0);
    if(query.capacity==416)copy(400,564,16);
}

inline std::int32_t write_file_header_info(GuestMemory& memory,const EsentState::FileQuery& query,
        std::span<const std::uint8_t> header,std::u16string_view path){
    writable(memory,query.output,query.capacity);
    const auto level=static_cast<FileInfo>(query.level);
    if(level==FileInfo::Upgrade){
        const auto total=query.file_size;
        const auto word=[&](unsigned offset,std::uint32_t value){memory.store(GuestAddress{query.output+offset},32,value);};
        memory.store(GuestAddress{query.output+4},64,total);
        memory.store(GuestAddress{query.output+12},64,(total>>6)*10+((total&63)*10>>6));
        word(20,static_cast<std::uint32_t>((total*3600)>>30));
        const auto version=!header.empty() && header_word(header,4)==0x89abcdef?header_word(header,8):0;
        const auto name=path.substr(path.find_last_of(u"\\/")+1);
        const bool legacy=version==0x500 || version==0x550 || (version==0x400 && folded(std::u16string(name))==u"dir.edb");
        word(24,version==0x620?2U:static_cast<unsigned>(legacy));
        return version==0x620 && header_word(header,52)==4?-563:0;
    }
    require(!header.empty(),-1018);
    const auto type=header_word(header,667);
    switch(level){
    case FileInfo::Misc:
        require(type==1,-1812);
        write_database_misc(memory,query,header);
        break;
    case FileInfo::Type:memory.store(GuestAddress{query.output},32,type<12?type:0);break;
    case FileInfo::PageSize:memory.store(GuestAddress{query.output},32,header.size());break;
    default:throw Error{-1003};
    }
    return 0;
}
}
