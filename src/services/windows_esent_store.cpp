#include "windows_esent_data.hpp"
#include "windows_esent_instance_info.hpp"
#include "service_callback_task.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_version.hpp"
#include <chrono>
#include <functional>
#include <ctime>

// 需要呼叫客體的 ESE 操作（協程）：建立資料庫、提交後寫回檔案（WriteFile 經客體 kernel32，與附加時的檔案控制代碼相同）、
// 插入／取代／刪除的資料表回呼、使用者定義預設值、JetEnumerateColumns 的配置函式與 LS 釋放回呼。
// 每次 co_await 後其他執行緒可能進入 ESE：重新取得狀態並依編號重新尋找游標與資料庫。
namespace x64arm {
namespace {
namespace es=esent::store;
using ese_api::require;
enum : std::uint32_t {
    cb_before_insert=2,cb_after_insert=4,cb_before_replace=8,cb_after_replace=0x10,cb_before_delete=0x20,cb_after_delete=0x40,
    cb_user_default=0x80,cb_free_cursor_ls=0x200,cb_free_table_ls=0x400};
using ese_api::logtime_now;using ese_api::serialize_options;
// 表格上登錄的回呼（JetRegisterCallback）：依登錄順序
std::vector<std::pair<std::uint64_t,std::uint64_t>> registered(const EsentState& b,std::uint32_t database,std::uint32_t object,std::uint32_t type){
    std::vector<std::pair<std::uint64_t,std::uint64_t>> out;
    for(const auto& [id,c]:b.callbacks)if(c.database==database && c.object==object && (c.types&type))out.emplace_back(c.function,c.context);
    return out;
}
bool persisted_enabled(const EsentState& b,std::uint64_t instance){return b.instances.contains(instance) && b.instances.at(instance).parameters.at(156).number!=0;}
bool has_callbacks(const EsentState& b,const EsentState::Cursor& c,std::uint32_t types){
    if(c.temporary)return false;
    const auto doc=b.documents.find(c.database);if(doc==b.documents.end())return false;
    const auto t=doc->second.store.tables.find(c.table);
    if(t!=doc->second.store.tables.end())for(const auto& [id,cb]:b.callbacks)if(cb.database==c.database && cb.object==t->second.def.object && (cb.types&types))return true;
    return t!=doc->second.store.tables.end() && !t->second.def.callback.empty() && (t->second.def.callback_types&types) && persisted_enabled(b,c.instance);
}
bool has_user_defaults(const es::TableDef& t){for(const auto& [id,c]:t.columns)if(c.flags&es::column_user_default)return true;return false;}
}

bool WindowsServices::esent_needs_guest(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto n=service.symbol;
    if(n.starts_with("JetCreateDatabase") || n=="JetEnumerateColumns" || n.starts_with("JetOSSnapshotFreeze") || n.starts_with("JetBackup") || n.starts_with("JetRestore")
       || n.starts_with("JetExternalRestore") || n.starts_with("JetCompact") || n=="JetGrowDatabase" || n.starts_with("JetSetDatabaseSize"))return true;
    if(!esent_)return false;
    try{
        const WindowsCall args(state,memory,service);const auto& b=*esent_;
        const auto session=[&](std::uint64_t id)->const EsentState::Session*{const auto it=b.sessions.find(id);return it==b.sessions.end()?nullptr:&it->second;};
        const auto cursor=[&](std::uint64_t id)->const EsentState::Cursor*{const auto it=b.cursors.find(id);return it==b.cursors.end()?nullptr:&it->second;};
        // 有 JET_paramRuntimeCallback 時，會被關閉的游標或資料表 LS 須以回呼釋放（FreeCursorLS／FreeTableLS）。
        const auto runtime=[&](std::uint64_t instance){const auto it=b.instances.find(instance);return it!=b.instances.end() && it->second.parameters.at(73).number!=0;};
        const auto cursor_ls=[&](const std::function<bool(const EsentState::Cursor&)>& selected){for(const auto& [cid,c]:b.cursors)if(c.ls && selected(c))return true;return false;};
        const auto instance_ls=[&](std::uint64_t instance){
            for(const auto& [key,ls]:b.table_ls){const auto doc=b.documents.find(key.first);if(doc!=b.documents.end() && doc->second.instance==instance)return true;}
            return cursor_ls([&](const EsentState::Cursor& c){return c.database && c.instance==instance;});
        };
        if(n=="JetCommitTransaction"){
            const auto* s=session(args(0));const auto grbit=static_cast<std::uint32_t>(args(1));if(!s || (grbit&1) || s->transaction_level>1)return false;
            if(s->transaction_level==1)return ese_api::pending_changes(b,args(0),s->instance) || !ese_api::dirty_documents(b,s->instance).empty();
            return (grbit&0xa) && !ese_api::dirty_documents(b,s->instance).empty();   // WaitLastLevel0Commit 2／WaitAllLevel0Commit 8
        }
        if(n=="JetIdle"){const auto* s=session(args(0));return s && !s->transaction_level && !ese_api::dirty_documents(b,s->instance).empty();}
        if(n.starts_with("JetDetachDatabase")){
            const auto* s=session(args(0));if(!s || s->transaction_level)return false;   // 交易中由同步入口回傳 JET_errInTransaction
            return !ese_api::dirty_documents(b,s->instance).empty() || (runtime(s->instance) && instance_ls(s->instance));
        }
        if(n=="JetCloseDatabase"){
            const auto* s=session(args(0));if(!s)return false;const auto dbid=static_cast<std::uint32_t>(args(1));
            if(!s->transaction_level && !ese_api::dirty_documents(b,s->instance).empty())return true;
            const auto open=s->databases.find(dbid);
            return open!=s->databases.end() && open->second.references==1 && runtime(s->instance) && cursor_ls([&](const EsentState::Cursor& c){return c.session==args(0) && c.database==dbid;});
        }
        if(n=="JetEndSession"){const auto* s=session(args(0));return s && runtime(s->instance) && cursor_ls([&](const EsentState::Cursor& c){return c.session==args(0);});}
        if(n=="JetRollback"){
            const auto* s=session(args(0));if(!s || !s->transaction_level || !runtime(s->instance))return false;
            const auto floor=(args(1)&1)?1U:s->transaction_level;
            return cursor_ls([&](const EsentState::Cursor& c){return c.session==args(0) && c.opened_level>=floor;});
        }
        if(n=="JetOSSnapshotThaw" || n=="JetOSSnapshotAbort"){
            // 凍結期間延後的寫回在解凍時補上
            if(!b.snapshot || b.snapshot->id!=args(0))return false;
            for(const auto id:b.snapshot->instances)if(!ese_api::dirty_documents(b,id).empty())return true;
            return false;
        }
        if(n=="JetTerm" || n=="JetTerm2"){
            auto id=args(0);if(!id && !b.multi_instance)id=b.legacy_instance;if(!b.instances.contains(id))return false;
            if(!ese_api::dirty_documents(b,id).empty())return true;
            if(!runtime(id))return false;
            return instance_ls(id) || cursor_ls([&](const EsentState::Cursor& c){return c.instance==id;});
        }
        if(n.starts_with("JetDefragment2"))return args(5)!=0;   // 完成回呼
        if(n=="JetCloseTable"){const auto* c=cursor(args(1));return c && c->ls && b.instances.contains(c->instance) && b.instances.at(c->instance).parameters.at(73).number;}
        if(n=="JetUpdate" || n=="JetUpdate2"){const auto* c=cursor(args(1));return c && has_callbacks(b,*c,cb_before_insert|cb_after_insert|cb_before_replace|cb_after_replace);}
        if(n=="JetDelete"){const auto* c=cursor(args(1));return c && has_callbacks(b,*c,cb_before_delete|cb_after_delete);}
        if(n=="JetRetrieveColumn" || n=="JetRetrieveColumns"){
            const auto* c=cursor(args(1));if(!c)return false;
            const auto& st=c->database?b.documents.at(c->database).store:b.temp;const auto t=st.tables.find(c->table);
            return t!=st.tables.end() && has_user_defaults(t->second.def);
        }
    }catch(...){}
    return false;
}

std::optional<std::uint32_t> WindowsServices::invoke_esent_store(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(gs,m,service);const auto name=service.symbol;const bool wide=name.ends_with('W');const auto saved=last_error_;
        const bool x86=x86_;const std::uint8_t bits=x86?32:64;const std::uint64_t mask=x86?0xFFFFFFFFULL:~0ULL;
        const auto d=[&](unsigned i){return static_cast<std::uint32_t>(call(i));};
        const auto entry=[this](std::string_view symbol){const auto stub=host_service_stub("kernel32.dll",symbol);return stub.value?stub.value:resolve("kernel32.dll",symbol).value;};
        const auto kernel=[&](std::string_view symbol,std::vector<std::uint64_t> a)->service_callback::Task<std::uint64_t>{
            co_return (co_await service_callback::call_value(entry(symbol),std::move(a)))&mask;};
        const auto file_error=[&](){if(last_error_==80 || last_error_==183)return -1201;if(last_error_==2)return -1811;if(last_error_==3)return -1023;if(last_error_==5)return -1032;if(last_error_==32 || last_error_==33)return -1202;return -1022;};
        // 整個檔案寫入 file（從頭覆寫並截斷），64 KiB 為單位。
        const auto write_file=[&](std::uint64_t file,const esent::Binary& bytes)->service_callback::Task<bool>{
            const auto buffer=allocate_heap(m,65536+16);if(!buffer)co_return false;bool ok=true;
            if(((co_await kernel("SetFilePointer",{file,0,0,0}))&0xFFFFFFFFULL)==0xFFFFFFFFULL)ok=false;
            for(std::size_t offset=0;ok && offset<bytes.size();){
                const auto n=std::min<std::size_t>(65536,bytes.size()-offset);
                m.write(GuestAddress{buffer+16},std::span(bytes).subspan(offset,n));m.store(GuestAddress{buffer},32,0);
                if(!(co_await kernel("WriteFile",{file,buffer+16,n,buffer,0})) || m.load(GuestAddress{buffer},32)!=n){ok=false;break;}
                offset+=n;
            }
            if(ok && !(co_await kernel("SetEndOfFile",{file})))ok=false;
            if(ok && !(co_await kernel("FlushFileBuffers",{file})))ok=false;
            (void)free_heap(m,buffer,gs);co_return ok;
        };
        // 寫回一個資料庫：序列化已提交內容、以剖析器核對後覆寫檔案；期間其他執行緒的提交使 stamp 改變，接著再寫一次。
        // 快照凍結中的寫回延後到解凍後；卸離與終止（force）不等待：寫入並使凍結逾時（Thaw 回報 JET_errOSSnapshotTimeOut）。
        // 卸離與終止（force）遇到另一個執行緒正在寫回時，等它結束（每次醒來重新查表）再寫，不能在寫入期間關閉控制代碼。
        const auto flush=[&](std::uint32_t dbid,bool force=false)->service_callback::Task<std::int32_t>{
            unsigned rounds=0,waits=0;
            while(rounds<8){
                auto& b=esent_bridge();const auto it=b.documents.find(dbid);if(it==b.documents.end())co_return 0;
                auto& doc=it->second;if(!doc.store.dirty || (doc.flags&1))co_return 0;
                if(doc.flushing){
                    if(!force)co_return 0;
                    if(++waits>5000)co_return -1022;
                    (void)co_await kernel("Sleep",{1});continue;
                }
                ++rounds;
                if(ese_api::frozen(b,doc.instance)){if(!force)co_return 0;b.snapshot->deadline=0;}
                const auto stamp=doc.store.stamp;const auto file=doc.file;
                esent::Binary bytes;std::optional<esent::Database> parsed;std::int32_t error=0;
                try{bytes=es::serialize(doc.store,serialize_options(doc.requested_pages),ese_api::sort_key());parsed.emplace(esent::parse(esent::Binary(bytes)));}
                catch(const ese_api::Error& e){error=e.code;}
                catch(const esent::Error& e){error=ese_api::format_error(e);}
                catch(const std::bad_alloc&){error=-1011;}
                if(error)co_return error;
                doc.flushing=true;
                const auto ok=co_await write_file(file,bytes);
                auto& after=esent_bridge();const auto again=after.documents.find(dbid);
                if(again==after.documents.end() || again->second.file!=file)co_return ok?0:-1022;
                again->second.flushing=false;if(!ok)co_return -1022;   // JET_errDiskIO
                again->second.data=std::move(*parsed);
                if(again->second.store.stamp==stamp){again->second.store.dirty=false;co_return 0;}
            }
            co_return 0;
        };
        const auto flush_instance=[&](std::uint64_t instance,bool force=false)->service_callback::Task<std::int32_t>{
            std::int32_t result=0;
            for(const auto id:ese_api::dirty_documents(esent_bridge(),instance)){const auto r=co_await flush(id,force);if(r<0 && !result)result=r;}
            co_return result;
        };
        // ---- 客體檔案操作（備份、還原、壓縮、調整大小） ----
        const std::uint64_t nil=mask;
        const auto full=[&](std::u16string text){return full_windows_environment_path(std::move(text),runtime_.current_directory,runtime_.environment);};
        const auto join=[](std::u16string dir,std::u16string_view file){if(!dir.empty() && dir.back()!=u'\\' && dir.back()!=u'/')dir+=u'\\';dir+=file;return dir;};
        const auto base_name=[](const std::u16string& path){const auto at=path.find_last_of(u"\\/");return at==std::u16string::npos?path:path.substr(at+1);};
        const auto guest_text=[&](const std::u16string& text)->std::uint64_t{
            const auto bytes=utf16_bytes(text);const auto p=allocate_heap(m,bytes.size());if(!p)throw std::bad_alloc();m.write(GuestAddress{p},bytes);return p;};
        // 以路徑呼叫一個 kernel32 函式（第一個引數為路徑字串），回傳值與 JET 錯誤碼。
        const auto path_call=[&](std::string_view symbol,const std::u16string& path,std::vector<std::uint64_t> rest)->service_callback::Task<std::pair<std::uint64_t,std::int32_t>>{
            const auto text=guest_text(path);rest.insert(rest.begin(),text);last_error_=0;
            const auto value=co_await kernel(symbol,std::move(rest));const auto error=file_error();(void)free_heap(m,text,gs);co_return std::pair{value,error};};
        const auto read_all=[&](const std::u16string& path)->service_callback::Task<std::pair<std::int32_t,esent::Binary>>{
            const auto [file,open_error]=co_await path_call("CreateFileW",path,{0x80000000U,1U,0,3U,0x80U,0});   // GENERIC_READ、FILE_SHARE_READ、OPEN_EXISTING
            if(file==mask)co_return std::pair{open_error,esent::Binary{}};
            const auto buffer=allocate_heap(m,65536+16);esent::Binary bytes;std::int32_t error=buffer?0:-1011;
            if(!error && !(co_await kernel("GetFileSizeEx",{file,buffer})))error=-1022;
            const auto size=error?0:m.load(GuestAddress{buffer},64);if(!error && size>esent::default_limit)error=-1011;
            while(!error && bytes.size()<size){
                const auto n=std::min<std::uint64_t>(65536,size-bytes.size());m.store(GuestAddress{buffer},32,0);
                if(!(co_await kernel("ReadFile",{file,buffer+16,n,buffer,0}))){error=-1022;break;}
                const auto got=static_cast<std::size_t>(m.load(GuestAddress{buffer},32));if(!got)break;
                const auto at=bytes.size();bytes.resize(at+got);m.read(GuestAddress{buffer+16},std::span(bytes).subspan(at));
            }
            if(buffer)(void)free_heap(m,buffer,gs);(void)co_await kernel("CloseHandle",{file});
            co_return std::pair{error,std::move(bytes)};
        };
        // disposition：CREATE_NEW 1、CREATE_ALWAYS 2、OPEN_EXISTING 3
        const auto write_all=[&](const std::u16string& path,const esent::Binary& bytes,std::uint32_t disposition)->service_callback::Task<std::int32_t>{
            const auto [file,open_error]=co_await path_call("CreateFileW",path,{0x40000000U,0,0,disposition,0x80U,0});
            if(file==mask)co_return open_error;
            const bool ok=co_await write_file(file,bytes);(void)co_await kernel("CloseHandle",{file});co_return ok?0:-1022;
        };
        const auto delete_file=[&](const std::u16string& path)->service_callback::Task<bool>{co_return (co_await path_call("DeleteFileW",path,{})).first!=0;};
        // 目錄存在（必要時建立）；非空白目錄可選擇拒絕
        const auto directory_empty=[&](const std::u16string& dir)->service_callback::Task<bool>{
            const auto data=allocate_heap(m,600);if(!data)throw std::bad_alloc();
            const auto [find,error]=co_await path_call("FindFirstFileW",join(dir,u"*"),{data});(void)error;bool empty=true;
            if(find!=mask){
                for(;;){
                    const auto first=static_cast<char16_t>(m.load(GuestAddress{data+44},16)),second=static_cast<char16_t>(m.load(GuestAddress{data+46},16)),third=static_cast<char16_t>(m.load(GuestAddress{data+48},16));
                    const bool dots=first==u'.' && (!second || (second==u'.' && !third));
                    if(!dots){empty=false;break;}
                    if(!(co_await kernel("FindNextFileW",{find,data})))break;
                }
                (void)co_await kernel("FindClose",{find});
            }
            (void)free_heap(m,data,gs);co_return empty;
        };
        // JET_PFNSTATUS(sesid, snp, snt, pv)：進度以 JET_SNPROG {cbStruct, cunitDone, cunitTotal} 回報；回傳值不影響操作。
        const auto status=[&](std::uint64_t pfn,std::uint64_t sid,std::uint32_t snp,std::uint32_t snt,std::uint32_t units,std::uint32_t total)->service_callback::Task<bool>{
            if(!pfn)co_return true;std::uint64_t progress=0;
            if(snt==0 && (progress=allocate_heap(m,12))){m.store(GuestAddress{progress},32,12);m.store(GuestAddress{progress+4},32,units);m.store(GuestAddress{progress+8},32,total);}
            (void)co_await service_callback::call_value(pfn,{sid,snp,snt,progress});
            if(progress)(void)free_heap(m,progress,gs);
            co_return true;
        };
        static constexpr std::u16string_view manifest_name=u"esebackup.map";   // 備份清單：每行「備份檔名|原始完整路徑」（UTF-16LE）
        // JET_CALLBACK(sesid, dbid, tableid, cbtyp, pvArg1, pvArg2, pvContext, ulUnused)
        const auto invoke_callback=[&](std::uint64_t function,std::uint64_t sid,std::uint32_t dbid,std::uint64_t tableid,std::uint32_t type,
                                       std::uint64_t arg1,std::uint64_t arg2,std::uint64_t context,std::uint64_t unused)->service_callback::Task<std::int32_t>{
            const auto r=co_await service_callback::call_value(function,{sid,dbid,tableid,type,arg1,arg2,context,unused});
            co_return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(r));
        };
        // 持久回呼名稱 "模組!函式"：以 LoadLibraryW／GetProcAddress 解析（需要 JET_paramEnablePersistedCallbacks）。
        const auto resolve_callback=[&](std::uint64_t instance,std::string text)->service_callback::Task<std::uint64_t>{
            if(!persisted_enabled(esent_bridge(),instance))throw ese_api::Error{-2102};   // JET_errCallbackNotResolved
            const auto bang=text.find('!');if(bang==std::string::npos || !bang || bang+1==text.size())throw ese_api::Error{-2102};
            const auto module=utf8_to_utf16(text.substr(0,bang));const auto function=utf8_to_ansi(text.substr(bang+1));
            const auto wide_name=utf16_bytes(module);   // 含結尾 NUL
            const auto scratch=allocate_heap(m,wide_name.size()+function.size()+1);if(!scratch)throw std::bad_alloc();m.write(GuestAddress{scratch},wide_name);
            esent::Binary narrow(function.begin(),function.end());narrow.push_back(0);m.write(GuestAddress{scratch+wide_name.size()},narrow);
            const auto saved_error=last_error_;
            const auto handle=co_await kernel("LoadLibraryW",{scratch});
            const auto address=handle?co_await kernel("GetProcAddress",{handle,scratch+wide_name.size()}):0;
            (void)free_heap(m,scratch,gs);last_error_=saved_error;
            if(!address)throw ese_api::Error{-2102};
            co_return address;
        };
        // 將被關閉的游標 LS 交給 JET_paramRuntimeCallback 釋放（JET_cbtypFreeCursorLS）：先清除欄位再呼叫，回呼後由呼叫端重新查表。
        const auto free_cursor_ls=[&](std::uint64_t instance,std::function<bool(const EsentState::Cursor&)> selected)->service_callback::Task<bool>{
            std::uint64_t runtime=0;std::vector<std::tuple<std::uint64_t,std::uint64_t,std::uint32_t,std::uint64_t>> frees;   // sesid、tableid、dbid、ls
            {
                auto& b=esent_bridge();const auto it=b.instances.find(instance);if(it==b.instances.end())co_return true;
                runtime=it->second.parameters.at(73).number;if(!runtime)co_return true;
                for(auto& [cid,c]:b.cursors)if(c.instance==instance && c.ls && selected(c)){frees.emplace_back(c.session,cid,c.database,*c.ls);c.ls.reset();}
            }
            for(const auto& [sesid,tableid,dbid,ls]:frees)(void)co_await invoke_callback(runtime,sesid,dbid,tableid,cb_free_cursor_ls,ls,0,0,0);
            co_return true;
        };
        // 這些資料庫的資料表 LS（含已刪除資料表殘留者）以 JET_cbtypFreeTableLS 釋放。
        const auto free_table_ls=[&](std::uint64_t instance,std::set<std::uint32_t> databases)->service_callback::Task<bool>{
            std::uint64_t runtime=0;std::vector<std::pair<std::uint32_t,std::uint64_t>> frees;
            {
                auto& b=esent_bridge();const auto it=b.instances.find(instance);if(it==b.instances.end())co_return true;
                runtime=it->second.parameters.at(73).number;if(!runtime)co_return true;
                for(auto entry=b.table_ls.begin();entry!=b.table_ls.end();){
                    if(databases.contains(entry->first.first)){frees.emplace_back(entry->first.first,entry->second);entry=b.table_ls.erase(entry);}else ++entry;}
            }
            for(const auto& [dbid,ls]:frees)(void)co_await invoke_callback(runtime,0,dbid,0,cb_free_table_ls,ls,0,0,0);
            co_return true;
        };
        const auto instance_databases=[&](std::uint64_t instance){std::set<std::uint32_t> out;for(const auto& [id,doc]:esent_bridge().documents)if(doc.instance==instance)out.insert(id);return out;};
        // 資料表回呼：先呼叫登錄的回呼，再呼叫目錄中的持久回呼；Before* 的錯誤中止操作，After* 的錯誤忽略。
        const auto fire=[&](std::uint64_t sid,std::uint64_t tableid,std::uint32_t type)->service_callback::Task<std::int32_t>{
            auto& b=esent_bridge();const auto found=b.cursors.find(tableid);if(found==b.cursors.end())co_return 0;
            const auto database=found->second.database;const auto table=found->second.table;const auto instance=found->second.instance;
            auto list=registered(b,database,ese_api::table_of(b,found->second).def.object,type);
            if(const auto doc=b.documents.find(database);doc!=b.documents.end()){
                const auto t=doc->second.store.tables.find(table);
                if(t!=doc->second.store.tables.end() && !t->second.def.callback.empty() && (t->second.def.callback_types&type) && persisted_enabled(b,instance)){
                    const auto text=t->second.def.callback;list.emplace_back(co_await resolve_callback(instance,text),0);
                }
            }
            for(const auto& [function,context]:list){
                const auto r=co_await invoke_callback(function,sid,database,tableid,type,0,0,context,0);
                if(r<0)co_return r;
            }
            co_return 0;
        };
        // 使用者定義預設值：對記錄中沒有值的每個 UDD 欄位呼叫回呼（JET_cbtypUserDefinedDefaultValue）。
        const auto user_defaults=[&](std::uint64_t sid,std::uint64_t tableid,bool copy,std::uint32_t only)->service_callback::Task<ese_api::UserDefaults>{
            ese_api::UserDefaults out;
            struct Need {std::uint32_t id{},maximum{};std::string callback;esent::Binary data;};std::vector<Need> needs;std::uint32_t database{};std::uint64_t instance{};
            {
                auto& b=esent_bridge();auto& c=b.cursor(sid,tableid);database=c.database;instance=c.instance;
                const auto& t=ese_api::table_of(b,c);const auto& record=ese_api::source_record(b,c,copy);
                for(const auto& [id,col]:t.def.columns)if((col.flags&es::column_user_default) && !record.contains(id) && (!only || only==id || only==t.def.public_id(col)))
                    needs.push_back({id,col.maximum,col.callback,col.callback_data});
            }
            for(auto& need:needs){
                const auto function=co_await resolve_callback(instance,need.callback);
                // 回呼回報的大小以 64 位元計算配置，並限制在欄位上限與剖析器上限之內（不採用任意大小）。
                const std::uint64_t ceiling=std::max<std::uint64_t>(need.maximum,esent::default_limit);
                std::uint64_t capacity=std::max<std::uint64_t>(need.maximum,1024U);
                for(unsigned attempt=0;attempt<4;++attempt){
                    const auto block=allocate_heap(m,16+capacity+need.data.size());if(!block)throw std::bad_alloc();
                    m.store(GuestAddress{block},32,capacity);if(!need.data.empty())m.write(GuestAddress{block+16+capacity},need.data);
                    const auto r=co_await invoke_callback(function,sid,database,tableid,cb_user_default,block+16,block,need.data.empty()?0:block+16+capacity,need.id);
                    const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{block},32));
                    esent::Binary value;if(r>=0 && r!=1004 && r!=1006){value.resize(static_cast<std::size_t>(std::min<std::uint64_t>(size,capacity)));if(!value.empty())m.read(GuestAddress{block+16},value);}
                    (void)free_heap(m,block,gs);
                    if(r==1006 && size>capacity && attempt<3){if(size>ceiling)throw ese_api::Error{-1011};capacity=size;continue;}   // JET_wrnBufferTruncated：以回報的大小重試
                    if(r<0)throw ese_api::Error{r};
                    if(r==1004)out[need.id]={};else out[need.id]={std::move(value)};
                    break;
                }
            }
            co_return out;
        };
        std::int32_t result=0;std::exception_ptr failure;
        try{
            const auto sid=call(0);
            if(name.starts_with("JetCreateDatabase")){
                // JetCreateDatabase(sesid, szFilename, szConnect, pdbid, grbit)／JetCreateDatabase2(sesid, szFilename, cpgDatabaseSizeMax, pdbid, grbit)
                const bool v2=name.starts_with("JetCreateDatabase2");const auto grbit=d(4);require(!(grbit&~0x3ec8U),-900);   // OverwriteExisting 0x200 等
                auto& b=esent_bridge();auto& session=b.session(sid);const auto instance=session.instance;
                ese_api::writable(m,call(3),4);
                auto text=ese_api::input(m,call(1),wide);require(!text.empty(),-1217);
                const auto path=full_windows_environment_path(std::move(text),runtime_.current_directory,runtime_.environment);const auto key=ese_api::folded(path);
                for(const auto& [id,doc]:b.documents)require(doc.instance!=instance || doc.key!=key,-1201);   // JET_errDatabaseDuplicate
                for(const auto& [id,op]:b.operations)require(op.instance!=instance || op.key!=key,-1202);
                require(b.next_database!=UINT32_MAX,-1027);
                const auto page_size=b.page_size;const auto maximum=v2?d(2):0U;
                es::Header header;{std::array<std::uint8_t,4> r{};(void)random_bytes(r);header.random=std::uint32_t{r[0]}|(std::uint32_t{r[1]}<<8)|(std::uint32_t{r[2]}<<16)|(std::uint32_t{r[3]}<<24);}
                header.created=logtime_now();
                auto store=es::create(page_size,header);
                auto bytes=es::serialize(store,serialize_options(),ese_api::sort_key());auto parsed=esent::parse(esent::Binary(bytes));
                const auto encoded=utf16_bytes(path);   // 含結尾 NUL
                const auto scratch=allocate_heap(m,encoded.size());if(!scratch)throw std::bad_alloc();m.write(GuestAddress{scratch},encoded);
                last_error_=0;
                const auto file=co_await kernel("CreateFileW",{scratch,0xC0000000U,0,0,(grbit&0x200)?2U:1U,0x80,0});
                if(file==mask){const auto error=file_error();(void)free_heap(m,scratch,gs);throw ese_api::Error{error};}
                const bool ok=co_await write_file(file,bytes);
                if(!ok){(void)co_await kernel("CloseHandle",{file});(void)co_await kernel("DeleteFileW",{scratch});(void)free_heap(m,scratch,gs);throw ese_api::Error{-1022};}
                bool alive=false;
                {auto& again=esent_bridge();const auto inst=again.instances.find(instance);alive=inst!=again.instances.end() && inst->second.initialized && again.sessions.contains(sid);}
                if(!alive){   // 建立期間實例已終止或工作階段已結束：不留下沒有實例的文件與檔案控制代碼
                    (void)co_await kernel("CloseHandle",{file});(void)co_await kernel("DeleteFileW",{scratch});(void)free_heap(m,scratch,gs);throw ese_api::Error{-1104};}
                (void)free_heap(m,scratch,gs);
                auto& after=esent_bridge();
                EsentState::Document doc;doc.instance=instance;doc.file=file;doc.path=path;doc.key=key;doc.maximum_pages=maximum;doc.data=std::move(parsed);doc.store=std::move(store);
                doc.flags=grbit&8U;   // JET_bitDbRecoveryOff：不列入備份與實例資訊
                const auto id=after.next_database++;after.documents.emplace(id,std::move(doc));
                if(auto s=after.sessions.find(sid);s!=after.sessions.end()){auto& open=s->second.databases[id];open.references=1;open.flags=2;}   // 建立者以獨占方式開啟
                m.store(GuestAddress{call(3)},32,id);
            }
            else if(name=="JetCommitTransaction"){
                auto& b=esent_bridge();auto& session=b.session(sid);const auto grbit=d(1);require(!(grbit&~0x1bU),-900);const auto instance=session.instance;
                bool level0=true;
                if(session.transaction_level)level0=ese_api::commit_transaction(b,sid);
                else require(grbit&0xaU,-1054);   // WaitLastLevel0Commit 2／WaitAllLevel0Commit 8
                if(level0 && !(grbit&1))result=co_await flush_instance(instance);
            }
            else if(name=="JetIdle"){
                auto& b=esent_bridge();const auto instance=b.session(sid).instance;require(!(d(1)&~7U),-900);
                const bool any=!ese_api::dirty_documents(b,instance).empty();
                result=co_await flush_instance(instance);if(!result && !any)result=1058;
            }
            else if(name=="JetCloseDatabase"){
                require(d(2)==0,-900);const auto dbid=d(1);std::uint64_t instance{};bool last=false,in_transaction=false;
                {auto& b=esent_bridge();(void)b.document(sid,dbid);const auto& session=b.session(sid);instance=session.instance;in_transaction=session.transaction_level!=0;
                 const auto open=session.databases.find(dbid);last=open!=session.databases.end() && open->second.references==1;}
                if(!in_transaction)result=co_await flush(dbid);
                if(last)(void)co_await free_cursor_ls(instance,[sid,dbid](const EsentState::Cursor& c){return c.session==sid && c.database==dbid;});
                auto& after=esent_bridge();ese_api::close_database(after,sid,dbid);
            }
            else if(name.starts_with("JetDetachDatabase")){
                // JetDetachDatabase2 的 JET_bitForceDetach 1、JET_bitForceCloseAndDetach 3：後者先關閉各工作階段的開啟與游標。
                std::uint64_t instance{};std::u16string key;std::uint32_t grbit=0;
                {
                    auto& b=esent_bridge();const auto& session=b.session(sid);instance=session.instance;require(!session.transaction_level,-1108);   // JET_errInTransaction
                    grbit=name.starts_with("JetDetachDatabase2")?d(2):0U;require(!(grbit&~3U) && grbit!=2U,-900);
                    if(call(1)){auto text=ese_api::input(m,call(1),wide);require(!text.empty(),-1217);key=ese_api::folded(full_windows_environment_path(std::move(text),runtime_.current_directory,runtime_.environment));}
                }
                std::set<std::uint32_t> chosen;
                {auto& b=esent_bridge();for(const auto& [id,doc]:b.documents)if(doc.instance==instance && (key.empty() || doc.key==key))chosen.insert(id);}
                if(grbit&2U){
                    (void)co_await free_cursor_ls(instance,[&chosen](const EsentState::Cursor& c){return chosen.contains(c.database);});
                    ese_api::force_close(esent_bridge(),instance,key);
                }
                for(const auto id:ese_api::detach_selection(esent_bridge(),instance,key)){const auto r=co_await flush(id,true);if(r<0){result=r;break;}}
                if(!result){
                    std::set<std::uint32_t> selected;for(const auto id:ese_api::detach_selection(esent_bridge(),instance,key))selected.insert(id);
                    (void)co_await free_table_ls(instance,selected);
                    auto& after=esent_bridge();ese_api::detach_documents(after,ese_api::detach_selection(after,instance,key),[&](std::uint64_t file){close_transfer_handle(m,file);});
                }
            }
            else if(name=="JetEndSession"){
                // 結束工作階段前先釋放其游標的 LS
                require(!(d(1)&~1U),-900);std::uint64_t instance{};
                {auto& b=esent_bridge();const auto& session=b.session(sid);require(!session.context,-1914);instance=session.instance;}
                (void)co_await free_cursor_ls(instance,[sid](const EsentState::Cursor& c){return c.session==sid;});
                esent_bridge().end_session(sid);
            }
            else if(name=="JetRollback"){
                // 回復時關閉的游標（在回復層級中開啟者）先釋放 LS
                const auto grbit=d(1);require(!(grbit&~1U),-900);std::uint64_t instance{};std::uint32_t floor{};
                {auto& b=esent_bridge();const auto& session=b.session(sid);require(session.transaction_level!=0,-1054);instance=session.instance;floor=(grbit&1)?1U:session.transaction_level;}
                (void)co_await free_cursor_ls(instance,[sid,floor](const EsentState::Cursor& c){return c.session==sid && c.opened_level>=floor;});
                auto& b=esent_bridge();require(b.session(sid).transaction_level!=0,-1054);ese_api::rollback_transaction(b,sid,grbit&1U);
            }
            else if(name=="JetOSSnapshotThaw" || name=="JetOSSnapshotAbort"){
                // 狀態轉換與同步入口相同；之後補寫回凍結期間延後的提交（寫回錯誤保留在 dirty 狀態，下次寫回重試）。
                require(d(1)==0);std::set<std::uint64_t> instances;
                {auto& b=esent_bridge();if(name=="JetOSSnapshotThaw")result=ese_api::snapshot_thaw(b,call(0),&instances);else ese_api::snapshot_abort(b,call(0),&instances);}
                for(const auto id:instances)(void)co_await flush_instance(id);
            }
            else if(name=="JetTerm" || name=="JetTerm2"){
                auto& b=esent_bridge();const auto id=ese_api::term_instance(b,call(0),name=="JetTerm2"?d(1):0U);
                ese_api::rollback_instance(b,id);
                // LS 釋放：JET_paramRuntimeCallback 以 FreeCursorLS／FreeTableLS 呼叫
                (void)co_await free_cursor_ls(id,[](const EsentState::Cursor&){return true;});
                (void)co_await free_table_ls(id,instance_databases(id));
                // 寫回失敗（例如超過大小上限）仍終止實例並回報錯誤；否則實例與檔案控制代碼會一直留著。
                std::exception_ptr flush_failure;
                try{result=co_await flush_instance(id,true);}catch(...){flush_failure=std::current_exception();}
                auto& after=esent_bridge();
                if(after.instances.contains(id))ese_api::terminate_instance(after,id,[&](std::uint64_t file){close_transfer_handle(m,file);});
                if(flush_failure)std::rethrow_exception(flush_failure);
            }
            else if(name=="JetCloseTable"){
                auto& b=esent_bridge();auto& c=b.cursor(sid,call(1));const auto runtime=b.instance(c.instance).parameters.at(73).number;
                if(c.ls && runtime){const auto ls=*c.ls;const auto db=c.database;c.ls.reset();(void)co_await invoke_callback(runtime,sid,db,call(1),cb_free_cursor_ls,ls,0,0,0);}
                auto& after=esent_bridge();const auto it=after.cursors.find(call(1));
                if(it!=after.cursors.end()){auto* target=&it->second;after.drop_cursors([&](const EsentState::Cursor& x){return &x==target;});}
            }
            else if(name=="JetUpdate" || name=="JetUpdate2"){
                // JetUpdate(sesid, tableid, pvBookmark, cbBookmark, pcbActual[, grbit])
                if(name=="JetUpdate2")require(!(d(5)&~1U),-900);   // JET_bitUpdateCheckESE97Compatibility
                const auto tableid=call(1);
                bool insert{};
                {auto& b=esent_bridge();insert=ese_api::update_is_insert(b,b.cursor(sid,tableid));}
                const auto before=co_await fire(sid,tableid,insert?cb_before_insert:cb_before_replace);
                if(before<0)throw ese_api::Error{before};
                {auto& b=esent_bridge();result=ese_api::update_record(b,b.cursor(sid,tableid),m,call);}
                (void)co_await fire(sid,tableid,insert?cb_after_insert:cb_after_replace);
            }
            else if(name=="JetDelete"){
                const auto tableid=call(1);
                {auto& b=esent_bridge();auto& c=b.cursor(sid,tableid);ese_api::writable(b,c);(void)ese_api::current_record(b,c);}
                const auto before=co_await fire(sid,tableid,cb_before_delete);if(before<0)throw ese_api::Error{before};
                {auto& b=esent_bridge();auto& c=b.cursor(sid,tableid);ese_api::delete_current(b,c);}
                (void)co_await fire(sid,tableid,cb_after_delete);
            }
            else if(name=="JetRetrieveColumn" || name=="JetRetrieveColumns"){
                const auto tableid=call(1);
                // 只為需要的欄位呼叫預設值回呼；IgnoreDefault 或只讀其他欄位時不呼叫。
                ese_api::UserDefaults user;
                if(name=="JetRetrieveColumn"){
                    if(!(d(6)&ese_api::retrieve_ignore_default))user=co_await user_defaults(sid,tableid,d(6)&ese_api::retrieve_copy,d(2));
                    auto& b=esent_bridge();result=ese_api::retrieve_column(b,b.cursor(sid,tableid),m,call,x86,&user);
                }else{
                    // 只為各項目要求的欄位計算（columnid 0 為列舉 tagged 欄位，取全部），依各項目的 copy／非 copy 來源分別計算。
                    const auto count=d(3);const unsigned size=x86?36U:48U,start=x86?8U:16U;std::set<std::pair<bool,std::uint32_t>> wanted;
                    if(count<=65536 && call(2))for(std::uint32_t i=0;i<count;++i){
                        const auto at=call(2)+std::uint64_t{i}*size;const auto flags=static_cast<std::uint32_t>(m.load(GuestAddress{at+start+8},32));
                        if(!(flags&ese_api::retrieve_ignore_default))wanted.emplace((flags&ese_api::retrieve_copy)!=0,static_cast<std::uint32_t>(m.load(GuestAddress{at},32)));}
                    for(const auto& [copy,id]:wanted){auto part=co_await user_defaults(sid,tableid,copy,id);for(auto& [column,values]:part)user.insert_or_assign(column,std::move(values));}
                    auto& b=esent_bridge();result=ese_api::retrieve_columns(b,b.cursor(sid,tableid),m,call,x86,&user);
                }
            }
            else if(name=="JetEnumerateColumns"){
                // JetEnumerateColumns(sesid, tableid, cEnumColumnId, rgEnumColumnId, pcEnumColumn, prgEnumColumn, pfnRealloc, pvReallocContext, cbDataMost, grbit)
                const auto tableid=call(1);const auto count=d(2);const auto ids=call(3);const auto out_count=call(4),out_array=call(5),realloc=call(6),context=call(7);
                const auto data_most=d(8);const auto grbit=d(9);
                require(!(grbit&~0x3f0021U),-900);require(!(grbit&0x10000U),-900);   // JET_bitEnumerateLocal 不支援
                require(out_count && out_array && realloc,-1003);require(!(grbit&0x40000U) || !count,-1003);require(count<=65536 && (!count || ids),-1003);
                ese_api::writable(m,out_count,4);ese_api::writable(m,out_array,bits/8);
                const bool copy=grbit&1,presence=grbit&0x20000U,compress=grbit&0x80000U,ignore_default=grbit&(0x20U|0x200000U),ignore_udd=grbit&(0x100000U|0x20U|0x200000U),tagged_only=grbit&0x40000U;
                ese_api::UserDefaults user;
                if(!ignore_udd){
                    if(!count)user=co_await user_defaults(sid,tableid,copy,0);
                    else{   // JET_ENUMCOLUMNID：columnid、ctagSequence、rgtagSequence（x86 12、x64 16 位元組）
                        std::set<std::uint32_t> wanted;for(std::uint32_t i=0;i<count;++i)wanted.insert(static_cast<std::uint32_t>(m.load(GuestAddress{ids+std::uint64_t{i}*(x86?12U:16U)},32)));
                        for(const auto id:wanted){auto part=co_await user_defaults(sid,tableid,copy,id);for(auto& [column,values]:part)user.insert_or_assign(column,std::move(values));}
                    }
                }
                struct Value {std::uint32_t itag{};std::int32_t err{};esent::Binary data;};
                struct Column {std::uint32_t id{};std::int32_t err{};std::vector<Value> values;};
                std::vector<Column> columns;
                {
                    auto& b=esent_bridge();auto& c=b.cursor(sid,tableid);const auto& t=ese_api::table_of(b,c);const auto& record=ese_api::source_record(b,c,copy);
                    const auto values_of=[&](const es::ColumnDef& col){
                        if(const auto it=record.find(col.id);it!=record.end())return it->second;
                        if(ignore_default)return es::Values{};
                        if(col.flags&es::column_user_default){const auto u=user.find(col.id);return u==user.end()?es::Values{}:u->second;}
                        const auto v=es::values_of(t.def,record,col.id);return es::Values(v.begin(),v.end());};
                    const auto value=[&](const es::ColumnDef& col,std::uint32_t itag,esent::Binary data){
                        Value v;v.itag=itag;if(es::long_type(col.type) && data_most && data.size()>data_most){data.resize(data_most);v.err=1534;}   // JET_wrnColumnTruncated
                        v.data=std::move(data);return v;};
                    const auto finish=[&](Column& column){
                        if(presence){column.err=column.values.empty()?1004:1535;column.values.clear();return;}   // JET_wrnColumnPresent
                        if(column.values.empty()){column.err=1004;return;}
                        if(compress && column.values.size()==1 && !column.values[0].err && column.values[0].itag==1)column.err=1536;   // JET_wrnColumnSingleValue
                    };
                    if(!count){
                        for(const auto& [id,col]:t.def.columns){
                            if(tagged_only && id<256)continue;auto vs=values_of(col);if(vs.empty())continue;
                            Column column;column.id=t.def.public_id(col);for(std::size_t i=0;i<vs.size();++i)column.values.push_back(value(col,static_cast<std::uint32_t>(i+1),std::move(vs[i])));
                            finish(column);columns.push_back(std::move(column));
                        }
                    }else{
                        // JET_ENUMCOLUMNID：columnid、ctagSequence、rgtagSequence（x86 12、x64 16 位元組）
                        const unsigned size=x86?12U:16U;
                        for(std::uint32_t i=0;i<count;++i){
                            const auto at=ids+std::uint64_t{i}*size;Column column;column.id=static_cast<std::uint32_t>(m.load(GuestAddress{at},32));
                            const auto tags=static_cast<std::uint32_t>(m.load(GuestAddress{at+4},32));const auto tag_array=m.load(GuestAddress{at+(x86?8U:8U)},bits);
                            if(!column.id){column.err=1531;columns.push_back(std::move(column));continue;}   // JET_wrnColumnSkipped
                            const auto* col=t.def.column(column.id);if(!col){column.err=-1507;columns.push_back(std::move(column));continue;}
                            auto vs=values_of(*col);
                            if(!tags){for(std::size_t k=0;k<vs.size();++k)column.values.push_back(value(*col,static_cast<std::uint32_t>(k+1),vs[k]));finish(column);}
                            else{
                                require(tags<=65536 && tag_array,-1003);
                                for(std::uint32_t k=0;k<tags;++k){
                                    const auto itag=static_cast<std::uint32_t>(m.load(GuestAddress{tag_array+4ULL*k},32));Value v;v.itag=itag;
                                    if(!itag)v.err=1531;else if(itag>vs.size())v.err=1004;else v=value(*col,itag,vs[itag-1]);
                                    column.values.push_back(std::move(v));
                                }
                                if(presence){column.err=vs.empty()?1004:1535;column.values.clear();}
                            }
                            columns.push_back(std::move(column));
                        }
                    }
                }
                // 以呼叫端的配置函式（pfnRealloc(pvContext, pv, cb)）配置輸出；失敗時釋放已配置的區塊。
                std::vector<std::uint64_t> blocks;
                const auto allocate=[&](std::uint64_t size)->service_callback::Task<std::uint64_t>{
                    const auto p=(co_await service_callback::call_value(realloc,{context,0,size}))&mask;
                    if(!p)throw ese_api::Error{-1011};blocks.push_back(p);co_return p;};
                const unsigned column_size=x86?16U:24U,value_size=x86?16U:24U,pointer=x86?12U:16U;
                try{
                    std::uint64_t array=0;
                    if(!columns.empty())array=co_await allocate(std::uint64_t{column_size}*columns.size());
                    for(std::size_t i=0;i<columns.size();++i){
                        const auto& column=columns[i];const auto at=array+i*column_size;
                        m.fill(GuestAddress{at},0,column_size);m.store(GuestAddress{at},32,column.id);m.store(GuestAddress{at+4},32,static_cast<std::uint32_t>(column.err));
                        if(column.err==1536){
                            const auto& v=column.values[0];std::uint64_t data=0;
                            if(!v.data.empty()){data=co_await allocate(v.data.size());m.write(GuestAddress{data},v.data);}
                            m.store(GuestAddress{at+8},32,v.data.size());m.store(GuestAddress{at+pointer},bits,data);continue;
                        }
                        if(column.values.empty())continue;
                        const auto values=co_await allocate(std::uint64_t{value_size}*column.values.size());
                        m.store(GuestAddress{at+8},32,column.values.size());m.store(GuestAddress{at+pointer},bits,values);
                        for(std::size_t k=0;k<column.values.size();++k){
                            const auto& v=column.values[k];const auto va=values+k*value_size;m.fill(GuestAddress{va},0,value_size);
                            m.store(GuestAddress{va},32,v.itag);m.store(GuestAddress{va+4},32,static_cast<std::uint32_t>(v.err));m.store(GuestAddress{va+8},32,v.data.size());
                            if(!v.data.empty()){const auto data=co_await allocate(v.data.size());m.write(GuestAddress{data},v.data);m.store(GuestAddress{va+pointer},bits,data);}
                        }
                    }
                    m.store(GuestAddress{out_count},32,columns.size());m.store(GuestAddress{out_array},bits,array);
                }catch(...){failure=std::current_exception();}
                if(failure){for(auto it=blocks.rbegin();it!=blocks.rend();++it)(void)co_await service_callback::call_value(realloc,{context,*it,0});
                    m.store(GuestAddress{out_count},32,0);m.store(GuestAddress{out_array},bits,0);}
            }
            else if(name.starts_with("JetOSSnapshotFreeze")){
                // JetOSSnapshotFreeze(snapId, pcInstanceInfo, paInstanceInfo, grbit)：先寫回已提交內容並等待進行中的寫回，之後停止寫回直到解凍或逾時。
                require(d(3)==0);require(call(1) && call(2));ese_api::writable(m,call(1),4);ese_api::writable(m,call(2),bits/8);
                const auto snap_id=call(0);std::set<std::uint64_t> members;
                {
                    auto& b=esent_bridge();require(b.snapshot && b.snapshot->id==snap_id,-2404);auto& snap=*b.snapshot;
                    require(snap.phase==EsentState::SnapshotPhase::Prepared && !snap.failed,-2401);
                    members=snap.prepared;if(members.empty() && !(snap.flags&8U))for(const auto& [id,inst]:b.instances)if(inst.initialized)members.insert(id);
                    for(const auto id:members){const auto it=b.instances.find(id);require(it!=b.instances.end() && it->second.initialized && !it->second.stopping && !it->second.backup,-2403);}
                    snap.failed=true;   // 失敗後同一快照不可再凍結
                }
                for(const auto id:members){const auto r=co_await flush_instance(id);if(r<0)throw ese_api::Error{r};}
                for(unsigned spin=0;;++spin){
                    bool busy=false;{const auto& b=esent_bridge();for(const auto& [id,doc]:b.documents)busy|=members.contains(doc.instance) && doc.flushing;}
                    if(!busy)break;require(spin<5000,-2403);(void)co_await kernel("Sleep",{1});
                }
                auto& b=esent_bridge();require(b.snapshot && b.snapshot->id==snap_id,-2404);auto& snap=*b.snapshot;
                std::erase_if(members,[&](std::uint64_t id){return !b.instances.contains(id);});
                ese_api::InstanceInfoImage image(b,wide,bits/8,&members);
                const auto buffer=allocate_heap(m,std::max<std::size_t>(image.size(),1));require(buffer!=0,-1011);
                try{image.write(m,buffer);}catch(...){(void)free_heap(m,buffer,gs);throw;}
                b.info_buffers.insert(buffer);
                snap.phase=EsentState::SnapshotPhase::Frozen;snap.failed=false;snap.instances=members;snap.deadline=ese_api::steady_ms()+b.defaults.at(82).number;
                m.store(GuestAddress{call(1)},32,image.count());m.store(GuestAddress{call(2)},bits,buffer);
            }
            else if(name.starts_with("JetBackup")){
                // JetBackup(szBackupPath, grbit, pfnStatus)／JetBackupInstance(instance, szBackupPath, grbit, pfnStatus)：
                // 每個資料庫寫成目錄中的同名檔案（已提交內容），並寫入還原用的清單。沒有交易記錄檔：增量備份無法進行。
                const bool per=name.starts_with("JetBackupInstance");const unsigned k=per?1U:0U;std::uint64_t id{};
                {auto& b=esent_bridge();(void)ese_api::running_instance(b,call(0),!per,nil,&id);}
                const auto grbit=d(k+1);require(!(grbit&~5U),-900);require(!(grbit&1U),-526);   // JET_bitBackupIncremental 1、JET_bitBackupAtomic 4
                const auto pfn=call(k+2);
                if(call(k)){
                    auto text=ese_api::input(m,call(k),wide);require(!text.empty(),-1023);const auto dir=full(std::move(text));
                    bool create_path{};
                    {auto& b=esent_bridge();auto& inst=b.instances.at(id);require(!inst.backup,-505);create_path=inst.parameters.at(100).number!=0;}
                    const auto attributes=static_cast<std::uint32_t>((co_await path_call("GetFileAttributesW",dir,{})).first);
                    if(attributes==0xFFFFFFFFU){require(create_path,-1023);require((co_await path_call("CreateDirectoryW",dir,{0})).first!=0,-1023);}
                    else require(attributes&0x10U,-1023);
                    const bool atomic=grbit&4U;
                    if(!atomic)require(co_await directory_empty(dir),-504);   // JET_errBackupDirectoryNotEmpty
                    struct Item {std::u16string file,original;esent::Binary bytes;};std::vector<Item> items;
                    {
                        auto& b=esent_bridge();std::set<std::u16string> used;
                        for(const auto doc_id:ese_api::backup_documents(b,id)){
                            const auto& doc=b.documents.at(doc_id);auto file=base_name(doc.path);
                            for(unsigned n=2;!used.insert(ese_api::folded(file)).second;++n)file=std::u16string(u"db")+utf8_to_utf16(std::to_string(n))+u"-"+base_name(doc.path);
                            items.push_back({file,doc.path,es::serialize(doc.store,serialize_options(doc.requested_pages),ese_api::sort_key())});
                        }
                    }
                    std::u16string list;for(const auto& item:items){list+=item.file;list+=u'|';list+=item.original;list+=u"\r\n";}
                    {auto bytes=utf16_bytes(list);bytes.resize(list.size()*2);items.push_back({std::u16string(manifest_name),{},std::move(bytes)});}   // 不含結尾 NUL
                    const auto total=static_cast<std::uint32_t>(items.size());
                    (void)co_await status(pfn,0,9,5,0,total);   // JET_snpBackup、JET_sntBegin
                    std::vector<std::u16string> written;std::int32_t error=0;
                    for(std::uint32_t i=0;i<total && !error;++i){
                        const auto target=join(dir,items[i].file)+(atomic?u".tmp":u"");
                        error=co_await write_all(target,items[i].bytes,2);if(!error)written.push_back(target);
                        (void)co_await status(pfn,0,9,0,i+1,total);
                    }
                    if(!error && atomic)for(std::uint32_t i=0;i<total;++i){
                        const auto target=join(dir,items[i].file);
                        const auto target_text=guest_text(target);
                        const auto moved=(co_await path_call("MoveFileExW",written[i],{target_text,9})).first;(void)free_heap(m,target_text,gs);   // MOVEFILE_REPLACE_EXISTING｜WRITE_THROUGH
                        if(!moved){error=-1022;break;}
                        written[i]=target;
                    }
                    if(error){
                        for(const auto& path:written)(void)co_await delete_file(path);
                        (void)co_await status(pfn,0,9,3,0,total);throw ese_api::Error{error};   // JET_sntFail
                    }
                    (void)co_await status(pfn,0,9,6,total,total);   // JET_sntComplete
                }
            }
            else if(name.starts_with("JetRestore")){
                // JetRestore(sz, pfn)／JetRestore2(sz, szDest, pfn)／JetRestoreInstance(instance, sz, szDest, pfn)：依備份清單複製資料庫到原位置或 szDest。
                const bool per=name.starts_with("JetRestoreInstance"),second=name.starts_with("JetRestore2");const unsigned k=per?1U:0U;
                {
                    auto& b=esent_bridge();std::uint64_t id{};
                    if(!per)require(!b.multi_instance,-1081);
                    else{id=call(0);if(!id || id==nil){require(!b.multi_instance,-1003);id=0;}else require(b.instances.contains(id),-1003);}
                    if(!id)id=b.legacy_instance;if(id && b.instances.contains(id))require(!b.instances.at(id).initialized,-1030);   // JET_errAlreadyInitialized
                }
                auto source_text=ese_api::input(m,call(k),wide);require(!source_text.empty(),-1023);const auto source=full(std::move(source_text));
                std::u16string dest;if(per || second){auto text=ese_api::input(m,call(k+1),wide);if(!text.empty())dest=full(std::move(text));}
                const auto pfn=call(per || second?k+2:k+1);
                auto [list_error,list_bytes]=co_await read_all(join(source,manifest_name));
                if(list_error<0)throw ese_api::Error{list_error==-1811 || list_error==-1023?-526:list_error};   // 沒有清單：不是本引擎的備份（JET_errInvalidBackup）
                std::u16string list;for(std::size_t i=0;i+1<list_bytes.size();i+=2)list+=static_cast<char16_t>(list_bytes[i]|(list_bytes[i+1]<<8));
                while(!list.empty() && list.back()==0)list.pop_back();   // 舊版清單結尾的 NUL
                struct Entry {std::u16string file,target;};std::vector<Entry> entries;
                for(std::size_t at=0;at<list.size();){
                    auto end=list.find(u"\r\n",at);if(end==std::u16string::npos)end=list.size();const auto line=list.substr(at,end-at);at=end+2;
                    if(line.empty())continue;const auto bar=line.find(u'|');require(bar!=std::u16string::npos && bar && bar+1<line.size(),-526);
                    const auto original=line.substr(bar+1);entries.push_back({line.substr(0,bar),dest.empty()?original:join(dest,base_name(original))});
                }
                {auto& b=esent_bridge();for(const auto& e:entries)for(const auto& [id,doc]:b.documents)require(doc.key!=ese_api::folded(e.target),-1202);}
                const auto total=static_cast<std::uint32_t>(entries.size());const auto page_size=esent_bridge().page_size;
                (void)co_await status(pfn,0,8,5,0,total);   // JET_snpRestore
                for(std::uint32_t i=0;i<total;++i){
                    auto [error,bytes]=co_await read_all(join(source,entries[i].file));if(error<0)throw ese_api::Error{error};
                    const auto data=esent::parse(esent::Binary(bytes));require(data.page_size==page_size,-1213);require(data.state==3,-550);
                    const auto written=co_await write_all(entries[i].target,bytes,2);if(written<0)throw ese_api::Error{written};
                    (void)co_await status(pfn,0,8,0,i+1,total);
                }
                (void)co_await status(pfn,0,8,6,total,total);
            }
            else if(name.starts_with("JetExternalRestore")){
                // 串流備份的資料庫檔案已由呼叫端寫回；沒有交易記錄檔可重播，這裡核對對應的資料庫是一致的（乾淨關閉）。
                const bool second=name.starts_with("JetExternalRestore2");
                {auto& b=esent_bridge();require(!b.legacy_instance || !b.instances.at(b.legacy_instance).initialized,-1080);}
                const auto count=static_cast<std::int32_t>(d(3));require(count>=0 && count<=1024 && (!count || call(2)));
                if(second){
                    require(!call(6));require(!call(7)==!call(8));   // szTargetInstanceName 已停用；記錄與檢查點路徑須同時提供
                    if(call(5)){const unsigned size=wide?20U:16U;m.check(GuestAddress{call(5)},size,Access::Read);require(m.load(GuestAddress{call(5)},32)==size);}
                }
                const auto pfn=call(second?9:7);const unsigned ptr=x86?4U:8U;std::vector<std::u16string> targets;
                for(std::int32_t i=0;i<count;++i){
                    const auto at=call(2)+static_cast<std::uint64_t>(i)*2*ptr;const auto old_name=m.load(GuestAddress{at},bits),new_name=m.load(GuestAddress{at+ptr},bits);
                    auto text=ese_api::input(m,new_name?new_name:old_name,wide);require(!text.empty(),-1023);targets.push_back(full(std::move(text)));
                }
                const auto total=static_cast<std::uint32_t>(targets.size());
                (void)co_await status(pfn,0,8,5,0,total);
                for(std::uint32_t i=0;i<total;++i){
                    auto [error,bytes]=co_await read_all(targets[i]);if(error<0)throw ese_api::Error{error};
                    const auto header=esent::file_header(bytes,true);require(header.size()>=56,-1206);
                    const auto state_value=static_cast<std::uint32_t>(header[52])|(static_cast<std::uint32_t>(header[53])<<8)|(static_cast<std::uint32_t>(header[54])<<16)|(static_cast<std::uint32_t>(header[55])<<24);
                    require(state_value==3,-550);
                    (void)co_await status(pfn,0,8,0,i+1,total);
                }
                (void)co_await status(pfn,0,8,6,total,total);
            }
            else if(name.starts_with("JetCompact")){
                // JetCompact(sesid, szDatabaseSrc, szDatabaseDest, pfnStatus, pconvert, grbit)：離線複製成緊密的新檔案（目的檔不可已存在）。
                {auto& b=esent_bridge();require(!b.session(sid).transaction_level,-1108);}   // JET_errInTransaction
                require(!call(4),-1001);const auto grbit=d(5);require(!(grbit&~0x60U),-900);   // JET_bitCompactStats 0x20、JET_bitCompactRepair 0x40
                auto source_text=ese_api::input(m,call(1),wide),dest_text=ese_api::input(m,call(2),wide);require(!source_text.empty() && !dest_text.empty(),-1217);
                const auto source=full(std::move(source_text)),dest=full(std::move(dest_text));require(ese_api::folded(source)!=ese_api::folded(dest));
                {auto& b=esent_bridge();for(const auto& [id,doc]:b.documents)require(doc.key!=ese_api::folded(source) && doc.key!=ese_api::folded(dest),-1202);}
                const auto pfn=call(3);
                auto [error,bytes]=co_await read_all(source);if(error<0)throw ese_api::Error{error};
                (void)co_await status(pfn,sid,4,5,0,2);   // JET_snpCompact
                const auto data=esent::parse(std::move(bytes));require(data.state==3 || (grbit&0x40U),-550);
                const auto store=es::load(data,ese_api::sort_key());
                const auto output=es::serialize(store,serialize_options(),ese_api::sort_key());(void)esent::parse(esent::Binary(output));
                (void)co_await status(pfn,sid,4,0,1,2);
                const auto written=co_await write_all(dest,output,1);if(written<0)throw ese_api::Error{written};
                (void)co_await status(pfn,sid,4,6,2,2);
            }
            else if(name=="JetGrowDatabase"){
                // JetGrowDatabase(sesid, dbid, cpg, pcpgReal)：只擴大；新增的頁為可用空間。
                const auto dbid=d(1),pages=d(2);if(call(3))ese_api::writable(m,call(3),4);
                std::optional<std::uint32_t> previous;
                {
                    auto& b=esent_bridge();auto& doc=b.document(sid,dbid);require(!(b.session(sid).databases.at(dbid).flags&1U),-1008);
                    require(!doc.maximum_pages || pages<=doc.maximum_pages,-1012);   // JET_errOutOfDatabaseSpace
                    require((std::uint64_t{pages}+2)*doc.store.page_size<=esent::default_limit,-1012);   // 超過剖析器上限的檔案無法再讀回
                    if(pages>std::max(ese_api::file_pages(doc.data),doc.requested_pages)){previous=doc.requested_pages;doc.requested_pages=pages;doc.store.dirty=true;}
                }
                result=co_await flush(dbid);
                if(result<0 && previous){auto& b=esent_bridge();if(const auto it=b.documents.find(dbid);it!=b.documents.end())it->second.requested_pages=*previous;}   // 失敗不留下之後每次寫回都失敗的大小
                auto& b=esent_bridge();const auto it=b.documents.find(dbid);
                if(result>=0 && call(3))m.store(GuestAddress{call(3)},32,it==b.documents.end()?0:std::max(ese_api::file_pages(it->second.data),it->second.requested_pages));
            }
            else if(name.starts_with("JetSetDatabaseSize")){
                // JetSetDatabaseSize(sesid, szDatabaseName, cpg, pcpgReal)：未附加的資料庫檔案，只擴大（至少 256 頁）。
                {auto& b=esent_bridge();(void)b.session(sid);}
                auto text=ese_api::input(m,call(1),wide);require(!text.empty(),-1217);const auto path=full(std::move(text));const auto pages=d(2);
                require(pages>=256);if(call(3))ese_api::writable(m,call(3),4);
                require((std::uint64_t{pages}+2)*esent_bridge().page_size<=esent::default_limit,-1012);   // JET_errOutOfDatabaseSpace
                {auto& b=esent_bridge();for(const auto& [id,doc]:b.documents)require(doc.key!=ese_api::folded(path),-1202);}
                auto [error,bytes]=co_await read_all(path);if(error<0)throw ese_api::Error{error};
                const auto data=esent::parse(std::move(bytes));require(data.state==3,-550);
                auto current=ese_api::file_pages(data);
                if(pages>current){
                    const auto store=es::load(data,ese_api::sort_key());
                    const auto output=es::serialize(store,serialize_options(pages),ese_api::sort_key());(void)esent::parse(esent::Binary(output));
                    const auto written=co_await write_all(path,output,3);if(written<0)throw ese_api::Error{written};current=pages;
                }
                if(call(3))m.store(GuestAddress{call(3)},32,current);
            }
            else if(name.starts_with("JetDefragment2")){
                // 重組在啟動時即完成：啟動成功後以 JET_cbtypOnlineDefragCompleted 呼叫回呼（停止時不呼叫）。
                const auto grbit=d(6);const auto callback=call(5);
                {auto& b=esent_bridge();result=ese_api::defragment(b,m,sid,d(1),ese_api::input(m,call(2),wide),call(3),call(4),grbit);}
                if(result==0)(void)co_await invoke_callback(callback,sid,d(1),nil,0x100,0,0,0,0);
            }
            else result=-1003;
        }catch(...){failure=std::current_exception();}
        if(failure){
            try{std::rethrow_exception(failure);}
            catch(const ese_api::Error& error){result=error.code;}
            catch(const esent::Error& error){result=ese_api::format_error(error);}
            catch(const MemoryFault&){result=-1003;}
            catch(const std::bad_alloc&){result=-1011;}
            catch(const std::invalid_argument&){result=-1003;}
        }
        last_error_=saved;
        call.return_to(gs,static_cast<std::uint32_t>(result));
        co_return std::nullopt;
    });
}
}
