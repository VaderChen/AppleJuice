// 虛擬主控台（ConPTY：CreatePseudoConsole／ResizePseudoConsole／ClosePseudoConsole，由 windows_console.cpp 引入）。
// Windows 由 conhost 把用戶端程序的主控台輸出轉成 VT 序列寫入 hOutput、把 hInput 的 VT 輸入轉成主控台輸入。本實作以宿主 pty 承接：
// 用戶端程序（CreateProcess 帶 PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE）的標準串流接到 pty 從端，沿用既有的原生終端主控台
// （輸出本來就是 VT 序列，輸入解析、主控台模式與視窗大小事件都已實作）；兩條宿主轉接執行緒把 hInput 管道的資料寫進 pty 主端、
// 把主端輸出寫進 hOutput 管道，以共用喚醒物件等待管道，不輪詢客體。
// - HPCON 是客體堆積上的小區塊位址（與 Windows 相同是可讀的指標，UpdateProcThreadAttribute 會讀取 lpValue）。
// - hInput／hOutput 限管道（匿名或具名）；Windows 也只支援同步資料流，此處另不接受一般檔案（E_INVALIDARG）。
//   與 conhost 複製 handle 相同另開自己的管道端點（NamedPipe::inherit：獨立的鎖描述元與擁有者參考），呼叫端可在建立後關閉
//   自己的 handle；轉接執行緒不與客體服務共用同一個管道物件（管道鎖以 flock 實作，同一個描述元在程序內不互斥）。
// - 同一個 HPCON 的用戶端連到同一個主控台：共用一個虛擬主控台身分（最高位元為 1，不會與程序出生識別相同），
//   GetConsoleProcessList、Ctrl+C 分送與關閉時的結束範圍都以它為準。用戶端各自是新程序群組的根（後代沿用），真實終端機的
//   Ctrl+C 不會送到虛擬主控台的程序。
// - ResizePseudoConsole 以 TIOCSWINSZ 改變 pty 大小，用戶端的主控台在下一次讀取輸入時回報 WINDOW_BUFFER_SIZE_EVENT。
// - 具名管道的伺服器端可以在用戶端連上之前交給 CreatePseudoConsole（例如先建立 conin／conout 再連線）：
//   ERROR_PIPE_NOT_CONNECTED 視同尚無資料而等待，不結束轉接；輸出等待期間資料留在 pty，用戶端寫滿後自然阻塞。
// - 輸入的中斷字元（pty 啟用 ISIG 時的 VINTR，即 Ctrl+C，對應 ENABLE_PROCESSED_INPUT）由 pty 吸收（NOFLSH、不回顯），宿主程序的
//   排程點送 SIGINT 給每個仍連在此主控台的程序；它們不在真實終端機的前景程序群組，引擎把它轉成 CTRL_C_EVENT 分送給同一主控台的
//   全部程序（service_console_interrupt），以來源程序與來源時間去重，每個成員只收到一次。
// - ClosePseudoConsole 停止轉接、關閉 pty（hOutput 的讀取端讀完後得到 ERROR_BROKEN_PIPE），並以
//   TerminateProcess(STATUS_CONTROL_C_EXIT) 結束仍連在此主控台上的全部程序（直接用戶端與沿用其主控台的後代，不論直接用戶端是否
//   已結束；Windows 關閉 conhost 時連接的用戶端也一併結束）。
// - 旗標（PSEUDOCONSOLE_INHERIT_CURSOR 等）接受但不改變行為：pty 一律從原點開始，不向終端查詢游標位置。
struct PseudoConsole {
    struct Client {std::uint32_t pid{};std::function<bool()> alive;};
    std::uint64_t identity{};
    std::atomic<bool> orphan_interrupt{false}; // 待轉送的 Ctrl+C，由宿主排程點送給每個仍連在此主控台的程序。
    int master{-1},slave{-1};
    std::shared_ptr<NamedPipe> input,output;
    std::shared_ptr<SharedWake> wake;
    std::atomic<bool> stop{false};
    std::thread reader,writer;
    std::mutex lock;
    std::vector<Client> clients;
    ~PseudoConsole(){shutdown();}
    void shutdown(){
        stop.store(true,std::memory_order_release);if(wake)wake->notify();
        if(reader.joinable())reader.join();
        if(writer.joinable())writer.join();
#if !defined(_WIN32)
        if(master>=0){::close(master);master=-1;}
        if(slave>=0){::close(slave);slave=-1;}
#endif
    }
    std::vector<std::uint32_t> live_clients(){
        std::lock_guard guard(lock);std::vector<std::uint32_t> result;
        for(const auto& client:clients)if(client.alive && client.alive())result.push_back(client.pid);
        return result;
    }
};
namespace {
// 有虛擬主控台待轉送 Ctrl+C 時遞增；排程點先看這個計數，平常不走訪虛擬主控台表。
std::atomic<std::uint32_t> pseudo_console_orphan_interrupts{0};
#if !defined(_WIN32)
// 等待共用喚醒物件；宿主不支援時退回短暫休眠（只在轉接執行緒，不影響客體排程）。
void pseudo_console_wait(PseudoConsole& console,std::uint64_t expected){
    if(!console.wake || !console.wake->wait_for(expected,100'000'000))std::this_thread::sleep_for(std::chrono::milliseconds(10));
}
// hInput → pty 主端。輸入管道的寫入端全部關閉（或其他錯誤）時停止轉接輸入，輸出轉接照常進行。
void pseudo_console_input(PseudoConsole& console){
    std::array<std::uint8_t,4096> bytes{};
    while(!console.stop.load(std::memory_order_acquire)){
        const auto expected=console.wake?console.wake->snapshot():0;
        const auto got=console.input->read(bytes,false);
        if(got.bytes){
            termios mode{};const bool signals=!::tcgetattr(console.slave,&mode) && (mode.c_lflag&ISIG);
            // Ctrl+C（用戶端開著 ENABLE_PROCESSED_INPUT）：由宿主程序的排程點送 SIGINT 給每個仍連在此主控台的程序，它們再分送給同主控台的
            // 其他成員（直接用戶端已結束或 FreeConsole 時仍送得到後代）。字元照常寫進 pty，由線路規則丟棄（NOFLSH，不清除佇列、不回顯）。
            if(signals && std::find(bytes.begin(),bytes.begin()+got.bytes,mode.c_cc[VINTR])!=bytes.begin()+got.bytes){
                console.orphan_interrupt.store(true,std::memory_order_release);
                pseudo_console_orphan_interrupts.fetch_add(1,std::memory_order_release);if(console.wake)console.wake->notify();
            }
            for(std::size_t at=0;at<got.bytes && !console.stop.load(std::memory_order_acquire);){
                const auto count=::write(console.master,bytes.data()+at,got.bytes-at);
                if(count>0){at+=static_cast<std::size_t>(count);continue;}
                if(count<0 && errno==EINTR)continue;
                if(count<0 && errno==EAGAIN){pollfd ready{console.master,POLLOUT,0};(void)::poll(&ready,1,100);continue;}
                return;
            }
            continue;
        }
        if(got.error && got.error!=234 && !(got.error==233 && console.input->server()))return;
        pseudo_console_wait(console,expected);
    }
}
// pty 主端 → hOutput。輸出管道的讀取端關閉時停止。
void pseudo_console_output(PseudoConsole& console){
    std::array<std::uint8_t,4096> bytes{};
    while(!console.stop.load(std::memory_order_acquire)){
        pollfd ready{console.master,POLLIN,0};const auto state=::poll(&ready,1,100);
        if(state<0 && errno!=EINTR)return;
        if(state<=0)continue;
        const auto count=::read(console.master,bytes.data(),bytes.size());
        if(count<0){if(errno==EINTR || errno==EAGAIN)continue;return;}
        if(!count)return;
        std::span<const std::uint8_t> pending(bytes.data(),static_cast<std::size_t>(count));
        while(!pending.empty() && !console.stop.load(std::memory_order_acquire)){
            const auto expected=console.wake?console.wake->snapshot():0;
            const auto put=console.output->write(pending,true);
            if(put.error==233 && console.output->server()){pseudo_console_wait(console,expected);continue;}
            if(put.error)return;
            if(put.bytes){pending=pending.subspan(std::min<std::size_t>(put.bytes,pending.size()));continue;}
            pseudo_console_wait(console,expected);
        }
    }
}
#endif
}
std::uint64_t WindowsServices::pseudo_console_identity(std::uint64_t handle) const {
    const auto found=pseudo_consoles_.find(handle);return found==pseudo_consoles_.end()?0:found->second->identity;
}
int WindowsServices::pseudo_console_terminal(std::uint64_t handle) const {
    const auto found=pseudo_consoles_.find(handle);
    return found==pseudo_consoles_.end() || found->second->stop.load()?-1:found->second->slave;
}
void WindowsServices::attach_pseudo_console_client(std::uint64_t handle,std::uint32_t pid,std::function<bool()> alive){
    const auto found=pseudo_consoles_.find(handle);if(found==pseudo_consoles_.end())return;
    auto& console=*found->second;std::lock_guard guard(console.lock);
    std::erase_if(console.clients,[](const auto& client){return !client.alive || !client.alive();});
    console.clients.push_back({pid,std::move(alive)});
}
std::optional<std::uint32_t> WindowsServices::invoke_pseudo_console(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    constexpr std::uint32_t invalid_argument=0x80070057U,invalid_handle=0x80070006U,out_of_memory=0x8007000EU;
    const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto coordinate=[&](unsigned index,winsize& size){
        const auto packed=static_cast<std::uint32_t>(arg(index));
        const auto columns=static_cast<std::int16_t>(packed&0xffffU),rows=static_cast<std::int16_t>(packed>>16);
        if(columns<=0 || rows<=0)return false;
        size={static_cast<unsigned short>(rows),static_cast<unsigned short>(columns),0,0};return true;
    };
#if !defined(_WIN32)
    if(name=="CreatePseudoConsole"){
        // (COORD size, HANDLE hInput, HANDLE hOutput, DWORD dwFlags, HPCON* phPC)
        winsize size{};if(!coordinate(0,size) || !arg(4))return finish(invalid_argument);
        // 另開同一管道端點的獨立物件（inherit 接管複製的描述元，失敗時由物件解構關閉）。
        const auto pipe=[&](std::uint64_t handle)->std::shared_ptr<NamedPipe>{
            const auto file=files_.find(handle);if(file==files_.end() || !file->second.pipe)return nullptr;
            const auto& shared=file->second.pipe;const int copy=::fcntl(shared->descriptor(),F_DUPFD_CLOEXEC,0);if(copy<0)return nullptr;
            auto opened=NamedPipe::inherit(mapping_session(),copy,shared->identity(),shared->server());
            return opened.error?nullptr:std::move(opened.pipe);};
        if(files_.find(arg(1))==files_.end() || files_.find(arg(2))==files_.end())return finish(invalid_handle);
        auto input=pipe(arg(1)),output=pipe(arg(2));if(!input || !output)return finish(invalid_argument);
        memory.check(GuestAddress{arg(4)},x86_?4:8,Access::Write);
        auto console=std::make_shared<PseudoConsole>();console->input=std::move(input);console->output=std::move(output);
        console->wake=SharedWake::open(mapping_session());
        console->identity=(UINT64_C(1)<<63)|(std::uint64_t{process_id()}<<24)|(++pseudo_console_sequence_&0xffffffU);
        console->master=::posix_openpt(O_RDWR|O_NOCTTY);
        if(console->master<0)return finish(0x80070000U|(errno==ENOMEM?8U:4U)); // ERROR_NOT_ENOUGH_MEMORY／ERROR_TOO_MANY_OPEN_FILES
        (void)::fcntl(console->master,F_SETFD,FD_CLOEXEC);
        std::array<char,128> path{};
        if(::grantpt(console->master) || ::unlockpt(console->master) || ::ptsname_r(console->master,path.data(),path.size()))return finish(0x80070000U|31U);
        console->slave=::open(path.data(),O_RDWR|O_NOCTTY|O_CLOEXEC);
        if(console->slave<0)return finish(0x80070000U|31U); // ERROR_GEN_FAILURE
        {
            // Windows 在 ENABLE_PROCESSED_INPUT 下只特別處理 Ctrl+C（與 Ctrl+Break）；其他控制字元照常讀入。只保留 ISIG 的 VINTR，
            // 關閉 ^Z／^\／^Y 等送不出的訊號字元（pty 沒有前景群組會被線路規則吞掉）、^S／^Q 流量控制與 IEXTEN 的 ^O／^T／^V。
            // 用戶端引擎以這組設定作為原始模式。
            termios mode{};
            if(::tcgetattr(console->slave,&mode))return finish(0x80070000U|31U);
            // VINTR 不清除佇列（NOFLSH）、不回顯 ^C（ECHOCTL）；行輸入只保留退格（VERASE），^D／^U 照常讀入（Windows 以 ^Z＋Enter 表示檔尾）。
            mode.c_iflag&=~static_cast<tcflag_t>(IXON|IXOFF|IXANY|IMAXBEL);
            mode.c_lflag&=~static_cast<tcflag_t>(IEXTEN|ECHOCTL);mode.c_lflag|=NOFLSH;
            for(const auto index:{VQUIT,VSUSP,VDSUSP,VSTATUS,VDISCARD,VLNEXT,VREPRINT,VWERASE,VSTART,VSTOP,VEOF,VKILL,VEOL,VEOL2})mode.c_cc[index]=_POSIX_VDISABLE;
            if(::tcsetattr(console->slave,TCSANOW,&mode))return finish(0x80070000U|31U);
        }
        (void)::fcntl(console->master,F_SETFL,::fcntl(console->master,F_GETFL)|O_NONBLOCK);
        if(::ioctl(console->master,TIOCSWINSZ,&size))return finish(0x80070000U|31U);
        const auto block=allocate_heap(memory,x86_?12U:24U);if(!block)return finish(out_of_memory);
        memory.fill(GuestAddress{block},0,x86_?12U:24U);
        try{
            auto& active=*console;
            console->reader=std::thread([&active]{pseudo_console_input(active);});
            console->writer=std::thread([&active]{pseudo_console_output(active);});
        }catch(const std::system_error&){(void)free_heap(memory,block,state);return finish(out_of_memory);}
        pseudo_consoles_.insert_or_assign(block,std::move(console));
        memory.store(GuestAddress{arg(4)},x86_?32:64,block);
        return finish(0);
    }
    if(name=="ResizePseudoConsole"){
        // (HPCON hPC, COORD size)
        winsize size{};if(!coordinate(1,size))return finish(invalid_argument);
        const auto found=pseudo_consoles_.find(arg(0));if(found==pseudo_consoles_.end())return finish(invalid_handle);
        return finish(::ioctl(found->second->master,TIOCSWINSZ,&size)?0x80070000U|31U:0U);
    }
    if(name=="ClosePseudoConsole"){
        // (HPCON hPC)：沒有回傳值；未知的 HPCON 不做事。
        const auto found=pseudo_consoles_.find(arg(0));if(found==pseudo_consoles_.end())return finish(0);
        auto console=std::move(found->second);pseudo_consoles_.erase(found);
        console->shutdown();const auto clients=console_attached_processes(console->identity);
        (void)free_heap(memory,arg(0),state);
        if(clients.empty())return finish(0);
        const auto open=resolve("kernel32.dll","OpenProcess").value,terminate=resolve("kernel32.dll","TerminateProcess").value,
            close=resolve("kernel32.dll","CloseHandle").value;
        return nested_continuation(state,memory,"ClosePseudoConsole",[service,open,terminate,close,clients](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const auto descriptor=service;
            for(const auto pid:clients){
                const auto handle=co_await service_callback::call_value(open,{1,0,pid}); // PROCESS_TERMINATE
                if(!handle)continue;
                (void)co_await service_callback::call_value(terminate,{handle,0xc000013aU});
                (void)co_await service_callback::call_value(close,{handle});
            }
            const WindowsCall call(s,m,descriptor);call.return_to(s,0);co_return std::optional<std::uint32_t>{};});
    }
#else
    (void)coordinate;(void)invalid_handle;(void)out_of_memory;
    if(name=="CreatePseudoConsole" || name=="ResizePseudoConsole")return finish(0x80004001U); // E_NOTIMPL
    if(name=="ClosePseudoConsole")return finish(0);
#endif
    return finish(invalid_argument);
}
