#pragma once
// ESE 資料庫的邏輯模型：可寫入的資料表／欄位／索引定義與記錄、列版本（快照隔離）、索引鍵正規化，以及寫回 ESE 檔案格式。
// esent_database.hpp 負責讀取與驗證檔案；這裡以讀到的 Database 建立 Store，修改後再以 serialize 產生新的檔案位元組。
// 不依賴 Windows 服務層：文字排序鍵由呼叫端以 SortKey 注入（LCMapString 的 LCMAP_SORTKEY 語義）。
#include "x64arm/esent_database.hpp"
#include <functional>
#include <set>

namespace x64arm::esent::store {
// 引擎錯誤（JET_err*）；Windows 層轉成 API 回傳值。
struct JetError {std::int32_t code;};
[[noreturn]] inline void fail(std::int32_t code){throw JetError{code};}
inline void check(bool value,std::int32_t code){if(!value)fail(code);}

// JET_coltyp
enum : std::uint32_t {
    coltyp_nil=0,coltyp_bit=1,coltyp_byte=2,coltyp_short=3,coltyp_long=4,coltyp_currency=5,coltyp_single=6,coltyp_double=7,
    coltyp_datetime=8,coltyp_binary=9,coltyp_text=10,coltyp_long_binary=11,coltyp_long_text=12,coltyp_slv=13,coltyp_ulong=14,
    coltyp_longlong=15,coltyp_guid=16,coltyp_ushort=17,coltyp_ulonglong=18,coltyp_max=19};
// 公開的 JET_bitColumn*（ColumnDef::flags 使用公開值；目錄的 FIELDFLAG 由 load／serialize 轉換）
enum : std::uint32_t {
    column_fixed=1,column_tagged=2,column_not_null=4,column_version=8,column_autoincrement=0x10,column_updatable=0x20,
    column_ttkey=0x40,column_ttdescending=0x80,column_multivalued=0x400,column_escrow=0x800,column_unversioned=0x1000,
    column_maybe_null=0x2000,column_finalize=0x4000,column_user_default=0x8000,column_delete_on_zero=0x20000,
    column_compressed=0x80000,column_encrypted=0x100000};
// 公開的 JET_bitIndex*
enum : std::uint32_t {
    index_unique=1,index_primary=2,index_disallow_null=4,index_ignore_null=8,index_ignore_any_null=0x20,index_ignore_first_null=0x40,
    index_lazy_flush=0x80,index_empty=0x100,index_unversioned=0x200,index_sort_nulls_high=0x400,index_unicode=0x800,index_tuples=0x1000,
    index_tuple_limits=0x2000,index_cross_product=0x4000,index_key_most=0x8000,index_disallow_truncation=0x10000,index_nested_table=0x20000,
    index_dotnet_guid=0x40000};
// 公開的 JET_bitObject*（資料表）
enum : std::uint32_t {object_system=0x80000000U,object_fixed_ddl=0x40000000U,object_template=0x20000000U,object_derived=0x10000000U,
    object_no_fixed_var_in_derived=0x04000000U};
// 樣板資料表的欄位在衍生資料表中的公開 columnid 帶這個位元。
constexpr std::uint32_t template_column_bit=0x80000000U;

std::uint32_t fixed_size(std::uint32_t coltyp);           // 固定長度型別的位元組數；可變長度為 0
bool long_type(std::uint32_t coltyp);                     // LongBinary／LongText
bool text_type(std::uint32_t coltyp);                     // Text／LongText

// 文字排序鍵：LCMapString(LCMAP_SORTKEY) 語義（層級以 0x01 分隔、結尾 0x00）；地區無效時回 nullopt。
using SortKey=std::function<std::optional<Binary>(std::u16string_view text,std::uint32_t lcid,std::uint32_t flags)>;

struct ColumnDef {
    std::uint32_t id{},type{},maximum{},flags{},codepage{};std::string name;std::optional<Binary> default_value;
    std::string callback;Binary callback_data;   // column_user_default：預設值回呼名稱與資料
    bool inherited{};
    bool operator==(const ColumnDef&)const=default;
};
struct Segment {std::uint32_t column{};bool descending{};bool operator==(const Segment&)const=default;};
struct Condition {std::uint32_t column{};bool must_be_null{};bool operator==(const Condition&)const=default;};
struct IndexDef {
    std::string name;std::vector<Segment> segments;std::vector<Condition> conditions;
    std::uint32_t flags{},lcid{0x409},map_flags{0x30401},key_most{255},var_seg_mac{},density{80},object{};
    std::optional<std::array<std::uint32_t,5>> tuples;   // chLengthMin、chLengthMax、chToIndexMax、cchIncrement、ichStart
    bool inherited{};
    bool primary()const{return flags&index_primary;}
    bool unique()const{return flags&(index_unique|index_primary);}
    bool operator==(const IndexDef&)const=default;
};
using Values=std::vector<Binary>;
// 記錄：欄位 → 值（多值依序）。缺少的欄位＝未設定（取預設值）；空 Values＝明確的 NULL。
using Record=std::map<std::uint32_t,Values>;
struct Version {std::uint64_t commit{};std::optional<Record> record;bool operator==(const Version&)const=default;};   // nullopt＝已刪除
struct Pending {std::uint32_t level{};std::optional<Record> record;bool operator==(const Pending&)const=default;};
struct Row {
    std::vector<Version> history;       // 已提交的版本，依提交序號遞增
    std::uint64_t owner{};              // 有未提交修改的工作階段（0＝無）
    std::vector<Pending> pending;       // owner 的未提交修改，依交易層級遞增
    bool operator==(const Row&)const=default;
};
struct TableDef {
    std::string name,template_name;std::uint32_t object{},pages{1},density{80},flags{};
    std::map<std::uint32_t,ColumnDef> columns;std::vector<IndexDef> indexes;
    std::string callback;std::uint32_t callback_types{};
    bool operator==(const TableDef&)const=default;
    const IndexDef* primary()const;
    const IndexDef* index(std::string_view name)const;
    const ColumnDef* column(std::string_view name)const;
    const ColumnDef* column(std::uint32_t id)const;     // 接受帶 template_column_bit 的 columnid（樣板資料表或繼承的欄位）
    std::uint32_t public_id(const ColumnDef& c)const{return (c.inherited || (flags&object_template))?(c.id|template_column_bit):c.id;}
};
struct Table {
    TableDef def;std::map<Binary,Row> rows;std::uint64_t autoincrement{},stamp{};std::uint32_t next_dbk{1};
    bool temporary{};
    // 唯一索引的鍵 → 書籤（含各版本；查到的候選仍逐一核對，過時項目無害）。快取，不參與比較。
    mutable std::map<std::string,std::map<Binary,std::set<Binary>>> unique_keys;mutable bool unique_valid{};
    bool operator==(const Table& o)const{
        return def==o.def && rows==o.rows && autoincrement==o.autoincrement && stamp==o.stamp && next_dbk==o.next_dbk && temporary==o.temporary;}
};
struct Folded {using is_transparent=void;bool operator()(std::string_view a,std::string_view b)const;};
// DDL 的復原紀錄：previous 為修改前的資料表（nullopt＝當時不存在）；schema_only 只還原定義與名稱、保留資料列。
struct Undo {
    std::uint64_t session{};std::uint32_t level{};std::string name;std::optional<Table> previous;bool schema_only{};
    bool operator==(const Undo&)const=default;
};
struct Header {
    std::uint32_t random{};std::array<std::uint8_t,8> created{};std::array<std::uint8_t,16> computer{};
    std::uint64_t dbtime{};std::uint32_t create_version{0x620},create_update{20};   // 檔案格式版本（標頭 8）與更新（標頭 232）
    Binary raw;   // 載入時的標頭頁；寫回時保留其他欄位（備份資訊、記錄簽章等）
    bool operator==(const Header&)const=default;
};
struct Store {
    std::uint32_t page_size{4096};Header header;std::uint32_t next_object{6};   // objid 1～5 為系統物件
    std::map<std::string,Table,Folded> tables;
    std::map<std::uint64_t,std::set<std::pair<std::uint32_t,Binary>>> locks;     // 工作階段 → 有未提交修改的列（資料表 objid、書籤）
    std::set<std::pair<std::uint32_t,Binary>> stale;                             // 有舊版本或已刪除、待 prune 的列
    std::vector<Undo> undo;
    std::uint64_t stamp{};   // 任何修改都遞增（游標快取的有效性）
    bool dirty{};
    bool operator==(const Store&)const=default;
};

// 檢視：session 為讀取者（看得到自己的未提交修改）；snapshot 為交易開始時的提交序號（UINT64_MAX＝最新）。
struct View {std::uint64_t session{};std::uint64_t snapshot{UINT64_MAX};};
const Record* visible(const Row&,const View&);
Table& table(Store&,std::string_view name);                 // 不存在：-1305
const Table* find_table(const Store&,std::string_view name);
// 欄位的有效值（套用預設值）；nullptr＝NULL。ignore_default 時未設定的欄位視為 NULL。
std::span<const Binary> values_of(const TableDef&,const Record&,std::uint32_t column,bool ignore_default=false);
Table* table_by_object(Store&,std::uint32_t object);

// ===== 索引鍵 =====
// 一個段落的正規化（含前綴位元組；遞減時整段反轉）。value 為 nullopt 表示 NULL。
// limit：0 一般、1 JET_bitStrLimit（補 0xff）、2 JET_bitSubStrLimit（文字在主要權重後截斷再補 0xff）
void append_segment(Binary& key,const ColumnDef&,const IndexDef&,const Segment&,const std::optional<Binary>& value,const SortKey&,unsigned limit=0);
// 記錄在索引中的所有鍵（多值、組合、元組索引可能多個；被 IgnoreNull 規則或條件欄位排除時為空）。
// DisallowNull 而有 NULL 段落：-1053；DisallowTruncation 而超過 key_most：-346。
std::vector<Binary> index_keys(const TableDef&,const IndexDef&,const Record&,const SortKey&);
// 主索引的書籤；沒有主索引時配置下一個循序 DBK（4 位元組大端序）。
Binary bookmark_of(Table&,const Record&,const SortKey&);
// 搜尋鍵比較：entry 以 search 為前綴時視為相等（ESE 部分鍵的比較規則）。
int compare_key(std::span<const std::uint8_t> entry,std::span<const std::uint8_t> search);
struct Entry {Binary key,bookmark;bool operator==(const Entry&)const=default;};
// 依索引排序的可見項目（index 為 nullptr：主索引或循序）。
std::vector<Entry> index_entries(const Table&,const IndexDef*,const View&,const SortKey&);

// ===== 列版本與交易 =====
// 寫入一列（nullopt＝刪除）；level≥1 為目前交易層級。其他工作階段持有或快照後已被提交：-1102。
void write_row(Store&,Table&,const Binary& bookmark,std::optional<Record> value,const View&,std::uint32_t level);
// 提交 level 層（level 為 1 時以 sequence 成為新的已提交版本）；回復 level 層（含以上）。
void commit(Store&,std::uint64_t session,std::uint32_t level,std::uint64_t sequence);
void rollback(Store&,std::uint64_t session,std::uint32_t level);
// DDL 前保存目前資料表（name 不存在時記錄「當時不存在」）。
Undo& save_undo(Store&,std::uint64_t session,std::uint32_t level,std::string_view name,bool schema_only);
// 移除沒有任何交易需要的舊版本與已刪除的列。oldest 為進行中交易的最小快照（沒有時為 UINT64_MAX）。
void prune(Store&,std::uint64_t oldest);
// 唯一索引：record 的鍵與其他可見列或其他工作階段的未提交列重複時 -1605；通過時把鍵加入快取。
void check_unique(const Table&,const Binary& bookmark,const Record&,const View&,const SortKey&);
// 索引定義改變後呼叫（重建唯一鍵快取）。
inline void schema_changed(Table& t){t.unique_keys.clear();t.unique_valid=false;++t.stamp;}

// ===== 記錄大小 =====
struct RecordSize {std::uint64_t data{},long_data{},overhead{},long_overhead{},non_tagged{},tagged{},long_values{},multi_values{};};
RecordSize record_size(const TableDef&,const Record&,std::uint32_t page_size);
// 記錄（長值分離後）能否放進一頁；不能：-1026。
void check_record_fits(const TableDef&,const Record&,std::uint32_t page_size);
std::uint32_t long_value_chunk(std::uint32_t page_size);

// ===== 載入與寫回 =====
Store load(const Database&,const SortKey&);
struct SerializeOptions {
    std::array<std::uint32_t,4> os_version{6,1,7601,0};   // 主、次、組建、Service Pack
    std::array<std::uint8_t,8> now{};                      // LOGTIME（寫入時間）
    std::uint32_t minimum_pages{};                         // 資料庫頁數下限（不含兩個標頭頁；JetGrowDatabase／JetSetDatabaseSize）
};
// 只寫已提交的最新版本（未提交的修改不寫入）。
Binary serialize(const Store&,const SerializeOptions&,const SortKey&);
// 新資料庫（只有系統資料表）。
Store create(std::uint32_t page_size,const Header&);
}
