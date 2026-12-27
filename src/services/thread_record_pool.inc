// 預先備妥的執行緒身分紀錄（由 windows_process.cpp 在 ProcessRecord 之後納入）。
// 建立執行緒時全部客體執行緒都停著，原本要同步取識別碼、開檔、寫入、建立索引連結與安全描述元，約二十次檔案系統呼叫。
// 改由宿主背景執行緒先做好接下來幾個編號的紀錄，建立時直接取用；尚未使用的紀錄標記 reserved，查找時視為不存在。
// 第一條次要執行緒建立後才啟動。沒有可用紀錄（建立太快、同一編號重試、備妥失敗）時由呼叫端照原流程同步建立。
// 已結束且沒有 handle 的執行緒，其紀錄也交由同一條背景執行緒刪除。
// X64ARM_THREAD_RECORD_POOL=0 停用（對照用）。
class ThreadRecordPool {
public:
    struct Entry {
        std::shared_ptr<ProcessRecord> record;
        std::vector<std::uint8_t> security;
    };
    ~ThreadRecordPool() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_all();
        if (worker_.joinable())
            worker_.join();
    }
    Entry take(std::uint32_t id) {
        std::unique_lock lock(mutex_);
        if (!worker_.joinable())
            return {};
        // 背景正在準備同一編號時等它完成，避免兩邊建立同一個檔案。
        changed_.wait(lock, [&] { return preparing_ != id; });
        next_ = std::max(next_, id + 1);
        const auto found = ready_.find(id);
        if (found == ready_.end())
            return {};
        auto entry = std::move(found->second);
        ready_.erase(found);
        return entry;
    }
    // 不再使用的紀錄交給背景執行緒解除映射與刪除檔案；沒有背景執行緒時直接釋放。
    void retire(std::shared_ptr<ProcessRecord> record) {
        {
            std::lock_guard lock(mutex_);
            if (!worker_.joinable())
                return;
            retired_.push_back(std::move(record));
        }
        changed_.notify_all();
    }
    // 編號 first 起的幾份紀錄可以開始準備；security 是最近一次使用的安全描述元。
    void refill(const std::string &session, std::uint32_t pid, std::uint32_t first,
                const std::vector<std::uint8_t> &security) {
        static const bool enabled = [] {
            const auto *value = std::getenv("X64ARM_THREAD_RECORD_POOL");
            return !value || std::string_view(value) != "0";
        }();
        if (!enabled || first > UINT32_MAX - depth)
            return;
        {
            std::lock_guard lock(mutex_);
            if (failed_)
                return;
            next_ = std::max(next_, first);
            wanted_ = std::max(wanted_, first + depth);
            if (security_ != security)
                security_ = security;
            if (!worker_.joinable()) {
                session_ = session;
                pid_ = pid;
                try {
                    worker_ = std::thread([this] { run(); });
                } catch (const std::system_error &) {
                    failed_ = true;
                }
            }
        }
        changed_.notify_all();
    }

private:
    static constexpr std::uint32_t depth = 4;
    void run() {
#if defined(__APPLE__)
        pthread_setname_np("x64arm.thread-records");
        // 建立執行緒的一方可能正在等這裡，不能落到背景等級。
        (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
        std::unique_lock lock(mutex_);
        for (;;) {
            changed_.wait(lock, [&] { return stopping_ || next_ < wanted_ || !retired_.empty(); });
            if (stopping_)
                return;
            if (next_ >= wanted_) {
                auto released = std::exchange(retired_, {});
                lock.unlock();
                released.clear();
                lock.lock();
                continue;
            }
            const auto id = next_++;
            preparing_ = id;
            auto security = security_;
            lock.unlock();
            auto entry = prepare(id, std::move(security));
            lock.lock();
            preparing_ = 0;
            if (entry.record)
                ready_.emplace(id, std::move(entry));
            else {
                failed_ = true;
                wanted_ = 0;
            }
            changed_.notify_all();
        }
    }
    Entry prepare(std::uint32_t id, std::vector<std::uint8_t> security) const {
        try {
            auto record = ProcessRecord::open(session_, pid_, true, id, ProcessRecord::allocate_thread_identifier(session_), true);
            if (!record || !record->reserved())
                return {};
            record->owner = true;
            {
                SharedEventLock lock(record->descriptor);
                set_shared_object_security(record->descriptor, security, true);
            }
            record->publish_identifier(session_);
            return {std::move(record), std::move(security)};
        } catch (const std::exception &) {
            return {};
        }
    }
    std::mutex mutex_;
    std::condition_variable changed_;
    std::thread worker_;
    std::map<std::uint32_t, Entry> ready_;
    std::vector<std::shared_ptr<ProcessRecord>> retired_;
    std::vector<std::uint8_t> security_;
    std::string session_;
    std::uint32_t pid_{}, next_{}, wanted_{}, preparing_{};
    bool stopping_{}, failed_{};
};
