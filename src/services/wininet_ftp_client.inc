// WinINet FTP／Gopher 宿主用戶端（由 windows_http.cpp 在 namespace x64arm 內引入）。
// - FTP：RFC 959 控制與資料連線。被動模式在 IPv4 用 PASV、IPv6 用 EPSV（RFC 2428）；主動模式用 PORT／EPRT，
//   收到 1xx 之後才接受伺服器的資料連線。一條控制連線同時只執行一個指令，所以每個 InternetConnect(FTP)
//   有一個宿主工作執行緒依序執行工作；客體端的阻塞呼叫各是一個 NativeHttp 任務，沿用 WinINet 的 Http 等待、
//   取消與 handle 關閉流程。find／file handle 存在期間 session 標成傳輸中；handle 關閉時排入收尾工作
//   （關閉資料連線並讀取 226 等最後回覆），之後的指令自然排在它後面。
// - Gopher：RFC 1436 選擇子請求與 Gopher+（"\t+" 檢視、"\t!" 屬性）。每次請求一條連線，讀到結束列或伺服器關閉。
// 逾時沿用 INTERNET_OPTION_CONNECT／SEND／RECEIVE_TIMEOUT（HttpInput::timeouts 的 1、2、3），0 或負值表示不限。
namespace internet_protocol {

constexpr std::uint32_t error_timeout=12002,error_extended=12003,error_name_not_resolved=12007,error_login_failure=12015,
    error_cannot_connect=12029,error_connection_aborted=12030,error_connection_reset=12031,error_transfer_in_progress=12110,
    error_gopher_protocol=12130,error_gopher_not_file=12131,error_gopher_data=12132,error_gopher_invalid_locator=12134,
    error_gopher_locator_type=12135,error_gopher_not_plus=12136,error_gopher_attribute_not_found=12137;
// 單一回應（目錄、檔案、屬性）上限；超過視為伺服器資料錯誤，避免無止境配置。
constexpr std::size_t response_limit=std::size_t{256}<<20;

struct Settings {
    std::string host;std::uint16_t port{};std::string user,password;bool passive{};
    std::array<std::int32_t,4> timeouts{0,60000,30000,30000};
    int connect_timeout()const{return timeouts[1]>0?timeouts[1]:-1;}
    int send_timeout()const{return timeouts[2]>0?timeouts[2]:-1;}
    int receive_timeout()const{return timeouts[3]>0?timeouts[3]:-1;}
};
struct Reply {int code{};std::string text;};
// 工作結果：error 為 Win32／WinINet 錯誤碼；reply 為最後一個伺服器回覆（InternetGetLastResponseInfo），code 為其狀態碼；
// data 為資料連線內容；number 為 SIZE／已傳輸量等數值。
struct Outcome {std::uint32_t error{};int code{};std::string reply;std::vector<std::uint8_t> data;std::uint64_t number{UINT64_MAX};};

// 可由其他執行緒 shutdown 的描述元；close 與 shutdown 由同一把鎖保護，避免關到已重用的 fd。
class Descriptor {
public:
    Descriptor()=default;
    explicit Descriptor(int fd):fd_(fd){}
    Descriptor(const Descriptor&)=delete;
    Descriptor& operator=(const Descriptor&)=delete;
    ~Descriptor(){reset();}
    int get()const{std::lock_guard lock(mutex_);return fd_;}
    void reset(int fd=-1){std::lock_guard lock(mutex_);if(fd_>=0)::close(fd_);fd_=fd;}
    int release(){std::lock_guard lock(mutex_);const auto fd=fd_;fd_=-1;return fd;}
    void shutdown()noexcept{std::lock_guard lock(mutex_);if(fd_>=0)::shutdown(fd_,SHUT_RDWR);}
    explicit operator bool()const{return get()>=0;}
private:
    mutable std::mutex mutex_;int fd_{-1};
};

inline void configure_socket(int fd){
    ::fcntl(fd,F_SETFD,FD_CLOEXEC);::fcntl(fd,F_SETFL,::fcntl(fd,F_GETFL)|O_NONBLOCK);
#ifdef SO_NOSIGPIPE
    int on=1;::setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&on,sizeof(on));
#endif
}
inline int send_flags(){
#ifdef MSG_NOSIGNAL
    return MSG_NOSIGNAL;
#else
    return 0;
#endif
}
// 等到可讀／可寫：0 就緒、逾時 12002、中止或錯誤 12030。
inline std::uint32_t wait_io(int fd,short events,int timeout,const std::atomic<bool>& aborted){
    if(fd<0 || aborted.load())return error_connection_aborted;
    pollfd item{fd,events,0};
    for(;;){
        const auto ready=::poll(&item,1,timeout);
        if(aborted.load())return error_connection_aborted;
        if(ready>0)return 0;
        if(ready==0)return error_timeout;
        if(errno!=EINTR)return error_connection_aborted;
    }
}
inline std::uint32_t send_all(int fd,std::span<const std::uint8_t> bytes,int timeout,const std::atomic<bool>& aborted){
    while(!bytes.empty()){
        const auto sent=::send(fd,bytes.data(),bytes.size(),send_flags());
        if(sent>0){bytes=bytes.subspan(static_cast<std::size_t>(sent));continue;}
        if(sent<0 && errno==EINTR)continue;
        if(sent<0 && (errno==EAGAIN || errno==EWOULDBLOCK)){if(const auto error=wait_io(fd,POLLOUT,timeout,aborted))return error;continue;}
        return aborted.load()?error_connection_aborted:error_connection_reset;
    }
    return 0;
}
// 讀一段資料：count=0 表示對方已關閉。
inline std::uint32_t receive_some(int fd,std::span<std::uint8_t> buffer,std::size_t& count,int timeout,const std::atomic<bool>& aborted){
    count=0;
    for(;;){
        const auto received=::recv(fd,buffer.data(),buffer.size(),0);
        if(received>=0){count=static_cast<std::size_t>(received);return 0;}
        if(errno==EINTR)continue;
        if(errno==EAGAIN || errno==EWOULDBLOCK){if(const auto error=wait_io(fd,POLLIN,timeout,aborted))return error;continue;}
        return aborted.load()?error_connection_aborted:error_connection_reset;
    }
}
inline std::uint32_t connect_address(const sockaddr* address,socklen_t size,int timeout,const std::atomic<bool>& aborted,Descriptor& out){
    const int fd=::socket(address->sa_family,SOCK_STREAM,IPPROTO_TCP);if(fd<0)return error_cannot_connect;
    Descriptor candidate(fd);configure_socket(fd);
    if(::connect(fd,address,size)!=0){
        if(errno!=EINPROGRESS && errno!=EINTR)return error_cannot_connect;
        if(const auto error=wait_io(fd,POLLOUT,timeout,aborted))return error==error_timeout?error_timeout:error_cannot_connect;
        int failure=0;socklen_t length=sizeof(failure);
        if(::getsockopt(fd,SOL_SOCKET,SO_ERROR,&failure,&length)!=0 || failure)return error_cannot_connect;
    }
    out.reset(candidate.release());return 0;
}
// 解析主機名稱並依序嘗試各位址；名稱無法解析 12007、全部失敗 12029、最後一個逾時 12002。
inline std::uint32_t connect_host(const std::string& host,std::uint16_t port,int timeout,const std::atomic<bool>& aborted,Descriptor& out,sockaddr_storage* peer=nullptr){
    auto name=host;if(name.size()>2 && name.front()=='[' && name.back()==']')name=name.substr(1,name.size()-2);
    addrinfo hints{};hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;hints.ai_protocol=IPPROTO_TCP;
    addrinfo* list=nullptr;const auto service=std::to_string(port);
    if(::getaddrinfo(name.c_str(),service.c_str(),&hints,&list)!=0 || !list)return error_name_not_resolved;
    std::unique_ptr<addrinfo,decltype(&::freeaddrinfo)> owned(list,::freeaddrinfo);
    std::uint32_t error=error_cannot_connect;
    for(auto* item=list;item;item=item->ai_next){
        error=connect_address(item->ai_addr,item->ai_addrlen,timeout,aborted,out);
        if(!error){if(peer){*peer={};std::memcpy(peer,item->ai_addr,std::min<std::size_t>(item->ai_addrlen,sizeof(*peer)));}return 0;}
        if(aborted.load())return error_connection_aborted;
    }
    return error;
}

