#pragma once
// XPS／OpenXPS 套件（Open Packaging Conventions 的 ZIP 容器）讀取。
// - ZIP：中央目錄（含 ZIP64 的大小與位移）、儲存（0）與 deflate（8）兩種壓縮；不支援加密項目。
// - 交錯部分（<部分名稱>/[n].piece … [n].last.piece）依序合併成一個部分。
// - 部分名稱以 '/' 開頭、ASCII 不分大小寫比對；ZIP 項目名稱的百分比編碼先解碼。
// - 關係（_rels/<名稱>.rels）與 [Content_Types].xml 的解析只取 FixedDocumentSequence 所需的資訊。
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::xps {
struct PackageError {std::uint32_t code;const char* reason;};
// 限制：單一部分 256 MiB、全部部分解壓後 1 GiB、項目數 65536。
constexpr std::size_t part_limit=256U<<20,package_limit=1024U<<20,entry_limit=65536;
struct Part {std::string name;std::vector<std::uint8_t> data;std::string content_type;};
class Package {
public:
    // 解析整個 ZIP；格式錯誤時丟出 PackageError（XPS_E_* 或 E_OUTOFMEMORY）。
    static Package parse(std::span<const std::uint8_t> bytes);
    // 由已取得的部分直接組成套件（XPS 物件模型的頁面與資源）；名稱重複時保留第一個。
    static Package from_parts(std::vector<Part> parts);
    // 以部分名稱（'/' 開頭）查詢；比對不分 ASCII 大小寫。
    const Part* find(std::string_view name) const;
    // 部分的關係中第一個型別相符者的目標（已解析成絕對部分名稱）；沒有時為 nullopt。
    std::optional<std::string> relationship(std::string_view source,std::initializer_list<std::string_view> types) const;
    const std::map<std::string,Part>& parts() const {return parts_;}
private:
    std::map<std::string,Part> parts_; // 鍵為小寫部分名稱
    std::map<std::string,std::string> defaults_,overrides_;
};
// 部分名稱的正規化鍵（小寫、移除片段 #…）。
std::string part_key(std::string_view name);
// OPC 部分 URI 路徑（IOpcPartUri::GetPath，含百分比編碼）→ 套件內的部分名稱（與 ZIP 解析相同：解碼、反斜線換成 '/'、以 '/' 開頭）。
std::string part_name_from_uri(std::string_view path);
// 依參照部分解析 URI：絕對（/…）或相對路徑（含 ./ 與 ../），移除片段與查詢字串、解開百分比編碼。
// pack://、http: 等外部 URI 傳回空字串。
std::string resolve_uri(std::string_view base_part,std::string_view uri);
// URI 的片段（# 之後，不含 #）；沒有時為空字串。
std::string_view uri_fragment(std::string_view uri);
}
