#pragma once
#include "x64arm/readonly_files.hpp"
#include <string_view>

namespace x64arm::sqlite_guest {
// SQLite 同步呼叫 VFS。每次進入宿主資料庫時綁定目前客體環境，巢狀呼叫回復外層。
struct FileContext {
    ReadOnlyFiles& files;
    std::u16string_view current_directory, temporary_directory, data_directory;
    std::uint64_t filetime;
};
class FileScope {
public:
    explicit FileScope(const FileContext&) noexcept;
    ~FileScope();
    FileScope(const FileScope&)=delete;
    FileScope& operator=(const FileScope&)=delete;
private:
    const FileContext* previous_;
};
}
