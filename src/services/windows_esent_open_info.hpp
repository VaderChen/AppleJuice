#pragma once
#include "windows_esent_file_info.hpp"

namespace x64arm::ese_api {
enum class OpenDbInfo : std::uint32_t {
    Filename, Connect, Country, Lcid, CodePage, Collation, Options, Transactions, Version, Isam,
    FileSize, SpaceOwned, SpaceAvailable, Misc=14, PageSize=17, FileSizeOnDisk=21, SpaceShelved, SplitBuffers
};

inline OpenDbInfo open_db_info_level(std::uint32_t requested){
    return static_cast<OpenDbInfo>(requested&~0x40000000U);
}

inline void write_open_info(GuestMemory& memory,const EsentState::Document& doc,std::uint32_t open_flags,std::uint32_t index_lcid,
                            bool wide,std::uint64_t out,std::uint32_t capacity,std::uint32_t requested,
                            const FileMetadata* file){
    const auto level=open_db_info_level(requested);
    const auto word=[&](std::uint32_t value){
        writable(memory,out,4);
        memory.store(GuestAddress{out},32,value);
    };
    const auto exact_word=[&](std::uint32_t value){
        require(capacity==4,-1047);
        word(value);
    };
    switch(level){
    case OpenDbInfo::Filename:{
        // ANSI 包裝只在原始層級為檔名時才轉碼；其他層級共用寬字元入口。
        if(wide || requested!=0){
            const auto bytes=utf16_bytes(doc.path);
            require(capacity>=bytes.size(),-1038);
            writable(memory,out,bytes.size());memory.write(GuestAddress{out},bytes);
        }else{
            require(capacity<=UINT32_MAX/2,-1011);
            const auto name=utf16_to_ansi(doc.path);
            require(capacity>name.size(),-1038);
            writable(memory,out,name.size()+1);
            memory.write(GuestAddress{out},{reinterpret_cast<const std::uint8_t*>(name.c_str()),name.size()+1});
        }
        break;
    }
    case OpenDbInfo::Connect:
        require(capacity>=1,-1038);
        writable(memory,out,1);memory.store(GuestAddress{out},8,0);
        break;
    case OpenDbInfo::Country:exact_word(1);break;            // ESE 預設國家代碼
    case OpenDbInfo::Lcid:exact_word(index_lcid);break;
    case OpenDbInfo::CodePage:exact_word(1252);break;
    case OpenDbInfo::Collation:exact_word(0);break;
    case OpenDbInfo::Options:exact_word(open_flags&2U);break;
    case OpenDbInfo::Transactions:exact_word(7);break;           // ESE 使用者交易的最大巢狀層級
    case OpenDbInfo::Version:exact_word(doc.data.version);break;
    case OpenDbInfo::Isam:throw Error{-1001};
    case OpenDbInfo::FileSize:case OpenDbInfo::FileSizeOnDisk:{
        require(capacity>=4,-1047);
        require(file && doc.data.page_size,-1022);
        const auto bytes=level==OpenDbInfo::FileSize?file->size:file->compressed_file_size();
        word(static_cast<std::uint32_t>(bytes/doc.data.page_size));
        break;
    }
    case OpenDbInfo::SpaceOwned:case OpenDbInfo::SpaceAvailable:case OpenDbInfo::SpaceShelved:case OpenDbInfo::SplitBuffers:{
        if(level==OpenDbInfo::SpaceOwned)require(capacity==4,-1047);
        else require(capacity>=4,level==OpenDbInfo::SpaceShelved?-1047:-1003);
        const auto count=level==OpenDbInfo::SpaceOwned?esent::SpaceCount::Owned:level==OpenDbInfo::SpaceAvailable?esent::SpaceCount::Available:
                         level==OpenDbInfo::SpaceShelved?esent::SpaceCount::Shelved:esent::SpaceCount::SplitBuffers;
        const auto pages=esent::space_pages(doc.data,1,count);
        if(level==OpenDbInfo::SpaceAvailable || level==OpenDbInfo::SplitBuffers){
            writable(memory,out,capacity);
            memory.fill(GuestAddress{out},0,capacity);
        }
        word(pages);
        break;
    }
    case OpenDbInfo::Misc:{
        const EsentState::FileQuery query{out,0,capacity,static_cast<unsigned>(level)};
        validate_file_query(memory,query);
        const auto& db=doc.data;
        const auto header=std::span(*db.bytes).subspan(db.backup_header?db.page_size:0,db.page_size);
        write_database_misc(memory,query,header);
        break;
    }
    case OpenDbInfo::PageSize:
        require(capacity==4,-1038);word(doc.data.page_size);
        break;
    default:throw Error{-1003};
    }
}
}
