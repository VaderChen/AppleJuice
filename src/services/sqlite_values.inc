struct SqliteServices::OwnedValue {
    std::recursive_mutex mutex;
    sqlite3_value* value{};
    ~OwnedValue(){sqlite3_value_free(value);}
};

namespace {
constexpr char guest_pointer_type[]="applejuice.sqlite.guest-pointer";
struct GuestSqlPointer {std::uint64_t address;std::string type;bool named;};

SqlValueRef read_sql_value_ref(const GuestMemory& memory,std::uint64_t address){
    static_assert(sizeof(SqlValueRef)==32);
    std::array<std::uint8_t,sizeof(SqlValueRef)> data;
    memory.read(GuestAddress{address},data);
    return std::bit_cast<SqlValueRef>(data);
}
int bind_guest_pointer(sqlite3_stmt* stmt,const GuestMemory& memory,const SqlDbRequest& q){
    auto pointer=std::make_unique<GuestSqlPointer>(GuestSqlPointer{
        q.input,guest_string(memory,q.value),q.value!=0});
    // 內建 SQL 擴充可能把自己的型別轉回宿主物件。客體位址只放進相容層的專用型別。
    return sqlite3_bind_pointer(stmt,q.index,pointer.release(),guest_pointer_type,
        [](void* p){delete static_cast<GuestSqlPointer*>(p);});
}
int read_sql_value(sqlite3_value* v,GuestMemory& memory,SqlDbRequest& q){
    const void* text=nullptr;
    std::size_t bytes=0;
    switch(q.flags){
    case SqlValueProbe:q.value=1;return SQLITE_OK;
    case SqlValueType:q.value=static_cast<unsigned>(sqlite3_value_type(v));return SQLITE_OK;
    case SqlValueNumericType:q.value=static_cast<unsigned>(sqlite3_value_numeric_type(v));return SQLITE_OK;
    case SqlValueInt:q.value=static_cast<std::uint64_t>(static_cast<std::int64_t>(sqlite3_value_int(v)));return SQLITE_OK;
    case SqlValueInt64:q.value=static_cast<std::uint64_t>(sqlite3_value_int64(v));return SQLITE_OK;
    case SqlValueDouble:q.value=std::bit_cast<std::uint64_t>(sqlite3_value_double(v));return SQLITE_OK;
    case SqlValueEncoding:q.value=static_cast<unsigned>(sqlite3_value_encoding(v));return SQLITE_OK;
    case SqlValueBytes:q.value=static_cast<unsigned>(sqlite3_value_bytes(v));return SQLITE_OK;
    case SqlValueBytes16:q.value=static_cast<unsigned>(sqlite3_value_bytes16(v));return SQLITE_OK;
    case SqlValueSubtype:q.value=sqlite3_value_subtype(v);return SQLITE_OK;
    case SqlValueFrombind:q.value=static_cast<unsigned>(sqlite3_value_frombind(v));return SQLITE_OK;
    case SqlValueNochange:q.value=static_cast<unsigned>(sqlite3_value_nochange(v));return SQLITE_OK;
    case SqlValuePointer:{
        const auto* p=static_cast<const GuestSqlPointer*>(sqlite3_value_pointer(v,guest_pointer_type));
        q.value=p && p->named && q.extra && p->type==guest_string(memory,q.extra)?p->address:0;
        return SQLITE_OK;
    }
    case SqlValueBlob:
        text=sqlite3_value_blob(v);
        if(text)bytes=static_cast<unsigned>(sqlite3_value_bytes(v));
        break;
    case SqlValueText:
        text=sqlite3_value_text(v);
        if(text)bytes=static_cast<unsigned>(sqlite3_value_bytes(v))+1U;
        break;
    case SqlValueText16:case SqlValueText16Le:case SqlValueText16Be:
        // bytes16 可能改變原生儲存的編碼。先取得長度，再取得呼叫端指定的位元組序。
        bytes=static_cast<unsigned>(sqlite3_value_bytes16(v))+2U;
        text=q.flags==SqlValueText16Be?sqlite3_value_text16be(v):
             q.flags==SqlValueText16Le?sqlite3_value_text16le(v):sqlite3_value_text16(v);
        break;
    default:return SQLITE_MISUSE;
    }
    copy_result(memory,q,text,text?bytes:0);
    return SQLITE_OK;
}
}

template<class Read>
int SqliteServices::with_value(const SqlValueRef& ref,Connection* destination,Read&& read){
    if(ref.reserved==SqlValueArgument){
        const auto* event=SqlFunctionEvent::find(this,ref.db,ref.stmt);
        if(!event || ref.column<0 || ref.column>=event->count)return SQLITE_MISUSE;
        if(destination){std::lock_guard lock(destination->mutex);return read(event->arguments[ref.column]);}
        return read(event->arguments[ref.column]);
    }
    const auto locked=[&](std::recursive_mutex& source,auto&& access){
        if(destination && &destination->mutex!=&source){
            std::scoped_lock lock(source,destination->mutex);
            return access();
        }
        std::lock_guard lock(source);
        return access();
    };
    if(ref.key){
        std::shared_ptr<OwnedValue> value;
        {
            std::lock_guard lock(mutex_);
            auto it=values_.find(ref.key);
            if(it==values_.end())return SQLITE_MISUSE;
            value=it->second;
        }
        return locked(value->mutex,[&]{return read(value->value);});
    }
    std::shared_ptr<Connection> db;
    {
        std::lock_guard lock(mutex_);
        auto it=dbs_.find(ref.db);
        if(it==dbs_.end())return SQLITE_MISUSE;
        db=it->second;
    }
    return locked(db->mutex,[&]{
        auto* stmt=db->statement(ref.stmt);
        if(!stmt)return SQLITE_MISUSE;
        sqlite3_mutex* gate=sqlite3_db_mutex(db->handle);
        sqlite3_mutex_enter(gate);
        struct Unlock {sqlite3_mutex* gate;~Unlock(){sqlite3_mutex_leave(gate);}} unlock{gate};
        return read(sqlite3_column_value(stmt,ref.column));
    });
}

int SqliteServices::value_call(GuestMemory& memory,SqlDbRequest& q){
    const auto ref=read_sql_value_ref(memory,q.input);
    if(q.flags==SqlValueFree){
        std::lock_guard lock(mutex_);
        return ref.key && values_.erase(ref.key)?SQLITE_OK:SQLITE_MISUSE;
    }
    return with_value(ref,nullptr,[&](sqlite3_value* source){
        if(q.flags!=SqlValueDuplicate)return read_sql_value(source,memory,q);
        if(!q.value)return SQLITE_MISUSE;
        auto copy=std::make_shared<OwnedValue>();
        copy->value=sqlite3_value_dup(source);
        if(!copy->value)return SQLITE_NOMEM;
        std::lock_guard lock(mutex_);
        return values_.emplace(q.value,std::move(copy)).second?SQLITE_OK:SQLITE_MISUSE;
    });
}
int SqliteServices::bind_sql_value(GuestMemory& memory,SqlDbRequest& q,Connection& destination){
    const auto ref=read_sql_value_ref(memory,q.input);
    return with_value(ref,&destination,[&](sqlite3_value* source){
        auto it=destination.statements.find(q.stmt);
        if(it==destination.statements.end())return SQLITE_MISUSE;
        const int rc=sqlite3_bind_value(it->second,q.index,source);
        q.present=rc==SQLITE_OK || rc==SQLITE_TOOBIG || rc==SQLITE_NOMEM;
        return rc;
    });
}