// 客體可見的非同步工作：done 以 acquire 讀取，結果在完成後才由服務執行緒取用。
class Task final:public NativeHttp {
public:
    explicit Task(std::function<void()> canceler={}):canceler_(std::move(canceler)){}
    bool done()const override{return finished_.load(std::memory_order_acquire);}
    HttpResult take()override{HttpResult result;result.error=outcome.error;result.status=static_cast<std::uint32_t>(outcome.code);result.status_line=outcome.reply;result.body=std::move(outcome.data);return result;}
    void cancel()noexcept override{if(!done() && canceler_)canceler_();}
    bool wait_until(std::chrono::steady_clock::time_point deadline)override{std::unique_lock lock(mutex_);return wake_.wait_until(lock,deadline,[&]{return done();});}
    void finish(Outcome value){{std::lock_guard lock(mutex_);outcome=std::move(value);finished_.store(true,std::memory_order_release);}wake_.notify_all();}
    // 完成後才可讀取（done() 為真）。
    Outcome outcome;
private:
    std::function<void()> canceler_;std::atomic<bool> finished_{};std::mutex mutex_;std::condition_variable wake_;
};

// WIN32_FIND_DATA 的一筆目錄項目。
struct FindEntry {std::string name;std::uint32_t attributes{0x80};std::uint64_t size{},modified{};};
// FILETIME（1601 起 100 ns）；日期欄位依伺服器顯示值換算，不另做時區轉換。
inline std::uint64_t file_time(int year,int month,int day,int hour,int minute){
    if(year<1601 || month<1 || month>12 || day<1 || day>31)return 0;
    const auto y=year-(month<=2),era=(y>=0?y:y-399)/400;const auto yoe=static_cast<unsigned>(y-era*400);
    const auto doy=(153U*static_cast<unsigned>(month+(month>2?-3:9))+2U)/5U+static_cast<unsigned>(day)-1U;
    const auto doe=yoe*365U+yoe/4U-yoe/100U+doy;const auto days=static_cast<std::int64_t>(era)*146097+static_cast<std::int64_t>(doe)-719468; // 1970 起
    const auto seconds=(days+134774)*86400+hour*3600+minute*60; // 1601→1970 共 134774 天
    return seconds<0?0:static_cast<std::uint64_t>(seconds)*10000000ULL;
}
inline int month_number(std::string_view text){
    static constexpr std::array<std::string_view,12> names{"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
    if(text.size()!=3)return 0;std::string lowered(text);for(auto& c:lowered)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for(std::size_t i=0;i<names.size();++i)if(names[i]==lowered)return static_cast<int>(i)+1;return 0;
}
inline bool all_digits(std::string_view text){return !text.empty() && std::all_of(text.begin(),text.end(),[](char c){return c>='0' && c<='9';});}
inline std::uint64_t number_value(std::string_view text){std::uint64_t value=0;std::from_chars(text.data(),text.data()+text.size(),value);return value;}
// 解析 LIST 的一列：Unix「ls -l」格式與 DOS／IIS 格式；無法辨識（"total N" 等）回傳空值。
inline std::optional<FindEntry> parse_list_line(std::string_view line,int current_year){
    while(!line.empty() && (line.back()=='\r' || line.back()=='\n'))line.remove_suffix(1);
    if(line.empty())return {};
    std::vector<std::pair<std::size_t,std::size_t>> tokens;
    for(std::size_t i=0;i<line.size();){
        while(i<line.size() && (line[i]==' ' || line[i]=='\t'))++i;if(i>=line.size())break;
        const auto begin=i;while(i<line.size() && line[i]!=' ' && line[i]!='\t')++i;tokens.emplace_back(begin,i-begin);
    }
    const auto token=[&](std::size_t n){return line.substr(tokens[n].first,tokens[n].second);};
    const auto rest=[&](std::size_t n){auto value=line.substr(tokens[n].first);return value;};
    FindEntry entry;
    // DOS／IIS：MM-DD-YY(YY)  HH:MM(AM|PM)  <DIR>|size  name
    if(tokens.size()>=4 && token(0).size()>=8 && token(0)[2]=='-' && token(0)[5]=='-'){
        const auto date=token(0),time=token(1);
        const auto month=static_cast<int>(number_value(date.substr(0,2))),day=static_cast<int>(number_value(date.substr(3,2)));
        auto year=static_cast<int>(number_value(date.substr(6)));if(date.size()==8)year+=year<70?2000:1900;
        auto hour=static_cast<int>(number_value(time.substr(0,time.find(':'))));const auto colon=time.find(':');
        const auto minute=colon==time.npos?0:static_cast<int>(number_value(time.substr(colon+1,2)));
        if(time.size()>=2){const auto suffix=time.substr(time.size()-2);if((suffix=="PM" || suffix=="pm") && hour<12)hour+=12;if((suffix=="AM" || suffix=="am") && hour==12)hour=0;}
        if(token(2)=="<DIR>")entry.attributes=0x10;else if(all_digits(token(2)))entry.size=number_value(token(2));else return {};
        entry.name=std::string(rest(3));entry.modified=file_time(year,month,day,hour,minute);return entry;
    }
    // Unix：權限 連結數 擁有者 [群組] 大小 月 日 時間|年 名稱
    if(tokens.size()<8 || token(0).size()<10 || std::string_view("-dlbcps").find(token(0)[0])==std::string_view::npos)return {};
    for(std::size_t m=3;m+3<tokens.size();++m){
        const auto month=month_number(token(m));if(!month || !all_digits(token(m-1)) || !all_digits(token(m+1)))continue;
        const auto day=static_cast<int>(number_value(token(m+1)));const auto clock=token(m+2);int year=current_year,hour=0,minute=0;
        if(const auto colon=clock.find(':');colon!=clock.npos){
            hour=static_cast<int>(number_value(clock.substr(0,colon)));minute=static_cast<int>(number_value(clock.substr(colon+1)));
            // 沒有年份的日期是最近六個月內；比今天晚表示去年。
            const auto now=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());std::tm today{};::gmtime_r(&now,&today);
            if(month>today.tm_mon+1 || (month==today.tm_mon+1 && day>today.tm_mday+1))--year;
        }else if(all_digits(clock))year=static_cast<int>(number_value(clock));else continue;
        entry.size=number_value(token(m-1));entry.name=std::string(rest(m+3));entry.modified=file_time(year,month,day,hour,minute);
        const auto kind=token(0)[0];
        if(kind=='d')entry.attributes=0x10;
        else if(kind=='l'){const auto arrow=entry.name.find(" -> ");if(arrow!=std::string::npos)entry.name.resize(arrow);}
        return entry;
    }
    return {};
}
// 萬用字元比對（Windows 檔名語意，不分大小寫）。
inline bool wildcard_match(std::string_view pattern,std::string_view value){
    const auto fold=[](char c){return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));};
    std::size_t p=0,v=0,star=std::string_view::npos,retry=0;
    while(v<value.size()){
        if(p<pattern.size() && (pattern[p]=='?' || fold(pattern[p])==fold(value[v]))){++p;++v;}
        else if(p<pattern.size() && pattern[p]=='*'){star=p++;retry=v;}
        else if(star!=std::string_view::npos){p=star+1;v=++retry;}
        else return false;
    }
    while(p<pattern.size() && pattern[p]=='*')++p;
    // "*.*" 也要符合沒有副檔名的名稱。
    return p==pattern.size() || pattern.substr(p)==".*";
}
inline std::vector<FindEntry> parse_listing(std::span<const std::uint8_t> data,std::string_view filter){
    const std::string_view text(reinterpret_cast<const char*>(data.data()),data.size());std::vector<FindEntry> entries;
    const auto now=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());std::tm today{};::gmtime_r(&now,&today);
    for(std::size_t begin=0;begin<text.size();){
        auto end=text.find('\n',begin);if(end==std::string_view::npos)end=text.size();
        if(auto entry=parse_list_line(text.substr(begin,end-begin),today.tm_year+1900)){
            if(const auto slash=entry->name.find_last_of("/\\");slash!=std::string::npos && slash+1<entry->name.size())entry->name=entry->name.substr(slash+1);
            if(entry->name!="." && entry->name!=".." && (filter.empty() || wildcard_match(filter,entry->name)))entries.push_back(std::move(*entry));
        }
        begin=end+1;
    }
    return entries;
}

