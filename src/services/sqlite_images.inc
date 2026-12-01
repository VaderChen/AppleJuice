namespace {
// 保留 SQLite memdb 的鎖、日誌與交易。串行化資料放在呼叫端的 Windows 位址，
// 每次頁面 I/O 都經當前客體記憶體檢查，跨呼叫只保存客體位址。
struct SqlGuestImage : sqlite3_io_methods {
    const sqlite3_io_methods* original{};
    SqliteServices* owner{};
    std::uint64_t entry{},allocator{},address{};
    sqlite3_int64 size{},capacity{},limit{};
    unsigned flags{};

    static SqlGuestImage& from(sqlite3_file* file){
        return *static_cast<SqlGuestImage*>(const_cast<sqlite3_io_methods*>(file->pMethods));
    }
    GuestMemory* memory() const noexcept {
        return active_sql_hooks && active_sql_hooks->service==owner ? active_sql_hooks->memory : nullptr;
    }
    std::uint64_t resize(std::uint64_t ptr,sqlite3_int64 bytes) const noexcept {
        if(!memory())return 0;
        return invoke_sql_guest(entry,{allocator,ptr,0,bytes,SqlImageResize,0,0,0},{},0);
    }
    static int close(sqlite3_file* file) noexcept {
        std::unique_ptr<SqlGuestImage> image(&from(file));
        file->pMethods=image->original;
        const int rc=file->pMethods->xClose(file);
        if((image->flags&SQLITE_DESERIALIZE_FREEONCLOSE) && image->address)
            image->resize(image->address,0);
        return rc;
    }
    static int read(sqlite3_file* file,void* output,int count,sqlite3_int64 offset) noexcept {
        const auto& image=from(file);
        auto* mem=image.memory();
        if(!mem || count<0 || offset<0)return SQLITE_IOERR_READ;
        auto bytes=std::span(static_cast<std::uint8_t*>(output),static_cast<std::size_t>(count));
        const auto available=static_cast<std::size_t>(std::clamp<sqlite3_int64>(image.size-offset,0,count));
        try{
            if(available)mem->read(GuestAddress{image.address+static_cast<std::uint64_t>(offset)},bytes.first(available));
        }catch(const MemoryFault&){return SQLITE_IOERR_READ;}
         catch(const std::bad_alloc&){return SQLITE_IOERR_NOMEM;}
        if(available==bytes.size())return SQLITE_OK;
        std::ranges::fill(bytes.subspan(available),0);
        return SQLITE_IOERR_SHORT_READ;
    }
    static int write(sqlite3_file* file,const void* input,int count,sqlite3_int64 offset) noexcept {
        auto& image=from(file);
        auto* mem=image.memory();
        if(!mem || count<0 || offset<0 || offset>INT64_MAX-count)return SQLITE_IOERR_WRITE;
        if(image.flags&SQLITE_DESERIALIZE_READONLY)return SQLITE_READONLY;
        const auto end=offset+count;
        if(end>image.capacity){
            if(!(image.flags&SQLITE_DESERIALIZE_RESIZEABLE) || end>image.limit)return SQLITE_FULL;
            const auto capacity=end+std::min(end,image.limit-end);
            const auto next=image.resize(image.address,capacity);
            if(!next)return SQLITE_IOERR_NOMEM;
            image.address=next;image.capacity=capacity;
        }
        try{
            if(offset>image.size)mem->fill(GuestAddress{image.address+static_cast<std::uint64_t>(image.size)},0,
                                            static_cast<std::size_t>(offset-image.size));
            mem->write(GuestAddress{image.address+static_cast<std::uint64_t>(offset)},
                       {static_cast<const std::uint8_t*>(input),static_cast<std::size_t>(count)});
        }catch(const MemoryFault&){return SQLITE_IOERR_WRITE;}
         catch(const std::bad_alloc&){return SQLITE_IOERR_NOMEM;}
        image.size=std::max(image.size,end);
        return SQLITE_OK;
    }
    static int truncate(sqlite3_file* file,sqlite3_int64 bytes) noexcept {
        auto& image=from(file);
        if(bytes<0 || bytes>image.size)return SQLITE_CORRUPT;
        image.size=bytes;
        return SQLITE_OK;
    }
    static int file_size(sqlite3_file* file,sqlite3_int64* bytes) noexcept {
        *bytes=from(file).size;
        return SQLITE_OK;
    }
    static int control(sqlite3_file* file,int op,void* argument) noexcept {
        auto& image=from(file);
        if(op==SQLITE_FCNTL_SIZE_LIMIT){
            auto& value=*static_cast<sqlite3_int64*>(argument);
            if(value>=0)image.limit=std::max(image.size,value);
            value=image.limit;
            return SQLITE_OK;
        }
        return image.original->xFileControl(file,op,argument);
    }
    // SQLite 可以在 xFetch 未提供映射時使用 xRead；宿主指標不跨越客體頁面或呼叫邊界。
    static int fetch(sqlite3_file*,sqlite3_int64,int,void** address) noexcept {*address=nullptr;return SQLITE_OK;}
    static int unfetch(sqlite3_file*,sqlite3_int64,void*) noexcept {return SQLITE_OK;}

    void install(sqlite3_file* file){
        original=file->pMethods;
        static_cast<sqlite3_io_methods&>(*this)=*original;
        sqlite3_int64 maximum=-1;
        original->xFileControl(file,SQLITE_FCNTL_SIZE_LIMIT,&maximum);
        limit=std::max(capacity,maximum);
        xClose=close;xRead=read;xWrite=write;xTruncate=truncate;xFileSize=file_size;xFileControl=control;
        xFetch=fetch;xUnfetch=unfetch;
        file->pMethods=this;
    }
};

sqlite3_file* sql_schema_file(sqlite3* db,const char* schema){
    sqlite3_file* file=nullptr;
    return sqlite3_file_control(db,schema,SQLITE_FCNTL_FILE_POINTER,&file)==SQLITE_OK?file:nullptr;
}
int sql_database_image(SqliteServices* owner,SqliteServices::Connection& db,GuestMemory& mem,SqlDbRequest& q){
    const auto name=guest_string(mem,q.input);
    const auto* schema=q.input?name.c_str():sqlite3_db_name(db.handle,0);
    if(q.op==SqlDeserialize){
        if(q.value>q.extra || q.extra>INT64_MAX || q.extra>UINT64_MAX-q.stmt || (!q.stmt && q.extra))return SQLITE_MISUSE;
        if(q.value)mem.check(GuestAddress{q.stmt},static_cast<std::size_t>(q.value),Access::Read);
        auto image=std::make_unique<SqlGuestImage>();
        image->owner=owner;image->entry=db.hook_entry;image->allocator=q.output;
        image->address=q.stmt;image->size=static_cast<sqlite3_int64>(q.value);
        image->capacity=static_cast<sqlite3_int64>(q.extra);image->flags=q.flags;
        // 原生重開程序負責檢查 schema、未結束的交易與備份，並關閉原先的檔案。
        const int rc=sqlite3_deserialize(db.handle,schema,nullptr,0,0,q.flags&SQLITE_DESERIALIZE_READONLY);
        if(rc!=SQLITE_OK)return rc;
        auto* file=sql_schema_file(db.handle,schema);
        if(!file || !file->pMethods)return SQLITE_ERROR;
        image->install(file);
        (void)image.release(); // 檔案的 xClose 接管。
        return SQLITE_OK;
    }

    q.output=0;q.value=UINT64_MAX;
    const auto* file=sql_schema_file(db.handle,schema);
    const bool guest=file && file->pMethods && file->pMethods->xClose==SqlGuestImage::close;
    const auto* image=guest?static_cast<const SqlGuestImage*>(file->pMethods):nullptr;
    sqlite3_int64 size=-1;
    unsigned char* native=nullptr;
    if(image)size=image->size;
    else native=sqlite3_serialize(db.handle,schema,&size,q.flags);
    q.value=static_cast<std::uint64_t>(size);
    if(q.flags&SQLITE_SERIALIZE_NOCOPY){
        if(image)q.output=image->address;
        return SQLITE_OK;
    }
    std::unique_ptr<unsigned char,decltype(&sqlite3_free)> copy(native,sqlite3_free);
    if((!guest && !native) || size<=0)return SQLITE_OK;
    const auto resize=[&](std::uint64_t ptr,sqlite3_int64 bytes){
        return invoke_sql_guest(db.hook_entry,{q.extra,ptr,q.db,bytes,SqlImageResize,0,0,0},{},0);
    };
    const auto dest=resize(0,size);
    if(!dest)return SQLITE_NOMEM;
    try{
        if(image)mem.move(GuestAddress{dest},GuestAddress{image->address},static_cast<std::size_t>(size));
        else mem.write(GuestAddress{dest},{native,static_cast<std::size_t>(size)});
    }catch(...){resize(dest,0);throw;}
    q.output=dest;
    return SQLITE_OK;
}
}
