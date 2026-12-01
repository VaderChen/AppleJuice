#include "sqlite_database.hpp"
#include "sqlite_hook_call.h"
#include "sqlite_function_call.h"
#include "sqlite_rtree_call.h"
#include "crt_bounded_length.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/unicode.hpp"
#include <sqlite3.h>
#include <bit>
#include <atomic>
#include <cstring>
#include <exception>
#include <shared_mutex>
#include <utility>

namespace x64arm {
struct SqliteServices::Connection {
    std::recursive_mutex mutex;
    std::shared_mutex lifetime;
    sqlite3* handle{};
    bool zombie{};
    std::map<std::uint64_t,sqlite3_stmt*> statements;
    std::map<std::uint64_t,sqlite3_blob*> blobs;
    std::size_t active_backups{};
    struct Hook {std::uint64_t function{},context{};};
    std::array<Hook,SqlHookCount> hooks{};
    Hook collation_needed{},authorizer{},trace{},profile{};
    unsigned trace_mask{};
    bool trace_call_active{};
    std::map<sqlite3_stmt*,std::uint64_t> borrowed_statements;
    std::uint64_t guest_key{},hook_entry{};
    ReadOnlyFiles& files;
    std::u16string cwd,temp,data;
    std::uint64_t filetime;

    explicit Connection(const sqlite_guest::FileContext& env):files(env.files),cwd(env.current_directory),
        temp(env.temporary_directory),data(env.data_directory),filetime(env.filetime){}
    bool has_resources() const{return !statements.empty() || !blobs.empty() || active_backups!=0;}
    sqlite3_stmt* statement(std::uint64_t key) const{
        if(!key)return nullptr;
        if(const auto it=statements.find(key);it!=statements.end())return it->second;
        for(const auto& [native,guest]:borrowed_statements)if(guest==key)return native;
        return nullptr;
    }
    ~Connection(){
        const sqlite_guest::FileContext env{files,cwd,temp,data,filetime};
        sqlite_guest::FileScope scope(env);
        for(const auto& [id,stmt]:statements){(void)id;sqlite3_finalize(stmt);}
        for(const auto& [id,blob]:blobs){(void)id;sqlite3_blob_close(blob);}
        if(handle)sqlite3_close_v2(handle);
    }
};
namespace {
constexpr std::uint64_t string_limit=INT32_MAX-2;
// 負長度讀到 NUL；正長度是上限。SQL 文字可在客體頁尾結束，不能先讀過 NUL。
std::string guest_string(const GuestMemory& memory,std::uint64_t at,int length=-1,unsigned unit=1,
                         std::uint64_t limit=string_limit){
    if(!at)return {};
    const auto maximum=length<0?limit:std::min(limit,static_cast<std::uint64_t>(length));
    const auto units=crt_bounded_length(memory,at,maximum/unit,unit);
    auto bytes=units*unit;
    if(bytes==maximum-maximum%unit)bytes=maximum;
    std::string result(static_cast<std::size_t>(bytes)+2,'\0');
    if(bytes)memory.read(GuestAddress{at},{reinterpret_cast<std::uint8_t*>(result.data()),static_cast<std::size_t>(bytes)});
    return result;
}
std::string guest_sql_name(const GuestMemory& memory,std::uint64_t address,bool wide,std::uint64_t limit=string_limit){
    auto bytes=guest_string(memory,address,-1,wide?2:1,limit);
    if(!wide || !address)return bytes;
    std::u16string units((bytes.size()-2)/2,0);
    if(!units.empty())std::memcpy(units.data(),bytes.data(),units.size()*2);
    const bool swapped=!units.empty() && units.front()==0xfffe;
    const bool bom=swapped || (!units.empty() && units.front()==0xfeff);
    if(swapped)for(auto& u:units)u=static_cast<char16_t>((u>>8)|(static_cast<unsigned>(u)<<8));
    return utf16_to_utf8_lossy(std::u16string_view(units).substr(bom?1:0));
}
void copy_result(GuestMemory& memory,SqlDbRequest& q,const void* data,std::size_t bytes){
    q.present=data!=nullptr;
    q.value=bytes;
    if(data && q.output && q.capacity>=bytes && bytes)
        memory.write(GuestAddress{q.output},{static_cast<const std::uint8_t*>(data),bytes});
}
std::size_t wide_bytes(const void* text){
    if(!text)return 0;
    const auto* p=static_cast<const char16_t*>(text);
    return (std::char_traits<char16_t>::length(p)+1)*2;
}
void copy_cstring(GuestMemory& mem,SqlDbRequest& q,const char* s){
    copy_result(mem,q,s,s?std::strlen(s)+1:0);
}
int db_number(sqlite3* db,const GuestMemory& mem,SqlDbRequest& q){
    auto integer=[&](auto v){q.value=static_cast<std::uint64_t>(v);return SQLITE_OK;};
    switch(q.flags){
    case SqlErrCode:return integer(sqlite3_errcode(db));
    case SqlExtendedErrCode:return integer(sqlite3_extended_errcode(db));
    case SqlErrorOffset:return integer(sqlite3_error_offset(db));
    case SqlExtendedResults:return integer(sqlite3_extended_result_codes(db,q.index));
    case SqlChanges:return integer(sqlite3_changes(db));
    case SqlChanges64:return integer(sqlite3_changes64(db));
    case SqlTotalChanges:return integer(sqlite3_total_changes(db));
    case SqlTotalChanges64:return integer(sqlite3_total_changes64(db));
    case SqlLastRow:return integer(sqlite3_last_insert_rowid(db));
    case SqlSetLastRow:sqlite3_set_last_insert_rowid(db,static_cast<sqlite3_int64>(q.value));return SQLITE_OK;
    case SqlAutoCommit:return integer(sqlite3_get_autocommit(db));
    case SqlLimit:return integer(sqlite3_limit(db,q.index,static_cast<int>(q.value)));
    case SqlReleaseDbMemory:return integer(sqlite3_db_release_memory(db));
    case SqlBusyTimeout:return integer(sqlite3_busy_timeout(db,q.index));
    case SqlWalAutocheckpoint:return integer(sqlite3_wal_autocheckpoint(db,q.index));
    case SqlDbReadOnly:case SqlTxnState:{
        const auto name=guest_string(mem,q.input);
        const char* s=q.input?name.c_str():nullptr;
        return integer(q.flags==SqlDbReadOnly?sqlite3_db_readonly(db,s):sqlite3_txn_state(db,s));
    }
    default:return SQLITE_MISUSE;
    }
}
int db_string(sqlite3* db,GuestMemory& mem,SqlDbRequest& q){
    switch(q.flags){
    case SqlErrMessage:copy_cstring(mem,q,sqlite3_errmsg(db));break;
    case SqlErrMessage16:{
        const auto* s=sqlite3_errmsg16(db);copy_result(mem,q,s,wide_bytes(s));break;
    }
    case SqlDbName:copy_cstring(mem,q,sqlite3_db_name(db,q.index));break;
    case SqlDbFile:{
        const auto key=guest_string(mem,q.input);
        const auto* s=sqlite3_db_filename(db,q.input?key.c_str():nullptr);
        if(!s){copy_result(mem,q,nullptr,0);break;}
        // 客體的 sqlite3_filename 同時保存資料庫、日誌、WAL 名稱及 URI 鍵值。
        std::string packed;
        const auto append=[&](const char* v){if(v)packed.append(v);packed.push_back(0);};
        append(s);append(sqlite3_filename_journal(s));append(sqlite3_filename_wal(s));
        for(int i=0;const char* name=sqlite3_uri_key(s,i);++i){append(name);append(sqlite3_uri_parameter(s,name));}
        append(nullptr);
        copy_result(mem,q,packed.data(),packed.size());break;
    }
    default:return SQLITE_MISUSE;
    }
    return SQLITE_OK;
}
int stmt_number(sqlite3_stmt* s,const GuestMemory& mem,SqlDbRequest& q){
    auto integer=[&](auto v){q.value=static_cast<std::uint64_t>(v);return SQLITE_OK;};
    switch(q.flags){
    case SqlColumnCount:return integer(sqlite3_column_count(s));
    case SqlDataCount:return integer(sqlite3_data_count(s));
    case SqlColumnType:return integer(sqlite3_column_type(s,q.index));
    case SqlColumnInt:return integer(sqlite3_column_int(s,q.index));
    case SqlColumnInt64:return integer(sqlite3_column_int64(s,q.index));
    case SqlColumnDouble:q.value=std::bit_cast<std::uint64_t>(sqlite3_column_double(s,q.index));return SQLITE_OK;
    case SqlColumnBytes:return integer(sqlite3_column_bytes(s,q.index));
    case SqlColumnBytes16:return integer(sqlite3_column_bytes16(s,q.index));
    case SqlBindCount:return integer(sqlite3_bind_parameter_count(s));
    case SqlBindIndex:{
        if(!q.input)return integer(0);
        const auto name=guest_string(mem,q.input);
        return integer(sqlite3_bind_parameter_index(s,name.c_str()));
    }
    case SqlStmtBusy:return integer(sqlite3_stmt_busy(s));
    case SqlStmtExpired:return integer(sqlite3_expired(s));
    case SqlStmtReadOnly:return integer(sqlite3_stmt_readonly(s));
    case SqlStmtIsExplain:return integer(sqlite3_stmt_isexplain(s));
    case SqlStmtExplain:return integer(sqlite3_stmt_explain(s,q.index));
    case SqlStmtStatus:return integer(sqlite3_stmt_status(s,q.index,static_cast<int>(q.value)));
    default:return SQLITE_MISUSE;
    }
}
int stmt_string(sqlite3_stmt* s,GuestMemory& mem,SqlDbRequest& q){
    const void* data=nullptr;
    std::size_t size=0;
    const auto text=[&](const char* v){data=v;size=v?std::strlen(v)+1:0;};
    const auto wide=[&](const void* v){data=v;size=wide_bytes(v);};
    std::unique_ptr<char,decltype(&sqlite3_free)> expanded(nullptr,&sqlite3_free);
    switch(q.flags){
    case SqlColumnText:data=sqlite3_column_text(s,q.index);
        if(data)size=static_cast<unsigned>(sqlite3_column_bytes(s,q.index))+1U;break;
    case SqlColumnText16:data=sqlite3_column_text16(s,q.index);
        if(data)size=static_cast<unsigned>(sqlite3_column_bytes16(s,q.index))+2U;break;
    case SqlColumnBlob:data=sqlite3_column_blob(s,q.index);
        if(data)size=static_cast<unsigned>(sqlite3_column_bytes(s,q.index));break;
    case SqlColumnName:text(sqlite3_column_name(s,q.index));break;
    case SqlColumnName16:wide(sqlite3_column_name16(s,q.index));break;
    case SqlColumnDeclType:text(sqlite3_column_decltype(s,q.index));break;
    case SqlColumnDeclType16:wide(sqlite3_column_decltype16(s,q.index));break;
    case SqlColumnDatabase:text(sqlite3_column_database_name(s,q.index));break;
    case SqlColumnDatabase16:wide(sqlite3_column_database_name16(s,q.index));break;
    case SqlColumnTable:text(sqlite3_column_table_name(s,q.index));break;
    case SqlColumnTable16:wide(sqlite3_column_table_name16(s,q.index));break;
    case SqlColumnOrigin:text(sqlite3_column_origin_name(s,q.index));break;
    case SqlColumnOrigin16:wide(sqlite3_column_origin_name16(s,q.index));break;
    case SqlBindName:text(sqlite3_bind_parameter_name(s,q.index));break;
    case SqlOriginalSql:text(sqlite3_sql(s));break;
    case SqlExpandedSql:expanded.reset(sqlite3_expanded_sql(s));text(expanded.get());break;
    default:return SQLITE_MISUSE;
    }
    copy_result(mem,q,data,size);
    return SQLITE_OK;
}
int bind_guest_pointer(sqlite3_stmt*,const GuestMemory&,const SqlDbRequest&);
int bind_value(sqlite3_stmt* s,const GuestMemory& mem,const SqlDbRequest& q){
    const int i=q.index;
    switch(q.flags){
    case SqlBindNull:return sqlite3_bind_null(s,i);
    case SqlBindInt:return sqlite3_bind_int(s,i,static_cast<int>(q.value));
    case SqlBindInt64:return sqlite3_bind_int64(s,i,static_cast<sqlite3_int64>(q.value));
    case SqlBindDouble:return sqlite3_bind_double(s,i,std::bit_cast<double>(q.value));
    case SqlBindZero:return sqlite3_bind_zeroblob(s,i,static_cast<int>(q.value));
    case SqlBindZero64:return sqlite3_bind_zeroblob64(s,i,q.value);
    case SqlBindPointer:return bind_guest_pointer(s,mem,q);
    case SqlBindBlob:case SqlBindText:break;
    default:return SQLITE_MISUSE;
    }
    if(!q.input)return sqlite3_bind_null(s,i);
    const auto limit=static_cast<unsigned>(sqlite3_limit(sqlite3_db_handle(s),SQLITE_LIMIT_LENGTH,-1));
    auto length=q.value;
    const auto enc=static_cast<unsigned char>(q.extra);
    if(q.length<0){
        if(q.flags!=SqlBindText)return SQLITE_MISUSE;
        const unsigned unit=enc==SQLITE_UTF8?1U:2U;
        length=crt_bounded_length(mem,q.input,(static_cast<std::uint64_t>(limit)+unit)/unit,unit)*unit;
    }
    if(length>limit){
        const int rc=sqlite3_bind_null(s,i);
        if(rc!=SQLITE_OK)return rc;
        const int set=sqlite3_set_errmsg(sqlite3_db_handle(s),SQLITE_TOOBIG,nullptr);
        return set==SQLITE_OK?SQLITE_TOOBIG:set;
    }
    std::string data(static_cast<std::size_t>(length)+2,0);
    if(length)mem.read(GuestAddress{q.input},{reinterpret_cast<std::uint8_t*>(data.data()),static_cast<std::size_t>(length)});
    if(q.flags==SqlBindBlob)return sqlite3_bind_blob64(s,i,data.data(),length,SQLITE_TRANSIENT);
    return sqlite3_bind_text64(s,i,data.data(),length,SQLITE_TRANSIENT,enc);
}
int prepare(SqliteServices::Connection& db,const GuestMemory& mem,SqlDbRequest& q){
    if(!q.stmt || db.statements.contains(q.stmt))return SQLITE_MISUSE;
    const bool wide=(q.index&16)!=0;
    const auto version=q.index&15;
    const auto limit=static_cast<unsigned>(sqlite3_limit(db.handle,SQLITE_LIMIT_SQL_LENGTH,-1));
    // SQLite 的 SQL 長度上限以 UTF-8 計。UTF-16 可含兩倍數量的來源位元組。
    const auto max=std::min(string_limit,(static_cast<std::uint64_t>(limit)+1)*(wide?2U:1U));
    const auto sql=guest_string(mem,q.input,q.length,wide?2:1,max);
    const char* bytes=q.input?sql.data():nullptr;
    const auto count=bytes?static_cast<int>(sql.size()-2):0;
    if(bytes && static_cast<std::uint64_t>(count)==max && (q.length<0 || static_cast<unsigned>(q.length)>max)){
        const int set=sqlite3_set_errmsg(db.handle,SQLITE_TOOBIG,nullptr);
        return set==SQLITE_OK?SQLITE_TOOBIG:set;
    }
    const void* tail=nullptr;
    sqlite3_stmt* stmt=nullptr;
    int rc;
    if(wide){
        if(version==1)rc=sqlite3_prepare16(db.handle,bytes,count,&stmt,&tail);
        else if(version==2)rc=sqlite3_prepare16_v2(db.handle,bytes,count,&stmt,&tail);
        else rc=sqlite3_prepare16_v3(db.handle,bytes,count,q.flags,&stmt,&tail);
    }else{
        const char* end=nullptr;
        if(version==1)rc=sqlite3_prepare(db.handle,bytes,count,&stmt,&end);
        else if(version==2)rc=sqlite3_prepare_v2(db.handle,bytes,count,&stmt,&end);
        else rc=sqlite3_prepare_v3(db.handle,bytes,count,q.flags,&stmt,&end);
        tail=end;
    }
    q.value=tail?static_cast<std::uint64_t>(static_cast<const char*>(tail)-bytes):0;
    q.present=stmt!=nullptr;
    if(stmt){
        std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> owner(stmt,&sqlite3_finalize);
        db.statements.emplace(q.stmt,stmt);
        (void)owner.release();
    }
    return rc;
}
}

#include "sqlite_function_state.inc"
#include "sqlite_values.inc"
#include "sqlite_storage.inc"
#include "sqlite_hooks.inc"
#include "sqlite_connection.inc"
#include "sqlite_functions.inc"
#include "sqlite_collations.inc"
#include "sqlite_rtree.inc"
#include "sqlite_trace.inc"
#include "sqlite_images.inc"

int SqliteServices::invoke(GuestMemory& mem,SqlDbRequest& q,const sqlite_guest::FileContext& env){
    static_assert(sizeof(SqlDbRequest)==72);
    sqlite_guest::FileScope scope(env);
    q.present=0;
    try{
        if(q.op==SqlValueCall)return value_call(mem,q);
        if(q.op==SqlFunctionContext)return function_context(mem,q);
        if(!q.db)return SQLITE_MISUSE;
        std::shared_ptr<Connection> db;
        if(q.op==SqlOpen){
            db=std::make_shared<Connection>(env);
            db->guest_key=q.db;db->hook_entry=q.value;
            const auto file=guest_string(mem,q.input,-1,q.index==16?2:1);
            const auto vfs=guest_string(mem,q.extra);
            int rc;
            if(q.index==16)rc=sqlite3_open16(q.input?file.data():nullptr,&db->handle);
            else if(q.index==2)rc=sqlite3_open_v2(q.input?file.c_str():nullptr,&db->handle,
                        static_cast<int>(q.flags),q.extra?vfs.c_str():nullptr);
            else rc=sqlite3_open(q.input?file.c_str():nullptr,&db->handle);
            if(db->handle){
                std::lock_guard lock(mutex_);
                if(!dbs_.emplace(q.db,db).second)return SQLITE_MISUSE;
                q.present=1;
            }
            return rc;
        }
        {
            std::lock_guard lock(mutex_);
            auto found=dbs_.find(q.db);
            if(found==dbs_.end())return SQLITE_MISUSE;
            db=found->second;
        }
        if(q.op==SqlBind && q.flags==SqlBindValue)return bind_sql_value(mem,q,*db);
        if(q.op>=SqlBackupInit && q.op<=SqlBackupFinish)return backup_call(mem,q,db);
        // interrupt 必須能在 sqlite3_step 執行期間送達；僅與銷毀連線同步。
        if(q.op==SqlInterrupt || q.op==SqlIsInterrupted){
            std::shared_lock life(db->lifetime);
            if(!db->handle)return SQLITE_MISUSE;
            if(q.op==SqlInterrupt)sqlite3_interrupt(db->handle);
            else q.value=static_cast<unsigned>(sqlite3_is_interrupted(db->handle));
            return SQLITE_OK;
        }
        std::lock_guard serial(db->mutex);
        if(!db->handle)return SQLITE_MISUSE;
        const SqlTraceScope trace_scope(*db);
        if(q.op==SqlSerialize || q.op==SqlDeserialize)
            return db->zombie?SQLITE_MISUSE:sql_database_image(this,*db,mem,q);
        if(q.op==SqlClose){
            if(db->zombie)return SQLITE_MISUSE;
            if(db->trace_mask&SQLITE_TRACE_CLOSE)trace_sql_event(SQLITE_TRACE_CLOSE,db.get(),db->handle,nullptr);
            if(db->has_resources()){
                q.present=1;
                if(q.flags){db->zombie=true;return SQLITE_OK;}
                sqlite3_set_errmsg(db->handle,SQLITE_BUSY,"unable to close due to unfinalized statements or unfinished backups");
                return SQLITE_BUSY;
            }
            const int rc=close_connection(q.db,*db,q.flags!=0);
            q.present=rc!=SQLITE_OK;
            return rc;
        }
        if(q.op>=SqlBlobOpen && q.op<=SqlBlobWrite)return blob_call(mem,q,*db);
        if(q.op==SqlSetHook){
            if(db->zombie)return SQLITE_MISUSE;
            return q.flags<SqlHookCount?set_sql_hook(*db,q):set_sql_trace(*db,q);
        }
        if(q.op==SqlRegisterFunction)return db->zombie?SQLITE_MISUSE:register_sql_function(this,*db,mem,q);
        if(q.op==SqlRegisterCallback){
            if(q.flags==SqlRegisterRtreeGeometry || q.flags==SqlRegisterRtreeQuery)return register_sql_rtree(this,*db,mem,q);
            return register_sql_callback(this,*db,mem,q);
        }
        if(q.op==SqlExec)return db->zombie?SQLITE_MISUSE:exec_sql(*db,mem,q);
        if(q.op==SqlWalCheckpoint)return db->zombie?SQLITE_MISUSE:sql_checkpoint(db->handle,mem,q);
        if(q.op==SqlPrepare)return db->zombie?SQLITE_MISUSE:prepare(*db,mem,q);
        if(q.op==SqlDbNumber)return db->zombie?SQLITE_MISUSE:db_number(db->handle,mem,q);
        if(q.op==SqlDbString)return db->zombie?SQLITE_MISUSE:db_string(db->handle,mem,q);
        if(q.op==SqlDbStatus)return db->zombie?SQLITE_MISUSE:sql_connection_status(db->handle,q);
        if(q.op==SqlFlushCache)return db->zombie?SQLITE_MISUSE:sqlite3_db_cacheflush(db->handle);
        if(q.op==SqlTableMetadata)return db->zombie?SQLITE_MISUSE:sql_column_metadata(db->handle,mem,q);
        if(q.op==SqlSetError){
            const auto msg=guest_string(mem,q.input);
            return sqlite3_set_errmsg(db->handle,q.index,q.input?msg.c_str():nullptr);
        }
        const auto found=db->statements.find(q.stmt);
        sqlite3_stmt* stmt=found==db->statements.end()?nullptr:found->second;
        if(!stmt && (q.op==SqlStmtNumber || q.op==SqlStmtString))stmt=db->statement(q.stmt);
        if(!stmt)return SQLITE_MISUSE;
        switch(q.op){
        case SqlStep:return sqlite3_step(stmt);
        case SqlReset:return sqlite3_reset(stmt);
        case SqlFinalize:{
            const int rc=sqlite3_finalize(stmt);
            db->statements.erase(found);
            q.output=1;
            q.present=!finish_deferred(q.db,*db);
            return rc;
        }
        case SqlStmtNumber:return stmt_number(stmt,mem,q);
        case SqlStmtString:return stmt_string(stmt,mem,q);
        case SqlBind:{
            const int rc=bind_value(stmt,mem,q);
            // 範圍及狀態錯誤保留舊綁定；成功解綁後的大小或配置失敗則已釋放舊值。
            q.present=rc==SQLITE_OK || rc==SQLITE_TOOBIG || rc==SQLITE_NOMEM;
            return rc;
        }
        case SqlClearBindings:return sqlite3_clear_bindings(stmt);
        case SqlTransferBindings:{
            const auto peer=db->statements.find(q.extra);
            return peer==db->statements.end()?SQLITE_MISUSE:sqlite3_transfer_bindings(stmt,peer->second);
        }
        default:return SQLITE_MISUSE;
        }
    }catch(const std::bad_alloc&){return SQLITE_NOMEM;}
     catch(const std::length_error&){return SQLITE_TOOBIG;}
     catch(const MemoryFault&){return SQLITE_MISUSE;}
}

std::optional<std::uint32_t> WindowsServices::invoke_sqlite_database(GuestState& state,GuestMemory& memory,
        const WindowsServiceDescriptor& service){
    const WindowsCall call(state,memory,service);
    const GuestAddress at{call(0)};
    int result=SQLITE_MISUSE;
    try{
        memory.check(at,sizeof(SqlDbRequest),Access::Write);
        std::array<std::uint8_t,sizeof(SqlDbRequest)> bytes;
        memory.read(at,bytes);
        auto q=std::bit_cast<SqlDbRequest>(bytes);
        // 更換或轉碼資料也可能釋放 UDF 交給 SQLite 的結果。在變更原生狀態前選擇能執行解構回呼的路徑。
        if(local_plain_service_ && (sql_file_operation(q.op) || q.op==SqlRegisterFunction || q.op==SqlFunctionContext || q.op==SqlRegisterCallback ||
           q.op==SqlValueCall || q.op==SqlBind || q.op==SqlClearBindings || q.op==SqlTransferBindings ||
           q.op==SqlStmtString || (q.op==SqlStmtNumber && q.flags>=SqlColumnType && q.flags<=SqlColumnBytes16) ||
           q.op==SqlDetach))throw LocalServiceRefused{};
        const auto directory=[&](std::uint64_t ptr){
            auto s=utf8_to_utf16(read_ansi(memory,ptr,32768U*4));
            return full_windows_environment_path(std::move(s),runtime_.current_directory,runtime_.environment);
        };
        std::u16string data,temp;
        if(call(1))data=directory(call(1));
        if(call(2))temp=directory(call(2));
        else if(sql_file_operation(q.op))temp=temporary_file_directory();
        std::shared_ptr<SqliteServices> dbs;
        {
            static std::mutex creation;
            std::lock_guard lock(creation);
            if(q.op==SqlDetach)dbs=std::move(sqlite_database_);
            else{
                if(!sqlite_database_)sqlite_database_=std::make_shared<SqliteServices>();
                dbs=sqlite_database_;
            }
        }
        struct CallbackContext {WindowsServices& services;GuestState& state;GuestMemory& memory;} context{*this,state,memory};
        SqlHookHost callbacks{&context,[](void* opaque,std::uint64_t target,SqlHookFrame frame,
                                         const SqlCallbackArgs& args)->std::uint64_t{
            auto& ctx=*static_cast<CallbackContext*>(opaque);
            const auto packet=sql_callback_packet(frame,args,ctx.services.x86_);
            const auto address=ctx.services.allocate_heap(ctx.memory,packet.size());
            if(!address)throw std::bad_alloc{};
            std::uint64_t value;
            try{
                ctx.memory.write(GuestAddress{address},packet);
                value=ctx.services.call_guest_nested(ctx.state,ctx.memory,target,{address});
                // 回覆緊接在固定表頭之後，只從宿主分配的範圍取回結果。
                if(!args.reply.empty())ctx.memory.read(GuestAddress{address+sizeof(SqlHookFrame)},args.reply);
            }catch(...){ctx.services.free_heap(ctx.memory,address,ctx.state);throw;}
            ctx.services.free_heap(ctx.memory,address,ctx.state);
            return value;
        },{},dbs.get(),&memory};
        const SqlHookScope hook_scope(callbacks);
        if(q.op==SqlDetach){dbs.reset();result=SQLITE_OK;}
        else result=dbs->invoke(memory,q,{filesystem_,runtime_.current_directory,temp,data,runtime_.system_filetime()});
        if(callbacks.error)std::rethrow_exception(callbacks.error);
        memory.write(at,std::bit_cast<decltype(bytes)>(q));
    }catch(const std::bad_alloc&){result=SQLITE_NOMEM;}
     catch(const std::length_error&){result=SQLITE_TOOBIG;}
     catch(const std::invalid_argument&){result=SQLITE_CANTOPEN;}
     catch(const MemoryFault&){result=SQLITE_MISUSE;}
    call.return_to(state,static_cast<std::uint32_t>(result));
    return std::nullopt;
}
}