// 一條 FTP 控制連線。工作只在自己的工作執行緒上執行；abort 可由任何執行緒呼叫。
class FtpCore:public std::enable_shared_from_this<FtpCore> {
public:
    using Job=std::function<void(FtpCore&)>;
    explicit FtpCore(Settings settings):settings_(std::move(settings)){}
    const Settings& settings()const{return settings_;}
    void post(Job job){
        std::lock_guard lock(mutex_);jobs_.push_back(std::move(job));
        if(!worker_){std::thread([self=shared_from_this()]{self->run();}).detach();worker_=true;}
        wake_.notify_one();
    }
    // 最後一個 handle 關閉：排完剩下的工作後送出 QUIT 並結束工作執行緒。
    void close(){std::lock_guard lock(mutex_);closing_=true;wake_.notify_one();}
    void abort()noexcept{aborted_=true;control_.shutdown();data_.shutdown();listener_.shutdown();}
    // --- 以下只在工作執行緒呼叫 ---
    std::uint32_t login(Reply& reply);
    std::uint32_t command(const std::string& line,Reply& reply);
    // 執行指令並要求回覆屬於 accepted（以百位數判斷，例如 {2} 或 {2,3}）。
    std::uint32_t expect(const std::string& line,std::initializer_list<int> accepted,Reply& reply);
    std::uint32_t set_type(bool ascii,Reply& reply);
    std::uint32_t begin_transfer(const std::string& line,bool ascii,Reply& reply);
    std::uint32_t read_transfer(std::size_t capacity,std::vector<std::uint8_t>& out,bool fill,Reply& reply);
    std::uint32_t write_transfer(std::span<const std::uint8_t> bytes);
    std::uint32_t peek_transfer(std::size_t& available,Reply& reply);
    std::uint32_t end_transfer(Reply& reply);
    void finish_transfer();
    bool transferring()const{return transfer_;}
    std::uint64_t transferred()const{return transferred_;}
private:
    void run();
    void quit();
    std::uint32_t read_line(std::string& line,int timeout);
    std::uint32_t read_reply(Reply& reply,int timeout);
    std::uint32_t open_data(Reply& reply);
    std::uint32_t accept_data();
    std::uint32_t broken(std::uint32_t error){if(error==error_timeout || error==error_connection_aborted || error==error_connection_reset){broken_=true;control_.shutdown();}return error;}
    Settings settings_;
    std::mutex mutex_;std::condition_variable wake_;std::deque<Job> jobs_;bool closing_{},worker_{};
    std::atomic<bool> aborted_{};
    Descriptor control_,data_,listener_;
    sockaddr_storage peer_{},local_{};
    std::string input_;char type_{};bool logged_in_{},broken_{};
    bool transfer_{},transfer_eof_{},transfer_reply_{};std::uint64_t transferred_{};std::vector<std::uint8_t> buffered_;
};
inline void FtpCore::run(){
    for(;;){
        Job job;
        {
            std::unique_lock lock(mutex_);wake_.wait(lock,[&]{return !jobs_.empty() || closing_;});
            if(jobs_.empty())break;job=std::move(jobs_.front());jobs_.pop_front();
        }
        job(*this);
    }
    quit();
}
inline void FtpCore::quit(){
    if(transfer_)finish_transfer();
    if(logged_in_ && !broken_ && !aborted_){
        Reply reply;const std::string line="QUIT\r\n";
        if(!send_all(control_.get(),{reinterpret_cast<const std::uint8_t*>(line.data()),line.size()},2000,aborted_))(void)read_reply(reply,2000);
    }
    data_.reset();listener_.reset();control_.reset();logged_in_=false;
}
inline std::uint32_t FtpCore::read_line(std::string& line,int timeout){
    for(;;){
        if(const auto end=input_.find('\n');end!=std::string::npos){
            line=input_.substr(0,end);input_.erase(0,end+1);if(!line.empty() && line.back()=='\r')line.pop_back();return 0;
        }
        if(input_.size()>65536)return error_extended;
        std::array<std::uint8_t,4096> chunk{};std::size_t count=0;
        if(const auto error=receive_some(control_.get(),chunk,count,timeout,aborted_))return error;
        if(!count)return error_connection_reset;
        input_.append(reinterpret_cast<const char*>(chunk.data()),count);
    }
}
// 多列回覆以「ddd-」開頭、以「ddd 」結尾；text 保留全部列（含 CRLF），即 InternetGetLastResponseInfo 的內容。
inline std::uint32_t FtpCore::read_reply(Reply& reply,int timeout){
    reply={};std::string line;
    if(const auto error=read_line(line,timeout))return error;
    if(line.size()<3 || !all_digits(std::string_view(line).substr(0,3)))return broken(error_connection_reset);
    reply.code=static_cast<int>(number_value(std::string_view(line).substr(0,3)));reply.text=line+"\r\n";
    if(line.size()>3 && line[3]=='-'){
        const auto terminator=line.substr(0,3)+" ";
        for(;;){
            if(const auto error=read_line(line,timeout))return error;
            reply.text+=line+"\r\n";if(line.starts_with(terminator) || line==terminator.substr(0,3))break;
            if(reply.text.size()>65536)return broken(error_connection_reset);
        }
    }
    return 0;
}
inline std::uint32_t FtpCore::command(const std::string& line,Reply& reply){
    if(broken_ || aborted_ || !control_)return error_connection_aborted;
    const auto wire=line+"\r\n";
    if(const auto error=send_all(control_.get(),{reinterpret_cast<const std::uint8_t*>(wire.data()),wire.size()},settings_.send_timeout(),aborted_))return broken(error);
    if(const auto error=read_reply(reply,settings_.receive_timeout()))return broken(error);
    if(reply.code==421)broken_=true;
    return 0;
}
inline std::uint32_t FtpCore::expect(const std::string& line,std::initializer_list<int> accepted,Reply& reply){
    if(const auto error=command(line,reply))return error;
    return std::find(accepted.begin(),accepted.end(),reply.code/100)!=accepted.end()?0U:error_extended;
}
inline std::uint32_t FtpCore::login(Reply& reply){
    if(const auto error=connect_host(settings_.host,settings_.port,settings_.connect_timeout(),aborted_,control_,&peer_))return error;
    socklen_t size=sizeof(local_);if(::getsockname(control_.get(),reinterpret_cast<sockaddr*>(&local_),&size)!=0)return broken(error_cannot_connect);
    do{if(const auto error=read_reply(reply,settings_.receive_timeout()))return broken(error);}while(reply.code/100==1);
    if(reply.code!=220)return error_extended;
    if(const auto error=command("USER "+settings_.user,reply))return error;
    if(reply.code==331 || reply.code==332){if(const auto error=command("PASS "+settings_.password,reply))return error;}
    if(reply.code!=230 && reply.code!=202)return error_login_failure;
    logged_in_=true;return 0;
}
inline std::uint32_t FtpCore::set_type(bool ascii,Reply& reply){
    const char wanted=ascii?'A':'I';if(type_==wanted)return 0;
    if(const auto error=expect(std::string("TYPE ")+wanted,{2},reply))return error;
    type_=wanted;return 0;
}
inline std::uint32_t FtpCore::open_data(Reply& reply){
    data_.reset();listener_.reset();
    const bool ipv6=peer_.ss_family==AF_INET6;
    if(settings_.passive){
        if(const auto error=expect(ipv6?"EPSV":"PASV",{2},reply))return error;
        sockaddr_storage target=peer_;
        if(ipv6){
            // 229 Entering Extended Passive Mode (|||port|)
            const auto open=reply.text.find('(');if(open==std::string::npos || reply.text.size()<open+5)return error_extended;
            const char delimiter=reply.text[open+1];const auto port_at=open+4;const auto close=reply.text.find(delimiter,port_at);
            if(reply.text.compare(open+1,3,std::string(3,delimiter))!=0 || close==std::string::npos)return error_extended;
            const auto port=number_value(std::string_view(reply.text).substr(port_at,close-port_at));if(!port || port>65535)return error_extended;
            reinterpret_cast<sockaddr_in6*>(&target)->sin6_port=htons(static_cast<std::uint16_t>(port));
        }else{
            // 227 Entering Passive Mode (h1,h2,h3,h4,p1,p2)
            std::array<unsigned,6> numbers{};std::size_t index=0;const auto text=std::string_view(reply.text).substr(4);
            for(std::size_t i=0;i<text.size() && index<numbers.size();){
                if(text[i]<'0' || text[i]>'9'){++i;continue;}
                unsigned value=0;while(i<text.size() && text[i]>='0' && text[i]<='9'){value=value*10+static_cast<unsigned>(text[i]-'0');if(value>255)return error_extended;++i;}
                numbers[index++]=value;
            }
            if(index!=numbers.size())return error_extended;
            auto* address=reinterpret_cast<sockaddr_in*>(&target);
            // 0.0.0.0 表示沿用控制連線的位址。
            if(numbers[0] || numbers[1] || numbers[2] || numbers[3])address->sin_addr.s_addr=htonl((numbers[0]<<24)|(numbers[1]<<16)|(numbers[2]<<8)|numbers[3]);
            address->sin_port=htons(static_cast<std::uint16_t>((numbers[4]<<8)|numbers[5]));
        }
        const auto size=static_cast<socklen_t>(ipv6?sizeof(sockaddr_in6):sizeof(sockaddr_in));
        return connect_address(reinterpret_cast<const sockaddr*>(&target),size,settings_.connect_timeout(),aborted_,data_);
    }
    // 主動模式：在控制連線的本機位址上監聽，告知伺服器後等待它連入。
    sockaddr_storage bound=local_;
    if(ipv6)reinterpret_cast<sockaddr_in6*>(&bound)->sin6_port=0;else reinterpret_cast<sockaddr_in*>(&bound)->sin_port=0;
    const int fd=::socket(bound.ss_family,SOCK_STREAM,IPPROTO_TCP);if(fd<0)return error_cannot_connect;
    listener_.reset(fd);configure_socket(fd);
    const auto size=static_cast<socklen_t>(ipv6?sizeof(sockaddr_in6):sizeof(sockaddr_in));socklen_t actual=size;
    if(::bind(fd,reinterpret_cast<const sockaddr*>(&bound),size)!=0 || ::listen(fd,1)!=0 ||
       ::getsockname(fd,reinterpret_cast<sockaddr*>(&bound),&actual)!=0){listener_.reset();return error_cannot_connect;}
    std::string line;
    if(ipv6){
        std::array<char,INET6_ADDRSTRLEN> text{};const auto* address=reinterpret_cast<const sockaddr_in6*>(&bound);
        ::inet_ntop(AF_INET6,&address->sin6_addr,text.data(),text.size());line="EPRT |2|"+std::string(text.data())+"|"+std::to_string(ntohs(address->sin6_port))+"|";
    }else{
        const auto* address=reinterpret_cast<const sockaddr_in*>(&bound);const auto ip=ntohl(address->sin_addr.s_addr);const auto port=ntohs(address->sin_port);
        line="PORT "+std::to_string(ip>>24)+","+std::to_string((ip>>16)&255)+","+std::to_string((ip>>8)&255)+","+std::to_string(ip&255)+","+std::to_string(port>>8)+","+std::to_string(port&255);
    }
    if(const auto error=expect(line,{2},reply)){listener_.reset();return error;}
    return 0;
}
inline std::uint32_t FtpCore::accept_data(){
    if(data_)return 0;
    const auto listener=listener_.get();if(listener<0)return error_connection_aborted;
    if(const auto error=wait_io(listener,POLLIN,settings_.connect_timeout(),aborted_))return error;
    const int fd=::accept(listener,nullptr,nullptr);listener_.reset();if(fd<0)return error_cannot_connect;
    data_.reset(fd);configure_socket(fd);return 0;
}
// 開啟資料連線並送出傳輸指令（LIST／RETR／STOR／NLST 或 FtpCommand 的指令）。1xx 表示開始傳輸；
// 2xx 表示伺服器已直接完成（沒有資料）。
inline std::uint32_t FtpCore::begin_transfer(const std::string& line,bool ascii,Reply& reply){
    if(transfer_)return error_transfer_in_progress;
    if(const auto error=set_type(ascii,reply))return error;
    if(const auto error=open_data(reply))return error;
    if(const auto error=command(line,reply)){data_.reset();listener_.reset();return error;}
    transfer_=true;transfer_eof_=false;transfer_reply_=false;transferred_=0;buffered_.clear();
    if(reply.code/100==2){data_.reset();listener_.reset();transfer_eof_=transfer_reply_=true;return 0;}
    if(reply.code/100!=1){transfer_=false;data_.reset();listener_.reset();return error_extended;}
    if(const auto error=accept_data()){transfer_=false;data_.reset();return broken(error);}
    return 0;
}
// 讀資料連線：fill 為真時讀滿 capacity 或到結尾。到結尾後讀取傳輸完成回覆；失敗回覆回報 12003。
inline std::uint32_t FtpCore::read_transfer(std::size_t capacity,std::vector<std::uint8_t>& out,bool fill,Reply& reply){
    out.clear();
    if(!buffered_.empty()){const auto count=std::min(capacity,buffered_.size());out.assign(buffered_.begin(),buffered_.begin()+static_cast<std::ptrdiff_t>(count));buffered_.erase(buffered_.begin(),buffered_.begin()+static_cast<std::ptrdiff_t>(count));}
    while(out.size()<capacity && !transfer_eof_){
        if(!out.empty() && !fill)break;
        std::vector<std::uint8_t> chunk(std::min<std::size_t>(capacity-out.size(),65536));std::size_t count=0;
        if(const auto error=receive_some(data_.get(),chunk,count,settings_.receive_timeout(),aborted_))return broken(error);
        if(!count){transfer_eof_=true;break;}
        out.insert(out.end(),chunk.begin(),chunk.begin()+static_cast<std::ptrdiff_t>(count));transferred_+=count;
    }
    if(transfer_eof_ && buffered_.empty() && !transfer_reply_)return end_transfer(reply);
    return 0;
}
inline std::uint32_t FtpCore::peek_transfer(std::size_t& available,Reply& reply){
    available=buffered_.size();
    if(available || transfer_eof_)return 0;
    std::vector<std::uint8_t> chunk(65536);std::size_t count=0;
    if(const auto error=receive_some(data_.get(),chunk,count,settings_.receive_timeout(),aborted_))return broken(error);
    if(!count){transfer_eof_=true;return end_transfer(reply);}
    buffered_.assign(chunk.begin(),chunk.begin()+static_cast<std::ptrdiff_t>(count));transferred_+=count;available=count;return 0;
}
inline std::uint32_t FtpCore::write_transfer(std::span<const std::uint8_t> bytes){
    if(!transfer_ || transfer_eof_)return 12019;
    if(const auto error=send_all(data_.get(),bytes,settings_.send_timeout(),aborted_))return broken(error);
    transferred_+=bytes.size();return 0;
}
// 關閉資料連線並讀取最後回覆（226／250 為成功）。
inline std::uint32_t FtpCore::end_transfer(Reply& reply){
    data_.reset();listener_.reset();transfer_eof_=true;
    if(transfer_reply_){transfer_=false;return 0;}
    transfer_reply_=true;transfer_=false;
    if(const auto error=read_reply(reply,settings_.receive_timeout()))return broken(error);
    return reply.code/100==2?0U:error_extended;
}
// handle 提前關閉：放棄尚未讀完的資料。伺服器可能先回 426 再回 226，第二個回覆只短暫等待。
inline void FtpCore::finish_transfer(){
    if(!transfer_)return;
    Reply reply;
    if(end_transfer(reply)!=error_extended)return; // 成功，或連線已中斷
    // 426／451 之後可能還有一個完成回覆；短暫等待，有就讀掉，避免與下一個指令的回覆錯位。
    if(input_.find('\n')!=std::string::npos || !wait_io(control_.get(),POLLIN,300,aborted_))(void)read_reply(reply,300);
}
}
// HttpHandle::protocol：FTP／Gopher handle 的狀態（只在服務執行緒存取）。
struct InternetProtocolState {
    // 各網際網路協定沿用父連線的生命週期。HTTP 僅在建立傳輸時配置。
    std::shared_ptr<HttpConnectionCache> http;
    struct FtpSession {
        std::shared_ptr<internet_protocol::FtpCore> core;bool busy{};
        explicit FtpSession(std::shared_ptr<internet_protocol::FtpCore> value):core(std::move(value)){}
        FtpSession(const FtpSession&)=delete;
        FtpSession& operator=(const FtpSession&)=delete;
        ~FtpSession(){core->close();}
    };
    std::shared_ptr<FtpSession> ftp;
    // find handle 的項目（FTP 為 FindEntry；Gopher 為選單列）與下一個游標。
    std::vector<internet_protocol::FindEntry> entries;
    std::vector<std::string> menu;
    std::size_t next{};
    // Gopher 連線：主機、埠與逾時；Gopher 檔案內容已完整讀入 data。
    internet_protocol::Settings gopher;
    std::vector<std::uint8_t> data;std::size_t cursor{};
    // FTP 檔案：寫入方向、SIZE 回覆的大小。
    bool upload{},holds_transfer{};std::uint64_t size{UINT64_MAX};
    // 進行中的呼叫（重新進入時核對）與失敗時要刪除的本機檔案。
    std::uint64_t operation{};std::string local_path;
    InternetProtocolState()=default;
    InternetProtocolState(const InternetProtocolState&)=delete;
    InternetProtocolState& operator=(const InternetProtocolState&)=delete;
    ~InternetProtocolState(){
        if(holds_transfer && ftp){ftp->busy=false;ftp->core->post([](internet_protocol::FtpCore& core){core.finish_transfer();});}
    }
};
namespace internet_protocol {
// 在 FTP 工作執行緒上執行 job，完成時填入任務結果。
inline std::shared_ptr<Task> run_ftp(const std::shared_ptr<FtpCore>& core,std::function<Outcome(FtpCore&)> job){
    auto task=std::make_shared<Task>([weak=std::weak_ptr<FtpCore>(core)]{if(const auto core=weak.lock())core->abort();});
    core->post([task,job=std::move(job)](FtpCore& self){
        Outcome outcome;
        try{outcome=job(self);}catch(const std::bad_alloc&){outcome.error=8;}catch(...){outcome.error=error_connection_aborted;}
        task->finish(std::move(outcome));
    });
    return task;
}
inline Outcome outcome_of(std::uint32_t error,const Reply& reply){Outcome outcome;outcome.error=error;outcome.code=reply.code;outcome.reply=reply.text;return outcome;}

// --- Gopher ---
struct GopherTypeName {char code;std::uint32_t type;};
constexpr std::array<GopherTypeName,21> gopher_types{{
    {'0',0x1},{'1',0x2},{'2',0x4},{'3',0x8},{'4',0x10},{'5',0x20},{'6',0x40},{'7',0x80},{'8',0x100},{'9',0x200},{'+',0x400},
    {'T',0x800},{'g',0x1000},{'I',0x2000},{':',0x4000},{';',0x8000},{'<',0x10000},{'h',0x20000},{'P',0x40000},{'c',0x80000},{'i',0x100000}}};
constexpr std::uint32_t gopher_type_unknown=0x20000000,gopher_type_ask=0x40000000,gopher_type_plus=0x80000000;
constexpr std::uint32_t gopher_file_mask=0x1|0x10|0x20|0x40|0x200|0x1000|0x2000|0x4000|0x8000|0x10000|0x20000|0x40000|0x80000|0x100000;
inline std::uint32_t gopher_type_bits(char code){for(const auto& item:gopher_types)if(item.code==code)return item.type;return gopher_type_unknown;}
inline std::optional<char> gopher_type_code(std::uint32_t type){for(const auto& item:gopher_types)if(item.type==type)return item.code;return {};}
// 選單列／定位字串：類型字元＋顯示文字 TAB 選擇子 TAB 主機 TAB 埠 [TAB Gopher+ 標記] CRLF。
struct GopherLocator {char code{};std::string display,selector,host;std::uint16_t port{70};std::string plus;std::uint32_t type{};};
inline std::optional<GopherLocator> parse_gopher_locator(std::string_view text){
    while(!text.empty() && (text.back()=='\r' || text.back()=='\n'))text.remove_suffix(1);
    if(text.size()<2)return {};
    std::vector<std::string_view> fields;
    for(std::size_t begin=1;;){const auto tab=text.find('\t',begin);fields.push_back(text.substr(begin,tab==std::string_view::npos?text.size()-begin:tab-begin));if(tab==std::string_view::npos)break;begin=tab+1;}
    if(fields.size()<4 || fields[2].empty() || !all_digits(fields[3]))return {};
    const auto port=number_value(fields[3]);if(port>65535)return {};
    GopherLocator locator{text[0],std::string(fields[0]),std::string(fields[1]),std::string(fields[2]),static_cast<std::uint16_t>(port?port:70),
        fields.size()>4?std::string(fields[4]):std::string{},0};
    locator.type=gopher_type_bits(locator.code);
    if(!locator.plus.empty()){if(locator.plus[0]=='+')locator.type|=gopher_type_plus;else if(locator.plus[0]=='?')locator.type|=gopher_type_plus|gopher_type_ask;}
    return locator;
}
inline std::string format_gopher_locator(const GopherLocator& locator){
    auto text=std::string(1,locator.code)+locator.display+"\t"+locator.selector+"\t"+locator.host+"\t"+std::to_string(locator.port);
    if(locator.type&gopher_type_plus)text+=(locator.type&gopher_type_ask)?"\t?":"\t+";
    return text+"\r\n";
}
// 一次 Gopher 請求：送出 request 並讀到伺服器關閉。
inline std::shared_ptr<Task> run_gopher(Settings settings,std::string request){
    auto aborted=std::make_shared<std::atomic<bool>>(false);auto socket=std::make_shared<Descriptor>();
    auto task=std::make_shared<Task>([aborted,socket]{aborted->store(true);socket->shutdown();});
    std::thread([task,aborted,socket,settings=std::move(settings),request=std::move(request)]{
        Outcome outcome;
        try{
            outcome.error=connect_host(settings.host,settings.port,settings.connect_timeout(),*aborted,*socket);
            if(!outcome.error)outcome.error=send_all(socket->get(),{reinterpret_cast<const std::uint8_t*>(request.data()),request.size()},settings.send_timeout(),*aborted);
            while(!outcome.error){
                std::array<std::uint8_t,65536> chunk{};std::size_t count=0;
                outcome.error=receive_some(socket->get(),chunk,count,settings.receive_timeout(),*aborted);
                if(outcome.error || !count)break;
                if(outcome.data.size()+count>response_limit){outcome.error=error_gopher_data;break;}
                outcome.data.insert(outcome.data.end(),chunk.begin(),chunk.begin()+static_cast<std::ptrdiff_t>(count));
            }
        }catch(const std::bad_alloc&){outcome.error=8;}catch(...){outcome.error=error_connection_aborted;}
        socket->reset();task->finish(std::move(outcome));
    }).detach();
    return task;
}
// 文字回應以單獨一列 "." 結束；行首的 ".." 還原成 "."。
inline std::vector<std::uint8_t> gopher_text(std::span<const std::uint8_t> data){
    std::vector<std::uint8_t> out;out.reserve(data.size());
    for(std::size_t begin=0;begin<data.size();){
        auto end=begin;while(end<data.size() && data[end]!='\n')++end;
        auto line=data.subspan(begin,end-begin);const bool newline=end<data.size();
        auto content=line;if(!content.empty() && content.back()=='\r')content=content.first(content.size()-1);
        if(content.size()==1 && content[0]=='.')break;
        if(content.size()>=2 && content[0]=='.' && content[1]=='.')line=line.subspan(1);
        out.insert(out.end(),line.begin(),line.end());if(newline)out.push_back('\n');
        begin=end+1;
    }
    return out;
}
// Gopher+ 回應的資料長度標頭：「+N」N 位元組、「+-1」以 "." 結束、「+-2」讀到關閉；「-」開頭為錯誤。
inline std::optional<std::vector<std::uint8_t>> gopher_plus_body(std::span<const std::uint8_t> data){
    std::size_t end=0;while(end<data.size() && data[end]!='\n')++end;if(end>=data.size() || data.empty())return {};
    std::string header(reinterpret_cast<const char*>(data.data()),end);if(!header.empty() && header.back()=='\r')header.pop_back();
    if(header.size()<2 || header[0]!='+')return {};
    const auto body=data.subspan(end+1);
    if(header=="+-1")return gopher_text(body);
    if(header=="+-2")return std::vector<std::uint8_t>(body.begin(),body.end());
    if(!all_digits(std::string_view(header).substr(1)))return {};
    const auto length=number_value(std::string_view(header).substr(1));if(length>body.size())return {};
    return std::vector<std::uint8_t>(body.begin(),body.begin()+static_cast<std::ptrdiff_t>(length));
}
// Gopher+ 屬性區塊：「+NAME:」開始一個類別，之後的行（通常以空白開頭）屬於該類別。
struct GopherAttributeBlock {std::string category;std::vector<std::string> lines;};
inline std::vector<GopherAttributeBlock> parse_gopher_attributes(std::span<const std::uint8_t> data){
    std::vector<GopherAttributeBlock> blocks;const std::string_view text(reinterpret_cast<const char*>(data.data()),data.size());
    for(std::size_t begin=0;begin<text.size();){
        auto end=text.find('\n',begin);if(end==std::string_view::npos)end=text.size();
        auto line=text.substr(begin,end-begin);if(!line.empty() && line.back()=='\r')line.remove_suffix(1);begin=end+1;
        if(line.empty())continue;
        if(line[0]=='+'){
            const auto colon=line.find(':');blocks.push_back({std::string(line.substr(0,colon)),{}});
            if(colon!=std::string_view::npos){auto rest=line.substr(colon+1);while(!rest.empty() && rest.front()==' ')rest.remove_prefix(1);if(!rest.empty())blocks.back().lines.emplace_back(rest);}
        }else if(!blocks.empty()){while(!line.empty() && line.front()==' ')line.remove_prefix(1);blocks.back().lines.emplace_back(line);}
    }
    return blocks;
}
}
