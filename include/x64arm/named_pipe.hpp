#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace x64arm {
class SharedWake;
using PipeAccessCheck=std::function<std::uint32_t(const std::vector<std::uint8_t>&)>;
struct PipeResult { std::uint32_t bytes{}, error{}; bool pending{}; };
struct PipePeekInfo {std::uint32_t state{},available{},messages{},message_length{};};
struct MailslotInfo { std::uint32_t maximum{},quota{},next_size{UINT32_MAX},messages{};std::int64_t timeout{}; };
struct PipeInfo { std::uint32_t mode{}, maximum{}, output_size{}, input_size{}, timeout{}, instances{}, integrity{}, policy{}; };
// session 內的本機 IPC；訊息與位元組管道共用有界佇列，不接觸宿主具名管道。
class NamedPipe {
public:
    struct Opened;
    struct Pair;
    struct Transaction;
    // 超過初始配額的寫入已排入資料；Windows I/O 等讀取方消耗完畢後才完成。
    struct WriteCompletion { std::uint64_t end{}; std::uint32_t generation{},bytes{}; };
    static Opened create(const std::string& session, std::u16string name, std::uint32_t access,
                         std::uint32_t mode, std::uint32_t maximum, std::uint32_t output,
                         std::uint32_t input, std::uint32_t timeout, bool first,
                         std::uint32_t integrity = 0x2000, std::uint32_t policy = 1, std::uint32_t access_mask = UINT32_MAX,
                         std::span<const std::uint8_t> security = {},const PipeAccessCheck& authorize = {});
    static Opened create_mailslot(const std::string&,std::u16string,std::uint32_t quota,std::uint32_t maximum,
                                  std::int64_t timeout,const std::vector<std::uint8_t>& security);
    bool mailslot() const noexcept;
    std::uint32_t mailslot_info(MailslotInfo&) const;
    std::uint32_t set_mailslot_timeout(std::int64_t);
    static Opened open(const std::string& session, std::u16string name, std::uint32_t access, std::span<const std::uint8_t> context = {}, std::uint32_t integrity = 0x2000,
                       const PipeAccessCheck& authorize = {});
    static Pair anonymous(const std::string& session,std::uint32_t size,std::span<const std::uint8_t> security);
    static std::uint32_t available(const std::string& session, std::u16string name, std::uint32_t& timeout);
    static std::uint32_t security(const std::string& session,std::u16string name,const std::function<void(int)>& operation);
    ~NamedPipe();
    PipeResult connect();
    std::uint32_t disconnect();
    PipeResult read(std::span<std::uint8_t> output, bool message, bool peek = false,
                    std::uint32_t* available = nullptr, std::uint32_t* remaining = nullptr);
    PipeResult peek(std::span<std::uint8_t>,PipePeekInfo&);
    PipeResult write(std::span<const std::uint8_t> input,bool nonblocking=false,WriteCompletion* completion=nullptr);
    // 佇列有空間且沒有等待中的交易回覆時整筆寫入並回 accepted=true；否則不改任何狀態（呼叫端改走完整路徑）。
    PipeResult write_if_room(std::span<const std::uint8_t> input,bool& accepted);
    PipeResult flush();
    // 要求與等待回覆在同一個 session 鎖內登錄；回覆完成後不受 Disconnect 影響。
    PipeResult transact(std::span<const std::uint8_t>,std::span<std::uint8_t>,std::shared_ptr<Transaction>&);

    PipeInfo information() const;
    // FILE_NAME_INFO／FILE_NAME_INFORMATION 的磁碟區相對 UTF-16 名稱。
    std::u16string file_name() const;
    std::uint32_t client_context(std::vector<std::uint8_t>&) const;
    std::uint32_t process_id(bool client,std::uint32_t&) const;
    bool server() const;
    // 不取鎖的提示：為 true 時，同條件的 read（非 peek）必然仍回 pending。false 不代表有資料。
    bool read_would_block() const;
    // 無鎖提示：讀取時已有訊息、寫入時佇列放得下且沒有等待中的交易，這次讀寫可以立即完成。其他端點仍可能搶先，結果以實際讀寫為準。
    bool io_ready(bool writing, std::size_t bytes) const;
    // 建立時固定的管線型別（PIPE_TYPE_MESSAGE），不需要 information() 的 session 鎖與存活檢查。
    bool message_type() const noexcept;
    // 只有同一喚醒物件才可省略排程器定期輪詢；指標不同時保守退回原路徑。
    bool uses_wake(const SharedWake*) const noexcept;
    int descriptor() const;
    int lock_descriptor() const;
    std::uint64_t identity() const;
    static Opened inherit(const std::string& session,int descriptor,std::uint64_t identity,bool server);
private:
    PipeResult read_impl(std::span<std::uint8_t>,bool,bool,std::uint32_t*,std::uint32_t*,PipePeekInfo*);
    struct Impl;
    explicit NamedPipe(std::shared_ptr<Impl> value);
    std::shared_ptr<Impl> impl_;
};
namespace named_pipe_detail {
// 管道擁有者的存活判定：pid 存在、不是 zombie，且出生識別相符；birth 為 0 時只比對 pid。公開供測試。
bool owner_alive(std::uint32_t pid, std::uint64_t birth);
// 移除工作階段目錄中所有擁有者都已結束的管道或郵槽檔；仍有擁有者、剛建立或無法判定時保留並回傳 false。
bool reclaim(int directory, const std::string& name) noexcept;
}
struct NamedPipe::Opened { std::shared_ptr<NamedPipe> pipe; std::uint32_t error{},access{}; };
struct NamedPipe::Pair { std::shared_ptr<NamedPipe> read,write;std::uint32_t error{}; };
}
