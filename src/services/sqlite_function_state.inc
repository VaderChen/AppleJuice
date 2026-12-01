namespace {
// 只有目前呼叫中的客體函式能使用其 context 與 argv。重新進入 SQL 會暫時壓入另一個作用域。
struct SqlFunctionEvent {
    static thread_local SqlFunctionEvent* active;
    static std::atomic<std::uint64_t> next;
    SqlFunctionEvent* previous;
    SqliteServices* owner;
    std::uint64_t db,token;
    sqlite3_context* context;
    int count;
    sqlite3_value** arguments;

    SqlFunctionEvent(SqliteServices* service,std::uint64_t key,sqlite3_context* ctx,int n,sqlite3_value** args)
        :previous(active),owner(service),db(key),token(next.fetch_add(1,std::memory_order_relaxed)),
         context(ctx),count(n),arguments(args){active=this;}
    ~SqlFunctionEvent(){active=previous;}
    static SqlFunctionEvent* find(const SqliteServices* owner,std::uint64_t db,std::uint64_t token){
        for(auto* event=active;event;event=event->previous)
            if(event->owner==owner && event->db==db && event->token==token)return event;
        return nullptr;
    }
};
thread_local SqlFunctionEvent* SqlFunctionEvent::active{};
std::atomic<std::uint64_t> SqlFunctionEvent::next{1};
}
