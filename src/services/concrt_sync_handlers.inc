if(const auto* entry=concrt_queue::vector_operation(name)){
    if(entry->native.empty()){
        const auto reason=call(x86_?0U:1U);
        if(reason>2)return finish(0);
        throw_concrt_vector_exception(state,memory,service,static_cast<unsigned>(reason));
    }else{
        const auto base=callback_return_.value+concrt_queue::image_offset;
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(name))};
    }
    return std::nullopt;
}
// _Concurrent_queue_base_v4 的佇列操作由客體常式映像承接（guest_concrt_queue.c），匯入直接綁定到映像；
// 宿主只提供 _Internal_throw_exception：MSVC 行為是拋出 std::bad_alloc（衍生類別配置分頁失敗時呼叫）。
if (service.family == "concrt140.dll" && name.find("@_Concurrent_queue_base_v4@") != name.npos) {
    if (!name.starts_with("?_Internal_throw_exception@")) throw HostCallFault("Concrt 佇列常式映像未映射");
    throw_msvc_exception(state, memory, service, MsvcExceptionKind::BadAlloc);
    return std::nullopt;
}
// Concrt 物件保留 v14 的儲存區大小；私有欄位採共用 SRW／CV 字組，沒有第二套等待佇列。
// 只處理 critical_section（含 scoped_lock）與 _Condition_variable；其他 Concrt 鎖在 concrt_lock_handlers.inc。
if (service.family == "concrt140.dll" && (name.find("critical_section@Concurrency@@") != name.npos || name.find("_Condition_variable@details@Concurrency@@") != name.npos)) {
    const auto self = x86_ ? state.reg(Gpr::Rcx) & UINT32_MAX : call(0);
    const auto argument = [&](unsigned index) { return call(index + (x86_ ? 0U : 1U)); };
    // 建構／解構子的名稱以 ??0_／??1_ 開頭，前面沒有 @；以類別限定名稱判斷。
    const bool condition = name.find("_Condition_variable@details@Concurrency@@") != name.npos;
    const bool scoped = name.find("scoped_lock@") != name.npos;
    const bool constructor = name.starts_with("??0"), destructor = name.starts_with("??1");
    const auto size = condition ? (x86_ ? 36U : 64U) : scoped ? (x86_ ? 28U : 48U) : (x86_ ? 32U : 56U);
    memory.check(GuestAddress{self}, size, Access::Write);
    op.arguments[0] = self; // 將 thiscall 與 x64 呼叫正規化，供跨排程的 NativeOperation 續接使用。
    const auto has_waiters = [&](std::uint64_t address, bool cv) {
        return std::any_of(threads_.items.begin(), threads_.items.end(), [&](const auto& item) {
            const auto& thread = item.second; const auto& wait = thread.wait;
            if (thread.status != ThreadStatus::Waiting) return false;
            if (cv) return wait.kind == ThreadWaitKind::Condition && wait.handles[0] == address;
            return (wait.kind == ThreadWaitKind::Slim && wait.handles[0] == address + unit) ||
                (wait.kind == ThreadWaitKind::Condition && !wait.critical && wait.handles[1] == address + unit);
        });
    };
    if (!scoped && (constructor || destructor)) {
        if (has_waiters(self, condition)) throw HostCallFault("不可重設或銷毀等待中的 Concrt 同步物件");
        if (destructor && !condition && (memory.load(GuestAddress{self}, bits) ||
            (memory.load(GuestAddress{self + unit}, bits) & ~UINT64_C(2))))
            throw HostCallFault("不可銷毀持有中的 Concrt critical_section");
        memory.write(GuestAddress{self}, std::vector<std::uint8_t>(size));
        return finish(constructor ? self : 0);
    }
    if (condition) {
        if (name.starts_with("?notify_"))
            return start("kernel32.dll", name.starts_with("?notify_one@") ? "WakeConditionVariable" : "WakeAllConditionVariable", {self});
        const auto section = argument(0);
        memory.check(GuestAddress{section}, x86_ ? 32U : 56U, Access::Write);
        if (memory.load(GuestAddress{section}, bits) != threads_.current)
            throw HostCallFault("Concrt 條件變數等待需要目前 context 持有鎖");
        op.arguments[1] = section;
        const auto timeout = name.starts_with("?wait_for@") ? static_cast<std::uint32_t>(argument(1)) : UINT32_MAX;
        memory.store(GuestAddress{section}, bits, 0);
        // Win32 共用服務原子地釋放 SRW 並登記等待；通知／逾時後都先重新取得鎖才完成續接。
        return start("kernel32.dll", "SleepConditionVariableSRW", {self, section + unit, timeout, 0});
    }
    const auto section = scoped ? (constructor ? argument(0) : memory.load(GuestAddress{self}, bits)) : self;
    memory.check(GuestAddress{section}, x86_ ? 32U : 56U, Access::Write);
    const auto owner = memory.load(GuestAddress{section}, bits);
    if (name.starts_with("?native_handle@")) return finish(section);
    if ((scoped && destructor) || name.starts_with("?unlock@")) {
        if (owner != threads_.current) throw HostCallFault("目前 context 未持有 Concrt critical_section");
        memory.store(GuestAddress{section}, bits, 0);
        return start("kernel32.dll", "ReleaseSRWLockExclusive", {section + unit});
    }
    if (owner == threads_.current) {
        if (name.starts_with("?try_lock@")) return finish(0);
        throw_msvc_exception(state, memory, service, MsvcExceptionKind::ImproperLock);
        return std::nullopt;
    }
    if (scoped) {
        memory.write(GuestAddress{self}, std::vector<std::uint8_t>(size));
        memory.store(GuestAddress{self}, bits, section); op.arguments[1] = section;
    }
    if (name.starts_with("?try_lock_for@"))
        return start("internal-sync", "TryAcquireSRWLockExclusiveFor", {section + unit, static_cast<std::uint32_t>(argument(0))});
    return start("kernel32.dll", name.starts_with("?try_lock@") ? "TryAcquireSRWLockExclusive" : "AcquireSRWLockExclusive", {section + unit});
}
