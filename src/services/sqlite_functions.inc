namespace {
struct SqlGuestRelease {
    SqliteServices* owner{};
    std::uint64_t entry{},function{},argument{};
    void run() const noexcept {
        if(function && active_sql_hooks && active_sql_hooks->service==owner)
            (void)invoke_sql_callback(entry,{function,argument,0,0,SqlGuestDestructor,0,0,0},{},0);
    }
};
struct SqlUserFunction {
    SqliteServices* owner;
    std::uint64_t db,entry;
    SqlFunctionDef def;
};
void sql_user_event(sqlite3_context* ctx,int argc,sqlite3_value** argv,unsigned kind) noexcept {
    const auto& f=*static_cast<SqlUserFunction*>(sqlite3_user_data(ctx));
    SqlFunctionEvent event(f.owner,f.db,ctx,argc,argv);
    std::uint64_t target=kind==SqlUdfScalar?f.def.scalar:kind==SqlUdfStep?f.def.step:
                         kind==SqlUdfFinal?f.def.final:kind==SqlUdfValue?f.def.value:f.def.inverse;
    const SqlHookFrame frame{target,f.def.user,f.db,static_cast<std::int64_t>(event.token),kind,argc,0,0};
    if(invoke_sql_callback(f.entry,frame,{},1))sqlite3_result_error(ctx,"guest SQL callback failed",-1);
    if(kind==SqlUdfFinal){
        auto* slot=static_cast<std::uint64_t*>(sqlite3_aggregate_context(ctx,0));
        if(slot && *slot){
            const auto address=std::exchange(*slot,0);
            SqlGuestRelease{f.owner,f.entry,f.def.free_guest,address}.run();
        }
    }
}
void sql_scalar(sqlite3_context* c,int n,sqlite3_value** args){sql_user_event(c,n,args,SqlUdfScalar);}
void sql_step(sqlite3_context* c,int n,sqlite3_value** args){sql_user_event(c,n,args,SqlUdfStep);}
void sql_final(sqlite3_context* c){sql_user_event(c,0,nullptr,SqlUdfFinal);}
void sql_value(sqlite3_context* c){sql_user_event(c,0,nullptr,SqlUdfValue);}
void sql_inverse(sqlite3_context* c,int n,sqlite3_value** args){sql_user_event(c,n,args,SqlUdfInverse);}
void sql_destroy_function(void* p){
    std::unique_ptr<SqlUserFunction> f(static_cast<SqlUserFunction*>(p));
    SqlGuestRelease{f->owner,f->entry,f->def.destroy,f->def.user}.run();
}
int register_sql_function(SqliteServices* owner,SqliteServices::Connection& db,GuestMemory& memory,SqlDbRequest& q){
    if(!q.input || q.length<SqlRegisterUtf8 || q.length>SqlOverload)return SQLITE_MISUSE;
    const auto name=guest_sql_name(memory,q.input,q.length==SqlRegisterUtf16,1024);
    if(q.length==SqlOverload)return q.index>=-2?sqlite3_overload_function(db.handle,name.c_str(),q.index):SQLITE_MISUSE;
    if(!q.extra || !db.hook_entry)return SQLITE_MISUSE;
    std::array<std::uint8_t,sizeof(SqlFunctionDef)> bytes;
    memory.read(GuestAddress{q.extra},bytes);
    const auto def=std::bit_cast<SqlFunctionDef>(bytes);
    auto f=std::make_unique<SqlUserFunction>(SqlUserFunction{owner,q.db,db.hook_entry,def});
    q.present=1; // v2 與 window 入口在安裝失敗時也會接管並解構 pApp。
    if(q.length==SqlRegisterWindow)return sqlite3_create_window_function(db.handle,name.c_str(),q.index,
        static_cast<int>(q.flags),f.release(),def.step?sql_step:nullptr,def.final?sql_final:nullptr,
        def.value?sql_value:nullptr,def.inverse?sql_inverse:nullptr,sql_destroy_function);
    return sqlite3_create_function_v2(db.handle,name.c_str(),q.index,static_cast<int>(q.flags),
        f.release(),def.scalar?sql_scalar:nullptr,def.step?sql_step:nullptr,def.final?sql_final:nullptr,sql_destroy_function);
}

// SQLite 接管資料時保留客體解構函式。資料緊接著表頭，宿主配置也計入 SQLite 的 heap 限額。
void sql_destroy_bytes(void* data){
    auto* header=static_cast<SqlGuestRelease*>(data)-1;
    const auto release=*header;
    sqlite3_free(header);
    release.run();
}
int sql_result_bytes(SqlFunctionEvent& event,GuestMemory& memory,SqlDbRequest& q,const SqlGuestRelease& release){
    auto* ctx=event.context;
    const bool blob=q.flags==SqlResultBlob;
    const bool error=q.flags==SqlResultError || q.flags==SqlResultError16;
    unsigned char enc=static_cast<unsigned char>(q.index);
    if(!blob && !error && enc!=SQLITE_UTF8 && enc!=SQLITE_UTF8_ZT && enc!=SQLITE_UTF16 &&
       enc!=SQLITE_UTF16LE && enc!=SQLITE_UTF16BE){
        sqlite3_result_error_code(ctx,SQLITE_MISUSE);return SQLITE_MISUSE;
    }
    if(!q.input){
        if(error){
            if(q.flags==SqlResultError16)sqlite3_result_error16(ctx,nullptr,0);
            else sqlite3_result_error(ctx,nullptr,0);
        }else sqlite3_result_null(ctx);
        return SQLITE_OK;
    }
    const auto limit=static_cast<unsigned>(sqlite3_limit(sqlite3_context_db_handle(ctx),SQLITE_LIMIT_LENGTH,-1));
    const unsigned unit=blob || enc==SQLITE_UTF8 || enc==SQLITE_UTF8_ZT?1U:2U;
    auto length=q.value;
    if(q.length<0){
        if(blob){sqlite3_result_error_code(ctx,SQLITE_MISUSE);return SQLITE_MISUSE;}
        length=crt_bounded_length(memory,q.input,(static_cast<std::uint64_t>(limit)+unit)/unit,unit)*unit;
    }
    if(unit==2)length&=~UINT64_C(1);
    if(length>limit){sqlite3_result_error_toobig(ctx);return SQLITE_TOOBIG;}
    auto* raw=sqlite3_malloc64(sizeof(SqlGuestRelease)+length+2);
    if(!raw){sqlite3_result_error_nomem(ctx);return SQLITE_NOMEM;}
    std::unique_ptr<void,decltype(&sqlite3_free)> owner(raw,&sqlite3_free);
    auto* header=new(raw) SqlGuestRelease(release);
    auto* data=reinterpret_cast<std::uint8_t*>(header+1);
    if(length)memory.read(GuestAddress{q.input},{data,static_cast<std::size_t>(length)});
    data[length]=0;data[length+1]=0;
    if(error){
        if(q.flags==SqlResultError16)sqlite3_result_error16(ctx,data,static_cast<int>(length));
        else sqlite3_result_error(ctx,reinterpret_cast<const char*>(data),static_cast<int>(length));
    }else{
        (void)owner.release();
        q.present=1;
        if(blob)sqlite3_result_blob64(ctx,data,length,sql_destroy_bytes);
        else sqlite3_result_text64(ctx,reinterpret_cast<const char*>(data),length,sql_destroy_bytes,enc);
    }
    return SQLITE_OK;
}

struct OwnedSqlResultPointer : GuestSqlPointer {SqlGuestRelease release;};
void sql_destroy_pointer(void* data){
    std::unique_ptr<OwnedSqlResultPointer> p(static_cast<OwnedSqlResultPointer*>(static_cast<GuestSqlPointer*>(data)));
    p->release.run();
}
// 負索引有機會與 SQLite 內建擴充共用。只允許解回本服務安裝的客體資料。
std::mutex sql_aux_mutex;
std::map<const void*,SqlGuestRelease> sql_aux_values;
void sql_destroy_aux(void* data){
    decltype(sql_aux_values)::node_type node;
    {std::lock_guard lock(sql_aux_mutex);node=sql_aux_values.extract(data);}
    if(!node.empty())node.mapped().run();
    sqlite3_free(data);
}
int sql_set_aux(sqlite3_context* ctx,SqlDbRequest& q,const SqlGuestRelease& release){
    if(!q.input && !q.extra){sqlite3_set_auxdata(ctx,q.index,nullptr,nullptr);return SQLITE_OK;}
    std::unique_ptr<void,decltype(&sqlite3_free)> token(sqlite3_malloc(1),&sqlite3_free);
    if(!token)return SQLITE_NOMEM;
    {std::lock_guard lock(sql_aux_mutex);sql_aux_values.emplace(token.get(),release);}
    q.present=1;
    sqlite3_set_auxdata(ctx,q.index,token.release(),sql_destroy_aux);
    return SQLITE_OK;
}
}

