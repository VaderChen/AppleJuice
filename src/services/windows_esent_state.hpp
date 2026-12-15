#pragma once
#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/esent_database.hpp"
#include "x64arm/esent_store.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <set>

namespace x64arm {
namespace ese_api {
using Error=esent::store::JetError;   // 與 Store 共用同一錯誤型別
inline void require(bool value,std::int32_t code=-1003){if(!value)throw Error{code};}
inline std::int32_t format_error(const esent::Error& error){
    switch(error.failure){
    case esent::Failure::InvalidHeader:return -1028;
    case esent::Failure::Checksum:return -1018;
    case esent::Failure::Limit:return -1011;
    case esent::Failure::Unsupported:return -1001;
    case esent::Failure::MissingTable:return -1305;
    case esent::Failure::MissingColumn:return -1507;
    case esent::Failure::Corrupt:return -1206;
    }return -1206;
}
inline std::u16string input(const GuestMemory& memory,std::uint64_t address,bool wide){
    return address?(wide?read_utf16(memory,GuestAddress{address},32768):ansi_to_utf16(read_ansi(memory,address))):std::u16string{};
}
inline std::u16string folded(std::u16string text){for(auto& c:text)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return text;}
inline void writable(GuestMemory& memory,std::uint64_t address,std::size_t size){require(address!=0);memory.check(GuestAddress{address},size,Access::Write);}
inline std::int32_t text_output(GuestMemory& memory,std::u16string_view text,bool wide,std::uint64_t address,std::uint32_t capacity){
    require(address!=0);
    const auto narrow=wide?std::string{}:utf16_to_ansi(text);const auto unit=wide?2U:1U;   // A 版使用程序 ANSI 碼頁，與 input() 一致
    const auto length=wide?text.size():narrow.size();const auto count=static_cast<std::size_t>(capacity/unit);
    if(count){const auto copied=std::min(length,count-1);if(wide)memory.write(GuestAddress{address},utf16_bytes(text.substr(0,copied)));
        else {std::vector<std::uint8_t> data(narrow.begin(),narrow.begin()+static_cast<std::ptrdiff_t>(copied));data.push_back(0);memory.write(GuestAddress{address},data);}}
    return count>length?0:-1038;
}
}

// 所有控制代碼皆屬客體程序；資料檔由 Windows 檔案服務持有，沒有宿主路徑旁路。
struct EsentState {
    struct Parameter {std::uint64_t number{};std::u16string text;std::uint32_t mapping_flags{};bool operator==(const Parameter&)const=default;};
    static Parameter default_unicode_index(){return {0x409,{},0x30401};} // en-US，忽略大小寫、假名及字寬
    using Parameters=std::map<std::uint32_t,Parameter>;
    // 外部備份（JetBeginExternalBackup…JetEndExternalBackup）：資料庫檔案以開啟時已提交內容的映像串流。
    struct Backup {
        bool aborted{},logs_listed{},read{};std::uint64_t file{};std::uint32_t database{},page_size{};esent::Binary bytes;std::size_t offset{};
        bool operator==(const Backup&)const=default;
    };
    struct Instance {
        std::u16string name,display;bool initialized{},stopping{};Parameters parameters;
        std::array<std::uint8_t,12> signature{};   // JET_SIGNATURE 的 ulRandom 與 logtimeCreate（JetInit 時產生）
        std::optional<Backup> backup;
        bool operator==(const Instance&)const=default;
    };
    // 作業系統快照（JetOSSnapshot*）：同一時間只有一個。
    enum class SnapshotPhase {Prepared,Frozen,Thawed};
    struct Snapshot {
        std::uint64_t id{};std::uint32_t flags{};SnapshotPhase phase{SnapshotPhase::Prepared};bool failed{};
        std::set<std::uint64_t> prepared,instances;std::uint64_t deadline{};   // 凍結逾時（steady 毫秒）
        bool operator==(const Snapshot&)const=default;
    };
    struct Open {std::uint32_t references{},flags{};bool operator==(const Open&)const=default;};
    struct Session {
        std::uint64_t instance{},busy{},context{},transaction_context{};
        std::uint32_t context_thread{},procid{},transaction_begin{UINT32_MAX},transaction_level{};
        std::uint32_t commit_default{},correlation{},trace_flags{},io_priority{};
        std::optional<std::uint32_t> cache_priority;
        std::uint32_t customer_data{1},precommit_callback{};
        std::array<std::uint8_t,8> operation_context{0,0,0,0x80};
        std::array<std::uint8_t,16> activity_id{};
        std::array<std::string,3> descriptions;
        esent::Binary commit_context;
        std::map<std::uint32_t,Open> databases;
        std::uint64_t snapshot{UINT64_MAX};   // 交易開始時的提交序號（快照隔離）
        bool readonly_transaction{};          // JET_bitTransactionReadOnly
        bool operator==(const Session&)const=default;

