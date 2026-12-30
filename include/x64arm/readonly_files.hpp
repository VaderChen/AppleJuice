#pragma once
#include <cstdint>
#include "x64arm/bounded_cache.hpp"
#include "x64arm/certificate_roots_path.hpp"
#include "x64arm/file_reparse.hpp"
#include "x64arm/file_volumes.hpp"
#include "x64arm/file_streams.hpp"
#include "x64arm/network_files.hpp"
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace x64arm {
struct VirtualToken;
namespace security { struct NativeFileSecurity;struct FileTokenContext; }
struct FileMetadata {
    std::uint64_t size{}, created{}, accessed{}, modified{}, changed{}, id{}, device{};
    std::uint32_t attributes{}, links{1};
    std::uint64_t allocation_size{};
    std::uint32_t reparse_tag{};
    std::uint64_t valid_data_size{};
    std::uint64_t compressed_file_size() const noexcept {
        return (attributes & (0x200U|0x800U)) ? allocation_size : size;
    }
    bool operator==(const FileMetadata&) const = default;
};
struct FileInformation {
    std::string key;
    FileMetadata metadata;
    std::uint32_t error{};
};
struct FileIoResult { std::uint64_t bytes{}; std::uint32_t error{}; };
struct HostFileState;
struct HostDeleteTarget;
struct HostFileRegistry;
class SharedFileState;class SharedFileLease;
struct FileVolumeSpace;
struct HostSecurityTarget {
    int directory{-1};std::string leaf;FileMetadata identity;
    ~HostSecurityTarget();
};
struct HostFile {
    explicit HostFile(int descriptor) : descriptor_(descriptor) {}
    explicit HostFile(std::shared_ptr<HostSecurityTarget> target) : security_target_(std::move(target)) {}
    ~HostFile();
    HostFile(const HostFile&) = delete;
    HostFile& operator=(const HostFile&) = delete;
    std::uint32_t validate_io(std::uint64_t offset,std::uint64_t length,bool writing,std::uint32_t key=0) const;
    FileIoResult read(std::span<std::uint8_t> bytes, std::uint64_t offset,std::uint32_t key=0) const;
    FileIoResult write(std::span<const std::uint8_t> bytes, std::uint64_t offset,std::uint32_t key=0) const;
    std::uint32_t truncate(std::uint64_t size) const;
    std::uint32_t flush() const;
    std::uint32_t lock_range(std::uint64_t offset,std::uint64_t length,bool exclusive,bool unlock,std::uint32_t key=0);
    std::uint32_t set_times(std::uint64_t created, std::uint64_t accessed, std::uint64_t modified) const;
    std::uint32_t set_basic(std::uint64_t created,std::uint64_t accessed,std::uint64_t modified,std::uint64_t changed,std::uint32_t attributes) const;
    std::uint32_t allocate(std::uint64_t size) const;
    std::uint32_t set_valid_data(std::uint64_t size) const;
    FileInformation information() const;
    FileInformation storage_information() const;
    const HostFile& security_file() const noexcept{return stream_base_?stream_base_->security_file():*this;}
    bool named_stream() const noexcept{return static_cast<bool>(stream_base_);}
    // 只取目前檔案大小（一次 fstat）：ReadFile／WriteFile 每次都要 EOF，information() 另讀兩個 xattr（valid data、DOS 屬性），
    // Steam 校驗檔案時每秒數萬次 ReadFile 曾因此每次多 30 µs。沒有內容 fd 時回到 information()。
    std::uint64_t current_size() const;
    // 借用描述元，只查詢即時資訊；不接管、不關閉，也不改變檔案位置。
    static FileInformation descriptor_information(int descriptor);
    static bool is_null_descriptor(int descriptor);
    bool null_device() const noexcept { return null_device_; }
    bool volume_device() const noexcept { return volume_device_; }
    bool local_stream_file() const noexcept { return descriptor_>=0 && !null_device_ && !volume_device_ && !reparse_tag_ && !network_lease_; }
    char volume_id() const noexcept { return volume_; }
    FileVolumeSpace volume_space() const;
    int duplicate_descriptor() const;
    int transfer_descriptor() const noexcept { return descriptor_; }
    bool transferable() const;
    bool security_writable() const noexcept { return !readonly_ && !volume_device_ && !stream_base_; }
    const std::shared_ptr<HostSecurityTarget>& security_target() const noexcept{return security_target_;}
    bool delete_pending() const;
    std::uint64_t transfer_identity() const;
    std::shared_ptr<void> retain_file() const;
private:
    friend class ReadOnlyFiles;
    int descriptor_{-1};
    // 鎖的宿主 open description 不隨資料描述元跨程序傳遞；程序退出即可釋放。
    int lock_descriptor_{-2};
    int range_descriptor();
    std::shared_ptr<HostSecurityTarget> security_target_;
    std::shared_ptr<HostFile> stream_base_;
    std::shared_ptr<file_streams::Directory> stream_directory_;
    std::shared_ptr<HostFileState> state_;
    std::shared_ptr<HostDeleteTarget> delete_target_;
    std::uint32_t access_{}, sharing_{7};
    bool readonly_{},delete_on_close_{},null_device_{},volume_device_{};
    char volume_{};
    std::uint32_t reparse_attributes_{},reparse_tag_{};
    struct RangeLock {std::uint64_t offset{},length{};bool exclusive{};std::uint32_t key{};};
    std::vector<RangeLock> locks_;
    std::shared_ptr<SharedFileLease> shared_lease_;
    std::shared_ptr<void> network_lease_;
    std::uint32_t lock_conflict(std::uint64_t offset,std::uint64_t length,bool writing,std::uint32_t key) const;
    std::uint32_t mutate_size(const std::function<std::uint32_t()>&) const;
    std::uint32_t copy_template_metadata(int destination,bool directory,std::uint32_t attributes) const;
};
struct OpenHostFile {
    std::string key;
    std::shared_ptr<HostFile> file;
    FileMetadata metadata;
    std::uint32_t error{};
    bool existed{};
    std::filesystem::path source{}; // 已授權描述元的來源；查詢不登錄載入索引。
    bool access_denied{};
};
struct DirectoryEntry {
    std::string name;
    FileMetadata metadata;
    bool operator==(const DirectoryEntry&) const = default;
};
struct DirectorySnapshot {
    std::vector<DirectoryEntry> entries;
    std::uint32_t error{};
};
struct FileSnapshot {
    std::string key;
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
    std::uint32_t error{};
    bool access_denied{}; // 區分實際 ACL／traversal 拒絕與未提供的客體搜尋根。
    std::filesystem::path source{}; // 已授權描述元對應的宿主來源，僅供載入器使用。
};
struct FileVolumeSpace {
    std::uint64_t total{}, free{}, available{};
    std::uint32_t allocation_unit{}, sector_size{}, error{};
};
class ReadOnlyFiles {
public:
    struct CacheStats {BoundedCacheStats files,metadata,directories;};
    CacheStats cache_stats()const{return {cache_->files.stats(),cache_->metadata.stats(),cache_->directories.stats()};}
    explicit ReadOnlyFiles(const std::filesystem::path& root = {}, const std::filesystem::path& c_drive = {}, bool writable = false, const std::filesystem::path& install_root = {}, const std::map<char,std::filesystem::path>& drives = {});
    FileSnapshot open(std::string path);
    FileSnapshot open_library(std::string path, const std::filesystem::path& application = {}, std::string_view application_guest_directory = {});
    OpenHostFile open_library_reader(std::string path, const std::filesystem::path& application = {}, std::string_view application_guest_directory = {});
    OpenHostFile open_reader(std::string path, const std::filesystem::path& application = {}, std::string_view application_guest_directory = {}, std::uint32_t sharing = 7);
    std::string map_executable(const std::filesystem::path& path);
    // 客體路徑與宿主 Unix 路徑互轉：只轉換既有客體映射，不新增宿主存取能力。
    std::pair<std::filesystem::path,std::uint32_t> unix_file_name(std::string path) const;
    std::pair<std::string,std::uint32_t> dos_file_name(const std::filesystem::path& path) const;
    // Windows DOS 名稱空間先折疊 .／..，之後仍由映射與 NOFOLLOW 限制宿主存取。
    void set_dos_path_normalization(bool enabled) noexcept { dos_path_normalization_=enabled; }
    void mount_readonly(std::string guest_directory,const std::filesystem::path& host_directory);
    void mount_readonly_file(std::string guest_path,const std::filesystem::path& host_file);
    // 唯讀備援層：客體目錄本身照常對應 C 槽（可寫入），只有找不到的名稱才改讀宿主目錄，列舉時補入缺少的項目。
    void mount_fallback(std::string guest_directory,const std::filesystem::path& host_directory);
    std::pair<std::filesystem::path,std::uint32_t> executable_path(std::string path, const std::filesystem::path& application, std::string_view application_guest_directory);
    FileInformation information(std::string path);
    // Stat 查詢沿用 metadata 與虛擬權杖；權限結果只存活於本次呼叫，不加入 metadata 快取。
    FileInformation information(std::string path,std::uint32_t& effective_access);
    std::uint32_t effective_access(const HostFile&,std::uint32_t& granted) const;
    void set_shared_session(std::string);
    const std::string& shared_session()const noexcept{return shared_session_;}
    std::uint32_t publish_shared_file(HostFile&);
    FileInformation target_information(std::string path);
    FileVolumeSpace volume_space(std::string path);
    OpenHostFile open_volume(char volume,std::uint32_t access,std::uint32_t sharing);
    std::vector<FileVolume> volumes() const;
    FileVolumeState volume_state() const;
    FileVolumeProperties volume_properties(char volume) const;
    std::uint32_t set_volume_label(char volume,std::u16string label);
    std::uint32_t set_volume_object_id(char volume,const std::array<std::uint8_t,64>& value);
    const std::shared_ptr<NetworkFiles>& network_files()const noexcept{return network_files_;}
    const std::string& network_scope()const noexcept{return network_scope_;}
    bool network_path(std::string path)const;
    std::filesystem::path network_mount_directory(std::string name);
    FileVolumeLocation volume_location(std::string path,bool follow=false) const;
    FileVolumePaths volume_mount_paths(char volume,bool relative=false) const;
    std::uint32_t set_volume_mount(std::string path,char target);
    std::uint32_t delete_volume_mount(std::string path);
    OpenHostFile open_directory_observer(std::string path);
    DirectorySnapshot list(std::string path);
    // 列舉非根目錄時檔案系統先傳回的「.」與「..」（中繼資料為目錄本身與上層目錄）；磁碟、磁碟區與共用根目錄沒有這兩項。
    std::vector<DirectoryEntry> dot_entries(std::string path);
    DirectorySnapshot streams(std::string path);
    DirectorySnapshot streams(const HostFile&);
    // 只為 include(name) 為真的項目查詢中繼資料；結果等同完整列舉後依名稱過濾，部分結果不寫入快取。
    DirectorySnapshot list(std::string path,const std::function<bool(std::string_view)>& include);
    bool writable() const noexcept { return writable_; }
    void set_certificate_roots_file(std::string_view path) { certificate_roots_file_=certificate_roots_relative_path(path); }
    const std::string& certificate_roots_file() const noexcept { return certificate_roots_file_; }
    void set_security_context(const security::FileTokenContext&);
    void set_security_context(const VirtualToken&,const std::vector<std::uint8_t>& primary_user,const std::vector<std::uint8_t>& primary_group);
    std::uint32_t set_current_directory(std::string path);
    OpenHostFile open_host(std::string path, std::uint32_t access, std::uint32_t disposition, std::uint32_t flags, std::uint32_t sharing = 7,
                          const std::function<std::vector<std::uint8_t>()>& creation = {},const std::function<OpenHostFile()>& file_template = {});
    std::uint32_t create_directory(std::string path,const std::function<std::vector<std::uint8_t>()>& creation = {},std::string template_path = {});
    std::uint32_t set_attributes(std::string path, std::uint32_t attributes);
    std::uint32_t remove(std::string path, bool directory);
    std::uint32_t copy(std::string from, std::string to, bool fail_if_exists);
    std::uint32_t hard_link(std::string existing, std::string target);
    std::uint32_t symbolic_link(std::string link,std::string target,bool directory);
    FileReparse reparse(std::string path) const;
    std::uint32_t replace(std::string original,std::string replacement,std::string backup,std::uint32_t flags);
    std::uint32_t rename(std::string from, std::string to, bool replace, bool copy_allowed = false, bool write_through = false,const HostFile* owner=nullptr);
    FileInformation final_path(const HostFile&,std::string fallback) const;
    OpenHostFile pin(std::string path) const;
    // image_metadata 僅供安全描述子操作；明示可寫掛載中的映像不提供內容描述元。
    OpenHostFile pin_security(std::string path,bool image_metadata=false) const;
    // 安全描述子繼承使用：呼叫端已驗證 WRITE_DAC；保留宿主權限與映射來源限制。
    DirectorySnapshot list_security(std::string path) const;
    security::NativeFileSecurity security_information(std::string path, bool with_acl) const;
    std::uint32_t security_access(std::string path,std::uint32_t desired) const;
    OpenHostFile inherit_host(int descriptor,std::uint32_t access,std::uint32_t sharing,bool readonly,std::uint64_t object=0,char volume_device=0,std::string path={});
    OpenHostFile reopen(const HostFile&,std::string path,std::uint32_t access,std::uint32_t sharing,std::uint32_t flags);
    std::uint32_t set_disposition(HostFile&,std::string path,bool deleting);
private:
    struct Cache {
        BoundedCache<std::shared_ptr<const std::vector<std::uint8_t>>> files{128U*1024U*1024U,4096};
        BoundedCache<FileMetadata> metadata{2U*1024U*1024U,4096};
        BoundedCache<DirectorySnapshot> directories{8U*1024U*1024U,128};
        std::optional<FileVolumeState> volumes;
    };
    OpenHostFile open_stream(const file_streams::Path&,std::uint32_t access,std::uint32_t disposition,std::uint32_t flags,std::uint32_t sharing,const std::function<std::vector<std::uint8_t>()>& creation);
    file_streams::Directory stream_directory(const HostFile&,bool create) const;
    struct Resolved { std::string key; int descriptor{-1}; std::uint32_t error{}; bool readonly_file{}; std::filesystem::path host_path{}; std::string security_leaf{}; bool access_denied{}; char volume{}; std::string volume_path{},mount_path{}; std::shared_ptr<void> network_lease{}; };
    Resolved resolve(std::string path, bool directory = false, std::string* leaf = nullptr, bool metadata_only = false,bool follow_leaf = false,unsigned depth = 0,bool strict_root = false) const;
    Resolved resolve_library(std::string path,const std::filesystem::path& application,std::string_view application_guest_directory,bool strict_root=false) const;
    Resolved resolve_mapped(std::string path, bool directory, std::string* leaf, bool metadata_only = false,unsigned depth = 0,bool follow_leaf = false,bool strict_root = false) const;
    // 已完成 metadata 解析後的屬性查詢；接管 resolved.descriptor。
    FileInformation information_impl(std::string path,std::uint32_t* effective_access);
    FileInformation information_resolved(Resolved resolved,std::uint32_t* effective_access=nullptr);
    std::uint32_t symbolic_link_reparse(std::string target,std::string link,bool directory);
    std::pair<std::string,std::uint32_t> follow_reparse(std::string path,bool strict_root=false) const;
    std::pair<std::filesystem::path,std::uint32_t> link_host_path(std::string path) const;
    bool readonly_descriptor(int descriptor) const;
    bool readonly_identity(std::uint64_t device,std::uint64_t inode) const;
    bool writable_image_source(std::string path,const std::filesystem::path& host) const;
    std::shared_ptr<HostFileState> file_state(const FileMetadata& metadata, bool create = false,bool volume_device = false);
    std::uint32_t attach_shared_file(HostFile&,std::uint64_t object=0,bool existing=false);
    std::string shared_session_;
    std::uint32_t sharing_error(const FileMetadata& metadata, std::uint32_t access, std::uint32_t sharing,const HostFile* owner=nullptr,bool volume_device=false);
    std::uint32_t authorize(int,std::uint32_t) const;
    // 路徑逐層解析的 FILE_TRAVERSE 檢查：結果只取決於該目錄的安全資訊（ACL xattr、擁有者、模式，任何變更都會更新 ctime）
    // 與目前權杖內容，以（裝置、inode、ctime）為鍵快取；權杖內容改變時整批作廢。命中只需一次 fstat。
    std::uint32_t authorize_traverse(int) const;
    struct TraverseCache;
    mutable std::shared_ptr<TraverseCache> traverse_cache_;
    std::uint32_t authorize_at(int,std::string_view,std::uint32_t,std::uint32_t* effective_access=nullptr) const;
    std::uint32_t authorize_delete(int,std::string_view) const;
    std::uint32_t inherit_file_label(int,int,bool directory) const;
    std::vector<std::uint8_t> creation_security(int,bool,std::span<const std::uint8_t>) const;
    std::uint32_t initialize_file_security(int,std::span<const std::uint8_t>) const;
    std::uint32_t initialize_file_security(const HostFile&,std::span<const std::uint8_t>) const;
    std::shared_ptr<const security::FileTokenContext> security_context_;
    std::shared_ptr<HostFileRegistry> host_files_;
    std::shared_ptr<FileVolumes> volumes_;
    std::shared_ptr<NetworkFiles> network_files_{std::make_shared<NetworkFiles>()};
    std::string network_scope_{"default"};
    char relative_volume_{};
    std::filesystem::path root_, c_drive_, install_root_;
    std::map<char,std::filesystem::path> drives_;
    std::string current_directory_;
    std::string certificate_roots_file_; // 空字串為預設關閉，不讀寫 ROOT.pem。
    std::map<std::string,std::filesystem::path> readonly_files_;
    std::map<std::string,std::filesystem::path> readonly_mounts_;
    bool readonly_descendants(std::string_view key) const;
    // 唯讀掛載與主程式目錄的來源解析器依宿主目錄重複使用：建立一份要開啟、固定並正規化根目錄，約占一次查找的四成。
    // 只用於 resolve／resolve_mapped；宿主目錄換成另一個 inode 時重建。同一份正在使用時（巢狀查找或其他執行緒）另建一份。
    struct SourceFiles {
        struct Item;
        std::map<std::string,std::shared_ptr<Item>> items;
        std::mutex mutex;
        SourceFiles()=default;
        SourceFiles(const SourceFiles&) {} // 解析器的複本不共用來源。
        SourceFiles& operator=(const SourceFiles&) {const std::lock_guard guard(mutex);items.clear();return *this;}
    };
    class SourceLease;
    mutable SourceFiles source_files_;
    SourceLease source_files(const std::filesystem::path& host) const;
    // 主程式目錄本來就是磁碟映射的同一個目錄，且 key 沒有被唯讀掛載接管：主路徑已在這裡找過，不必再找一次。
    bool application_source_mapped(const std::string& key,const std::string& prefix,const std::filesystem::path& host) const;
    std::map<std::string,std::filesystem::path> application_sources_;
    bool writable_{};
    bool dos_path_normalization_{};
    // 比對的兩份服務共享不可變輸入快照，file cursor 另由各服務保存。
    mutable std::shared_ptr<Cache> cache_{std::make_shared<Cache>()};
};
}
