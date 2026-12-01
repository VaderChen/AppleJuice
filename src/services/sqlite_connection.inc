namespace {
int sql_connection_status(sqlite3* db,SqlDbRequest& q){
    sqlite3_int64 current{},high{};
    const int rc=sqlite3_db_status64(db,q.index,&current,&high,q.flags!=0);
    if(rc==SQLITE_OK){
        q.value=static_cast<std::uint64_t>(current);
        q.extra=static_cast<std::uint64_t>(high);
    }
    return rc;
}

int sql_column_metadata(sqlite3* db,GuestMemory& memory,SqlDbRequest& q){
    const auto schema=guest_string(memory,q.input);
    const auto table=guest_string(memory,q.extra);
    const auto column=guest_string(memory,q.stmt);
    const char* type=nullptr;
    const char* collation=nullptr;
    int not_null{},primary{},increment{};
    const int rc=sqlite3_table_column_metadata(db,q.input?schema.c_str():nullptr,
        q.extra?table.c_str():nullptr,q.stmt?column.c_str():nullptr,
        (q.flags&1U)?&type:nullptr,(q.flags&2U)?&collation:nullptr,&not_null,&primary,&increment);
    if(rc!=SQLITE_OK)return rc;
    const auto first=type?std::strlen(type)+1:0;
    const auto second=collation?std::strlen(collation)+1:0;
    if(first>UINT32_MAX || second>UINT32_MAX-first)return SQLITE_TOOBIG;
    q.value=first | (static_cast<std::uint64_t>(second)<<32U);
    q.index=(not_null?1:0)|(primary?2:0)|(increment?4:0);
    if(q.output && first+second<=q.capacity){
        if(first)memory.write(GuestAddress{q.output},{reinterpret_cast<const std::uint8_t*>(type),first});
        if(second)memory.write(GuestAddress{q.output+first},{reinterpret_cast<const std::uint8_t*>(collation),second});
    }
    return SQLITE_OK;
}
}
