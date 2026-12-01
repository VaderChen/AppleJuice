struct SqliteServices::Backup {
    sqlite3_backup* handle{};
    std::shared_ptr<Connection> destination,source;
    std::uint64_t destination_key{},source_key{};
    ~Backup(){
        if(!handle)return;
        const auto& db=*destination;
        const sqlite_guest::FileContext env{db.files,db.cwd,db.temp,db.data,db.filetime};
        sqlite_guest::FileScope scope(env);
        sqlite3_backup_finish(handle);
    }
};

int SqliteServices::close_connection(std::uint64_t key,Connection& db,bool deferred){
    std::unique_lock life(db.lifetime);
    const int rc=deferred?sqlite3_close_v2(db.handle):sqlite3_close(db.handle);
    if(rc==SQLITE_OK){
        std::lock_guard lock(mutex_);
        db.handle=nullptr;
        dbs_.erase(key);
    }
    return rc;
}
bool SqliteServices::finish_deferred(std::uint64_t key,Connection& db){
    return db.zombie && !db.has_resources() && close_connection(key,db,true)==SQLITE_OK;
}
int SqliteServices::blob_call(GuestMemory& memory,SqlDbRequest& q,Connection& db){
    if(q.op==SqlBlobOpen){
        if(db.zombie || !q.stmt || db.blobs.contains(q.stmt) || !q.extra || !q.output)return SQLITE_MISUSE;
        const auto database=guest_string(memory,q.input),table=guest_string(memory,q.extra),column=guest_string(memory,q.output);
        sqlite3_blob* opened{};
        const int rc=sqlite3_blob_open(db.handle,q.input?database.c_str():nullptr,table.c_str(),column.c_str(),
            static_cast<sqlite3_int64>(q.value),q.flags!=0,&opened);
        std::unique_ptr<sqlite3_blob,decltype(&sqlite3_blob_close)> blob(opened,&sqlite3_blob_close);
        if(rc!=SQLITE_OK)return rc;
        db.blobs.emplace(q.stmt,opened);
        (void)blob.release();q.present=1;
        return SQLITE_OK;
    }
    auto it=db.blobs.find(q.stmt);
    if(it==db.blobs.end())return SQLITE_MISUSE;
    sqlite3_blob* blob=it->second;
    switch(q.op){
    case SqlBlobBytes:q.value=static_cast<unsigned>(sqlite3_blob_bytes(blob));return SQLITE_OK;
    case SqlBlobReopen:return sqlite3_blob_reopen(blob,static_cast<sqlite3_int64>(q.value));
    case SqlBlobClose:{
        const int rc=sqlite3_blob_close(blob);
        db.blobs.erase(it);
        q.output=1;q.present=!finish_deferred(q.db,db);
        return rc;
    }
    case SqlBlobRead:case SqlBlobWrite:break;
    default:return SQLITE_MISUSE;
    }
    const bool write=q.op==SqlBlobWrite;
    const auto transfer=[&](void* buffer){
        return write?sqlite3_blob_write(blob,buffer,q.length,q.index):sqlite3_blob_read(blob,buffer,q.length,q.index);
    };
    std::uint8_t empty{};
    // 無效或空範圍交給原生 BLOB 驗證，保留連線錯誤與已過期 BLOB 的結果。
    if(q.length<=0 || q.index<0 || static_cast<std::int64_t>(q.index)+q.length>sqlite3_blob_bytes(blob))
        return transfer(&empty);
    const GuestAddress address{q.input};
    const auto size=static_cast<unsigned>(q.length);
    memory.check(address,size,write?Access::Read:Access::Write);
    std::vector<std::uint8_t> bytes(size);
    if(write)memory.read(address,bytes);
    const int rc=transfer(bytes.data());
    if(!write && rc==SQLITE_OK)memory.write(address,bytes);
    return rc;
}

int SqliteServices::backup_call(GuestMemory& memory,SqlDbRequest& q,const std::shared_ptr<Connection>& destination){
    std::shared_ptr<Backup> backup;
    if(q.op==SqlBackupInit){
        if(!q.stmt || !q.extra || !q.output)return SQLITE_MISUSE;
        backup=std::make_shared<Backup>();
        std::lock_guard lock(mutex_);
        auto it=dbs_.find(q.input);
        if(it==dbs_.end() || backups_.contains(q.stmt))return SQLITE_MISUSE;
        backup->destination=destination;backup->destination_key=q.db;
        backup->source=it->second;backup->source_key=q.input;
    }else{
        std::lock_guard lock(mutex_);
        auto it=backups_.find(q.stmt);
        if(it==backups_.end() || it->second->destination!=destination)return SQLITE_MISUSE;
        backup=it->second;
    }
    auto& source=*backup->source;
    const auto operate=[&]{
        if(q.op==SqlBackupInit){
            if(destination->zombie || source.zombie || !destination->handle || !source.handle)return SQLITE_MISUSE;
            const auto dest_name=guest_string(memory,q.extra),src_name=guest_string(memory,q.output);
            backup->handle=sqlite3_backup_init(destination->handle,dest_name.c_str(),source.handle,src_name.c_str());
            if(!backup->handle)return sqlite3_errcode(destination->handle);
            {
                std::lock_guard lock(mutex_);
                if(!backups_.emplace(q.stmt,backup).second)return SQLITE_MISUSE;
            }
            ++destination->active_backups;++source.active_backups;q.present=1;
            return SQLITE_OK;
        }
        if(!backup->handle)return SQLITE_MISUSE;
        switch(q.op){
        case SqlBackupStep:return sqlite3_backup_step(backup->handle,q.index);
        case SqlBackupRemaining:q.value=static_cast<unsigned>(sqlite3_backup_remaining(backup->handle));break;
        case SqlBackupPagecount:q.value=static_cast<unsigned>(sqlite3_backup_pagecount(backup->handle));break;
        case SqlBackupFinish:{
            const int rc=sqlite3_backup_finish(backup->handle);
            backup->handle=nullptr;
            {
                std::lock_guard lock(mutex_);
                backups_.erase(q.stmt);
            }
            --destination->active_backups;--source.active_backups;
            q.output=1;
            q.present=finish_deferred(backup->destination_key,*destination)?0U:1U;
            if(!finish_deferred(backup->source_key,source))q.present|=2U;
            return rc;
        }
        default:return SQLITE_MISUSE;
        }
        return SQLITE_OK;
    };
    if(destination.get()==&source){
        std::lock_guard lock(source.mutex);
        return operate();
    }
    std::scoped_lock locks(destination->mutex,source.mutex);
    return operate();
}
