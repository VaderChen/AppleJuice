#pragma once
#include "sqlite_database_call.h"
#include "sqlite_value_call.h"
#include "sqlite_guest_vfs.hpp"
#include "x64arm/memory.hpp"
#include <map>
#include <memory>
#include <mutex>

namespace x64arm {
struct SqliteServices {
    struct Connection;
    int invoke(GuestMemory&,SqlDbRequest&,const sqlite_guest::FileContext&);
private:
    struct OwnedValue;
    struct Backup;
    template<class Read> int with_value(const SqlValueRef&,Connection*,Read&&);
    int value_call(GuestMemory&,SqlDbRequest&);
    int function_context(GuestMemory&,SqlDbRequest&);
    int bind_sql_value(GuestMemory&,SqlDbRequest&,Connection&);
    int close_connection(std::uint64_t,Connection&,bool);
    bool finish_deferred(std::uint64_t,Connection&);
    int blob_call(GuestMemory&,SqlDbRequest&,Connection&);
    int backup_call(GuestMemory&,SqlDbRequest&,const std::shared_ptr<Connection>&);
    std::mutex mutex_;
    std::map<std::uint64_t,std::shared_ptr<Connection>> dbs_;
    std::map<std::uint64_t,std::shared_ptr<OwnedValue>> values_;
    std::map<std::uint64_t,std::shared_ptr<Backup>> backups_;
};
}
