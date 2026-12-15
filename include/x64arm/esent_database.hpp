#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::esent {
using Binary=std::vector<std::uint8_t>;
enum class Failure {InvalidHeader,Corrupt,Checksum,Limit,Unsupported,MissingTable,MissingColumn};
struct Error:std::runtime_error {Failure failure;Error(Failure f,const char* message):std::runtime_error(message),failure(f){}};
struct Column {
    std::uint32_t id{},type{},maximum{},flags{},codepage{},offset{};
    std::string name;std::optional<Binary> default_value;bool inherited{};
    std::string callback;Binary callback_data;   // 使用者定義預設值（目錄欄 130／256）
    bool operator==(const Column&)const=default;
};
// 目錄的索引定義（MSysObjects 型別 3）。fidb 與 idx_flags 是 Flags 欄位的低／高 16 位元。
struct IndexSegment {std::uint32_t column{};bool descending{},must_be_null{},template_column{};bool operator==(const IndexSegment&)const=default;};
struct Index {
    std::string name;std::uint32_t object{},root{},fidb{},idx_flags{},lcid{},map_flags{},density{},key_most{255},var_seg_mac{};
    std::vector<IndexSegment> segments,conditions;std::optional<std::array<std::uint32_t,5>> tuples;bool primary{},inherited{};
    bool operator==(const Index&)const=default;
};
struct Table {
    std::uint32_t object{},root{},long_root{},flags{},chunk_max{},pages{},density{};
    std::string name,template_name,primary_index;std::map<std::uint32_t,Column> columns;
    std::uint16_t primary_key_max{4}; // 無具名主索引時，循序書籤為 32 位元。
    std::vector<Index> indexes;std::string callback;std::uint32_t callback_types{};
    bool operator==(const Table&)const=default;
};
struct Row {
    Binary key;std::size_t offset{},size{};
    bool operator==(const Row&)const=default;
};
struct Database {
    std::shared_ptr<const Binary> bytes;std::uint32_t version{},revision{},page_size{},state{};
    bool backup_header{};std::map<std::string,Table> tables;
    bool operator==(const Database&)const;
};
struct Value {Binary bytes;bool separated{},compressed{};bool operator==(const Value&)const=default;};
struct Cell {bool is_null{true};std::vector<Value> values;bool operator==(const Cell&)const=default;};
constexpr std::size_t default_limit=512ULL*1024*1024;
Database parse(Binary bytes,std::size_t limit=default_limit);
// 只讀取主／備援標頭，傳回指向輸入緩衝區的已校驗分頁。
std::span<const std::uint8_t> file_header(std::span<const std::uint8_t> bytes,bool database_only=false);
const Table& table(const Database&,std::string_view);
const Column& column(const Table&,std::string_view);
std::vector<Row> rows(const Database&,const Table&);
enum class SpaceCount { Owned, Available, Shelved, SplitBuffers };
std::uint32_t space_pages(const Database&,std::uint32_t root,SpaceCount);
Cell raw_cell(const Database&,const Table&,const Row&,std::uint32_t column_id);
// 與 raw_cell 相同，但記錄沒有存這個欄位（要取預設值）時回 nullopt；明確的 NULL 為 is_null 的 Cell。
std::optional<Cell> stored_cell(const Database&,const Table&,const Row&,std::uint32_t column_id);
// 任意 B 樹（資料表、索引、長值）的葉節點，依鍵順序；row_bytes 為節點資料。
std::vector<Row> tree_rows(const Database&,std::uint32_t root);
std::span<const std::uint8_t> row_bytes(const Database&,const Row&);
Binary value(const Database&,const Table&,const Value&,std::size_t limit=default_limit);
Binary decompress(std::span<const std::uint8_t>,std::size_t limit=default_limit);
std::uint32_t header_checksum(std::span<const std::uint8_t>);
std::uint64_t block_checksum(std::span<const std::uint8_t>,std::uint32_t page,bool header);
}