int SqliteServices::function_context(GuestMemory& memory,SqlDbRequest& q){
    auto* event=SqlFunctionEvent::find(this,q.db,q.stmt);
    if(!event || !event->context)return SQLITE_MISUSE;
    auto* ctx=event->context;
    const auto& f=*static_cast<SqlUserFunction*>(sqlite3_user_data(ctx));
    const SqlGuestRelease release{this,f.entry,q.extra,q.input};
    try{
        switch(q.flags){
        case SqlResultNull:sqlite3_result_null(ctx);break;
        case SqlResultInt:sqlite3_result_int(ctx,static_cast<int>(q.value));break;
        case SqlResultInt64:sqlite3_result_int64(ctx,static_cast<sqlite3_int64>(q.value));break;
        case SqlResultDouble:sqlite3_result_double(ctx,std::bit_cast<double>(q.value));break;
        case SqlResultZero:sqlite3_result_zeroblob(ctx,static_cast<int>(q.value));break;
        case SqlResultZero64:return sqlite3_result_zeroblob64(ctx,q.value);
        case SqlResultSubtype:sqlite3_result_subtype(ctx,static_cast<unsigned>(q.value));break;
        case SqlResultErrorCode:sqlite3_result_error_code(ctx,static_cast<int>(q.value));break;
        case SqlResultNoMem:sqlite3_result_error_nomem(ctx);break;
        case SqlResultTooBig:sqlite3_result_error_toobig(ctx);break;
        case SqlResultBlob:case SqlResultText:case SqlResultError:case SqlResultError16:
            return sql_result_bytes(*event,memory,q,release);
        case SqlResultValue:{
            const auto ref=read_sql_value_ref(memory,q.input);
            return with_value(ref,nullptr,[&](sqlite3_value* v){sqlite3_result_value(ctx,v);return SQLITE_OK;});
        }
        case SqlResultPointer:{
            auto p=std::make_unique<OwnedSqlResultPointer>(OwnedSqlResultPointer{
                {q.input,guest_string(memory,q.value),q.value!=0},release});
            q.present=1;
            sqlite3_result_pointer(ctx,static_cast<GuestSqlPointer*>(p.release()),guest_pointer_type,sql_destroy_pointer);
            break;
        }
        case SqlAggregateCount:
            if(!f.def.final)return SQLITE_MISUSE;
            q.value=static_cast<unsigned>(sqlite3_aggregate_count(ctx));break;
        case SqlAggregateMemory:case SqlAggregatePublish:{
            if(!f.def.final)return SQLITE_MISUSE;
            auto* slot=static_cast<std::uint64_t*>(sqlite3_aggregate_context(ctx,q.index>0?sizeof(std::uint64_t):0));
            q.present=slot!=nullptr;
            if(slot && q.flags==SqlAggregatePublish && !*slot)*slot=q.value;
            q.value=slot?*slot:0;break;
        }
        case SqlSetAux:return sql_set_aux(ctx,q,release);
        case SqlGetAux:{
            void* p=sqlite3_get_auxdata(ctx,q.index);
            std::lock_guard lock(sql_aux_mutex);
            auto it=sql_aux_values.find(p);
            q.value=it!=sql_aux_values.end() && it->second.owner==this?it->second.argument:0;
            break;
        }
        default:return SQLITE_MISUSE;
        }
    }catch(const std::bad_alloc&){
        if(q.flags!=SqlSetAux)sqlite3_result_error_nomem(ctx);
        return SQLITE_NOMEM;
    }
    return SQLITE_OK;
}