        void set_context(std::uint64_t value,std::uint64_t reserved,std::uint32_t thread){
            ese_api::require(value && value!=reserved);
            ese_api::require(!context,-1912);
            context=value;
            context_thread=thread;
        }
        void reset_context(std::uint32_t thread){
            ese_api::require(context && context_thread==thread,-1913);
            context=0;
            context_thread=0;
        }
        void write_info(GuestMemory& memory,std::uint64_t address,std::uint32_t capacity,
                        std::uint32_t level,std::uint8_t bits)const{
            ese_api::require(level==0);
            const auto size=16U+bits/8U;
            ese_api::require(capacity>=size,-1038);
            ese_api::writable(memory,address,size);
            memory.store(GuestAddress{address},32,transaction_begin);
            memory.store(GuestAddress{address+4},32,transaction_level);
            memory.store(GuestAddress{address+8},32,procid);
            memory.store(GuestAddress{address+12},32,0);
            memory.store(GuestAddress{address+16},bits,transaction_context);
        }
    };
    // data 是最後一次讀入或寫回的檔案映像（檔案資訊、標頭）；store 是可寫入的內容，寫回時序列化。
    struct Document {
        std::uint64_t instance{},file{};std::u16string path,key;std::uint32_t flags{},maximum_pages{},requested_pages{};esent::Database data;
        esent::store::Store store;
        bool flushing{};   // 寫回進行中（其他執行緒的寫回請求由進行中的寫回接續完成）
        bool operator==(const Document&)const=default;
    };
    enum class Scan { Off, Adaptive, Forward, Backward };
    enum class Where { Before, At, Gap, After };   // Gap：目前項目已不存在，位於其原本位置
    struct Cursor {
        std::uint64_t instance{},session{};std::uint32_t database{},flags{};std::string table;   // database 0：暫存資料表（EsentState::temp）
        std::string index;                                   // 目前索引（空：主索引或循序）
        std::vector<esent::store::Entry> entries;            // 目前索引在本工作階段檢視下的項目
        // 項目快取：建立時的資料表 stamp、有效快照 min(快照, 提交序號) 與當時的提交序號。
        std::uint64_t built_stamp{},built_snapshot{},built_clock{};bool built{};
        Where where{Where::Before};std::int64_t position{};esent::Binary key,bookmark;
        struct Range {esent::Binary key;bool inclusive{},upper{};bool operator==(const Range&)const=default;};
        struct Search {esent::Binary bytes;std::uint32_t segments{};bool wildcard{};bool operator==(const Search&)const=default;};
        // observed：JET_prepReplaceNoLock 準備時該列最新的提交序號；JetUpdate 時已改變（他人已提交）為寫入衝突。
        struct Update {std::uint32_t prep{};esent::store::Record record;esent::Binary original;std::optional<std::uint64_t> observed;bool operator==(const Update&)const=default;};
        std::optional<Range> range;std::optional<Search> search;std::optional<Update> update;
        std::optional<std::uint64_t> ls;std::uint32_t opened_level{},temp_flags{};bool temporary{};
        Scan scan{Scan::Off};
        bool operator==(const Cursor&)const=default;
    };
    struct Callback {
        std::uint64_t session{},function{},context{};std::uint32_t database{},types{},object{};std::string table;   // object：資料表物件編號（更名與 DDL 回復後仍相同）
        bool operator==(const Callback&)const=default;
    };
    enum class Phase {Start,Attributes,CompressedSize,Opened,Size,Read};
    struct FileQuery {
        std::uint64_t output{},file_size{};
        std::uint32_t capacity{},level{};
        bool operator==(const FileQuery&)const=default;
    };
    struct Operation {
        Phase phase{Phase::Start};std::uint64_t instance{},session{},file{},scratch{},buffer{};
        std::u16string path,key;std::uint32_t flags{},maximum_pages{},saved_error{},requested{};
        std::size_t offset{};esent::Binary bytes;std::optional<FileQuery> query;
        bool operator==(const Operation&)const=default;
    };
    Parameters defaults{{0,{0,u".\\"}},{1,{0,u".\\"}},{2,{0,u".\\"}},{3,{0,u"edb"}},
                        {5,{16,{}}},{6,{300,{}}},{8,{1024,{}}},{16,{0,{}}},{34,{0,u"on"}},{72,default_unicode_index()},{73,{0,{}}},{82,{60000,{}}},{100,{0,{}}},{102,{0,{}}},{156,{0,{}}},{177,{100,{}}}};
    std::map<std::uint64_t,Instance> instances;std::map<std::uint64_t,Session> sessions;
    std::map<std::uint32_t,Document> documents;std::map<std::uint64_t,Cursor> cursors;
    std::map<std::uint64_t,Operation> operations;
    std::set<std::uint64_t> info_buffers;
    esent::store::Store temp;                             // 暫存資料表與資訊清單（不寫入檔案）
    std::uint64_t commit_clock{},next_temp{1};
    std::map<std::uint64_t,Callback> callbacks;           // JetRegisterCallback
    // JET_bitLSTable：以（資料庫、資料表物件編號）為鍵；刪除或更名不改動，DDL 回復後自動對回原資料表，殘留者在卸離或終止時以 FreeTableLS 釋放。
    std::map<std::pair<std::uint32_t,std::uint32_t>,std::uint64_t> table_ls;
    std::optional<Snapshot> snapshot;
    std::uint64_t next_handle{1},next_operation{1},legacy_instance{};std::uint32_t next_database{1},page_size{4096},maximum_instances{16};bool multi_instance{};
    bool operator==(const EsentState&)const=default;
    std::uint64_t handle(){ese_api::require(next_handle<UINT32_MAX,-1011);return next_handle++;}
    Instance& instance(std::uint64_t id){if(!id && !multi_instance)id=legacy_instance;auto it=instances.find(id);ese_api::require(it!=instances.end(),-1115);return it->second;}
    Session& inspect_session(std::uint64_t id){auto it=sessions.find(id);ese_api::require(it!=sessions.end(),-1104);ese_api::require(instance(it->second.instance).initialized,-1029);return it->second;}
    Session& session(std::uint64_t id){auto& s=inspect_session(id);ese_api::require(!s.busy,-1910);return s;}
    Document& attached_document(const Session& s,std::uint32_t id){
        auto it=documents.find(id);
        ese_api::require(it!=documents.end() && it->second.instance==s.instance,-1010);
        return it->second;
    }
    Document& document(std::uint64_t session_id,std::uint32_t id){
        const auto& s=session(session_id);
        auto& doc=attached_document(s,id);
        ese_api::require(s.databases.contains(id),-1203);
        return doc;
    }
    Cursor& cursor(std::uint64_t session_id,std::uint64_t id){(void)session(session_id);auto it=cursors.find(id);ese_api::require(it!=cursors.end() && it->second.session==session_id,-1310);return it->second;}
    // 關閉游標；暫存資料表只屬於開啟它的游標，一併刪除。
    template<class P> void drop_cursors(P&& predicate){
        for(auto it=cursors.begin();it!=cursors.end();){
            if(!predicate(it->second)){++it;continue;}
            if(it->second.temporary)temp.tables.erase(it->second.table);
            it=cursors.erase(it);
        }
    }
    // 結束工作階段：未提交的交易全部回復，游標關閉。
    void end_session(std::uint64_t id){
        auto& s=session(id);ese_api::require(!s.context,-1914);
        for(auto level=s.transaction_level;level>=1;--level){
            esent::store::rollback(temp,id,level);
            for(auto& [doc_id,doc]:documents)if(doc.instance==s.instance)esent::store::rollback(doc.store,id,level);
        }
        drop_cursors([&](const Cursor& c){return c.session==id;});
        sessions.erase(id);
    }
    std::uint64_t add_session(std::uint64_t instance_id){
        auto& inst=instance(instance_id);ese_api::require(inst.initialized,-1029);
        std::set<std::uint32_t> used;
        for(const auto& [id,s]:sessions)if(s.instance==instance_id)used.insert(s.procid);
        ese_api::require(used.size()<inst.parameters.at(5).number,-1101);
        Session s;
        s.instance=instance_id;
        s.commit_default=static_cast<std::uint32_t>(inst.parameters.at(16).number);
        s.procid=1;
        for(const auto procid:used){
            if(procid!=s.procid)break;
            ++s.procid;
        }
        const auto id=handle();sessions.emplace(id,std::move(s));return id;
    }
    // 游標與開啟資料表數的上限（JET_paramMaxCursors 8、JET_paramMaxOpenTables 6）；建立資料表前先核對，避免建立後才開不了游標。
    void check_cursor(const Cursor& value)const{
        const auto& params=instances.at(value.instance).parameters;std::set<std::pair<std::uint32_t,std::string>> tables;std::size_t count=0;
        for(const auto& [id,c]:cursors){(void)id;if(c.instance==value.instance){++count;tables.emplace(c.database,c.table);}}
        ese_api::require(count<params.at(8).number,-1013);tables.emplace(value.database,value.table);
        ese_api::require(tables.size()<=params.at(6).number,-1311);
    }
    std::uint64_t add_cursor(Cursor value){
        check_cursor(value);
        const auto id=handle();cursors.emplace(id,std::move(value));return id;
    }
};
}
