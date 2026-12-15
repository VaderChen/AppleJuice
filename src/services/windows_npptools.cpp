// npptools.dll（Network Monitor 的 NPP 工具程式庫，netmon.h）：BLOB、篩選與觸發設定、NPP 選擇與介面建立、事件記錄與 COM 登錄輔助。
// 入口全部是 __cdecl（呼叫端清堆疊）。BLOB 是「擁有者／類別／標記 → 字串值」的表，NPP（網路監視提供者）以它描述網路介面與擷取設定。
// 設計決策（官方文件沒有規定的部分）：
// - BLOB 控制代碼是客體行程 heap 上 16 位元組區塊的位址（DestroyBlob 釋放）；NULL 為 NMERR_BLOB_NOT_INITIALIZED，不是本模組建立的
//   控制代碼為 NMERR_INVALID_BLOB。名稱比對不分 ASCII 大小寫，值保留原始 ANSI 位元組。項目依加入順序保存；Set 已存在的項目時取代值，
//   名稱與位置不變。名稱或字串參數為 NULL 時為 NMERR_INVALID_PARAMETER。
// - Get*／GetStringsFromBlob 傳回的字串指向項目的客體複本（「擁有者\0類別\0標記\0值\0」，第一次查詢時配置於行程 heap），項目被改寫、
//   移除或 BLOB 銷毀前有效。找不到時依層級回 NMERR_BLOB_OWNER_NOT_FOUND、NMERR_BLOB_CATEGORY_NOT_FOUND、NMERR_BLOB_ENTRY_DOES_NOT_EXIST。
// - 值的文字格式：DWORD 為十進位（讀取也接受 0x 十六進位）；BOOL 為 TRUE／FALSE（讀取也接受 YES／NO／1／0）；MAC 為 12 個大寫十六進位
//   數字（讀取略過 - 與 :）；CLSID 為 {8-4-4-4-12}（讀取時大括號可省略）。無法轉換時為 NMERR_BLOB_CONVERSION_ERROR。
// - GetStringsFromBlob：*pRestartKey 為 INITIAL_RESTART_KEY（0xFFFFFFFF）或 0 時以要求的名稱開始新查詢（NULL 為萬用），之後以傳回的 key
//   繼續並忽略名稱參數；列舉完時回 NMERR_BLOB_ENTRY_DOES_NOT_EXIST、key 設為 0；不認得的 key 為 NMERR_INVALID_PARAMETER。每個 BLOB 保留
//   最近 64 個查詢（更早的查詢失效）；列舉期間新加入的項目也會列出，已移除的跳過。
// - RemoveFromBlob：類別為 NULL 時移除擁有者的全部項目，標記為 NULL 時移除類別的全部項目；擁有者為 NULL 為 NMERR_INVALID_PARAMETER，
//   類別為 NULL 而標記不是 NULL 為 NMERR_AMBIGUOUS_SPECIFIER。
// - LockBlob／UnlockBlob：同一執行緒可重複鎖定（上限 1024 層，超過為 NMERR_LOCK_NESTING_TOO_DEEP）；其他執行緒對已鎖定 BLOB 的操作
//   （UnlockBlob 除外）等到解鎖（每 1 ms 檢查一次）；鎖定的執行緒已結束或正在終止時解除鎖定。不是鎖定者呼叫 UnlockBlob 為 NMERR_NOT_LOCKED。
//   SelectNPPBlobFromTable 只讀取表中 BLOB 的顯示名稱，不等待鎖定。
// - MarshalBlob 的格式：「NMBL」、版本 1、項目數（DWORD），每個項目為擁有者、類別、標記、值四個「長度（DWORD）＋位元組」字串。
//   位元組在行程 heap，呼叫端以 HeapFree 釋放。UnMarshalBlob／ReadBlobFromFile／RegOpenBlobKey：格式錯誤為 NMERR_INVALID_BLOB，
//   較新的版本為 NMERR_UPLEVEL_BLOB。檔案內容即 MarshalBlob 的位元組；RegCreateBlobKey 建立 hkey\szBlobName，以 REG_BINARY 值「Blob」保存。
//   檔案錯誤：找不到檔案 NMERR_FILE_NOT_FOUND、找不到路徑 NMERR_PATH_NOT_FOUND，其他為 NMERR_FILE_READ_ERROR／NMERR_FILE_WRITE_ERROR；
//   登錄錯誤一律為 NMERR_REG_OPERATION_FAILED。
// - NetworkInfo（NPP:NetworkInfo）：CurrentAddress、LinkSpeed、MacType、MaxFrameSize、Flags、TimeStampScaleFactor、NodeName、PMode、Comment
//   使用 netmon.h 的標記名稱；另以 PermanentAddress 與 OtherAddress（Reserved 的 14 位元組）保存其餘欄位。MacType 寫成 ETHERNET、TOKENRING、
//   FDDI、ATM、IP/1394，其他值為十進位。GetNetworkInfoFromBlob 沒有的欄位為 0；GetNPPMacTypeAsNumber 沒有此項目時為 MAC_TYPE_UNKNOWN。
// - 篩選與觸發（NPP:Config、NPP:Trigger）：AddressPair 為「非 MAC 配對數」後接各配對 36 位元組的十六進位，以分號分隔；Pattern 為
//   OR(AND(樣式;樣式),AND(…))，樣式為「旗標（8 位十六進位） 基準 埠（4 位十六進位） 位移 長度 樣式（32 位十六進位）」；Trigger 為
//   「啟用;類型;動作;旗標（8 位十六進位）;緩衝區;保留;樣式;命令列」；Saps／Etypes 為逗號分隔的十六進位，FilterFlags 為十進位。
//   沒有設定時 Get 傳回空的篩選（數量 0、觸發未啟用）。Get 讀到無法解析的值時把該項目複製到 hErrorBlob（可為 NULL）並回
//   NMERR_BLOB_CONVERSION_ERROR（位址、Etype／SAP）、NMERR_FILTER_INVALID_EXPRESSION（樣式）或 NMERR_ILLEGAL_TRIGGER（觸發）；Set 的輸入
//   超出範圍時回相同的錯誤（位址配對數為 NMERR_OUT_OF_RANGE），並在 hErrorBlob 以同一組名稱記一筆說明。GetNPPEtypeSapFilter 的兩個表
//   在行程 heap（呼叫端以 HeapFree 釋放；數量為 0 時為 NULL）。
// - FilterNPPBlob：篩選 BLOB 的每個項目都要在 hBlob 中有名稱相同、值相同（不分 ASCII 大小寫）的項目。FindUnknownBlobCategories／Tags：
//   把擁有者（與類別）相符、但類別（標記）不在已知清單（NULL 結尾的字串陣列，最多 4096 個）中的項目複製到目的 BLOB。
// - 本引擎沒有 NPP（網路監視提供者 DLL）：GetNPPBlobTable 與 GetNPPBlobFromUI 回 NMERR_NO_NPP_DLLS。SelectNPPBlobFromTable 以共用的清單
//   選擇對話框列出呼叫端提供的 BLOB（名稱取 Location 的 Friendly Name／Connection Name／Name，再取 NetworkInfo 的 Comment／NodeName），
//   傳回所選的同一個控制代碼（標籤取顯示名稱的前 255 位元組）；空表為 NMERR_NO_NPPS、取消為 NMERR_NO_NPP_SELECTED、沒有互動桌面或
//   擁有者視窗無效為 NMERR_WINDOWS_ERROR。
// - IsRemoteNPP：BLOB 有 NPP:Remote 類別，且 RemoteComputer（去掉開頭的 \\）不是本機電腦名稱時為 TRUE。CreateNPPInterface：遠端時以
//   NPP:Remote 的 ClassID 與 RemoteComputer 呼叫 CoCreateInstanceEx（CLSCTX_REMOTE_SERVER），否則以 NPP:Location 的 ClassID 呼叫
//   CoCreateInstance（CLSCTX_INPROC_SERVER｜CLSCTX_LOCAL_SERVER）。HRESULT 對應：REGDB_E_CLASSNOTREG→NMERR_CLASS_NOT_REGISTERED、
//   E_OUTOFMEMORY→NMERR_OUT_OF_MEMORY、E_NOINTERFACE→NMERR_NOT_SUPPORTED、CO_E_NOTINITIALIZED→NMERR_NOT_INITIALIZED，遠端的其他失敗為
//   NMERR_RPC_REMOTE_FAILURE，本機的其他失敗為 NMERR_WINDOWS_ERROR。
// - RaiseNMEvent：事件來源為 hInstance 模組的檔名（不含副檔名；取不到時為「Network Monitor」），經 RegisterEventSourceW、ReportEventA
//   （呼叫端的字串陣列與資料原樣傳入）與 DeregisterEventSource 寫入應用程式事件記錄。
// - COM 登錄輔助（Microsoft COM 範例程式的語義）：FindOneOf 傳回 p1 中第一個出現在 p2 的字元之後的位置（依程序字碼頁逐字比對）；
//   recursiveDeleteKey 以 RegDeleteTreeA 刪除子機碼與其全部內容；SubkeyExists 檢查 HKEY_CLASSES_ROOT\pszPath[\szSubkey]；setKeyAndValue
//   建立 HKEY_CLASSES_ROOT\szKey[\szSubkey]，szValue 不為 NULL 時把它寫成名稱 szName（NULL 為預設值）的 REG_SZ。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "ansi_codepage.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <new>
#include <optional>
#include <string>
#include <vector>

namespace x64arm {
struct NppState {
    struct Entry {std::string owner,category,tag,value;std::uint64_t serial{},copy{};};
    struct Query {std::uint32_t key{};std::uint64_t after{};std::optional<std::string> owner,category,tag;};
    struct Blob {
        std::vector<Entry> entries;std::uint64_t next_serial{1};
        std::uint64_t lock_thread{};std::uint32_t lock_depth{};
        std::vector<Query> queries;std::uint32_t next_key{1};
    };
    std::map<std::uint64_t,Blob> blobs;
};

namespace {
using Bytes=std::vector<std::uint8_t>;
struct Failure {std::uint32_t code;};
constexpr std::uint32_t nm_file_not_found=18,nm_out_of_memory=19,nm_not_locked=23,nm_out_of_range=24,nm_lock_nesting=25,
    nm_filter_invalid=57,nm_invalid_parameter=76,nm_read_error=77,nm_write_error=78,nm_path_not_found=84,nm_windows_error=85,
    nm_not_supported=90,nm_reg_failed=120,nm_not_initialized=135,nm_blob_not_initialized=1000,nm_invalid_blob=1001,nm_uplevel_blob=1002,
    nm_entry_missing=1004,nm_ambiguous=1005,nm_owner_missing=1006,nm_category_missing=1007,nm_conversion=1010,nm_illegal_trigger=1011,
    nm_class_not_registered=1015,nm_rpc_remote_failure=1017,nm_no_npps=3016,nm_no_npp_selected=3018,nm_no_npp_dlls=3020;
constexpr std::uint32_t lock_nesting_limit=1024,query_limit=64,initial_restart_key=0xffffffffU,marshal_version=1;
constexpr std::size_t text_limit=1U<<20,marshal_limit=64U<<20,table_limit=4096,command_line_size=260;
constexpr std::uint64_t classes_root32=0x80000000ULL,classes_root64=0xFFFFFFFF80000000ULL;
constexpr char npp_owner[]="NPP";

char lower(char c){return c>='A' && c<='Z'?static_cast<char>(c-'A'+'a'):c;}
bool same(std::string_view a,std::string_view b){
    if(a.size()!=b.size())return false;
    for(std::size_t i=0;i<a.size();++i)if(lower(a[i])!=lower(b[i]))return false;
    return true;
}
std::string_view trim(std::string_view text){
    while(!text.empty() && (text.front()==' ' || text.front()=='\t'))text.remove_prefix(1);
    while(!text.empty() && (text.back()==' ' || text.back()=='\t'))text.remove_suffix(1);
    return text;
}
int hex_digit(char c){return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;}
std::string hex(std::span<const std::uint8_t> bytes){
    static constexpr char digits[]="0123456789ABCDEF";std::string out;out.reserve(bytes.size()*2);
    for(const auto b:bytes){out.push_back(digits[b>>4]);out.push_back(digits[b&15]);}
    return out;
}
std::optional<Bytes> unhex(std::string_view text,std::size_t size){
    text=trim(text);if(text.size()!=size*2)return std::nullopt;Bytes out(size);
    for(std::size_t i=0;i<size;++i){const int h=hex_digit(text[2*i]),l=hex_digit(text[2*i+1]);if(h<0 || l<0)return std::nullopt;out[i]=static_cast<std::uint8_t>(h<<4|l);}
    return out;
}
std::optional<std::uint64_t> parse_number(std::string_view text,std::uint64_t maximum,bool allow_hex){
    text=trim(text);unsigned base=10;
    if(allow_hex && text.size()>2 && text[0]=='0' && (text[1]=='x' || text[1]=='X')){base=16;text.remove_prefix(2);}
    if(text.empty())return std::nullopt;std::uint64_t value=0;
    for(const char c:text){
        const int d=base==16?hex_digit(c):c>='0' && c<='9'?c-'0':-1;if(d<0)return std::nullopt;
        if(value>(maximum-static_cast<std::uint64_t>(d))/base)return std::nullopt;value=value*base+static_cast<std::uint64_t>(d);
    }
    return value;
}
std::optional<std::uint32_t> parse_dword(std::string_view text){
    const auto v=parse_number(text,UINT32_MAX,true);if(!v)return std::nullopt;return static_cast<std::uint32_t>(*v);
}
std::optional<bool> parse_bool(std::string_view text){
    text=trim(text);
    if(same(text,"TRUE") || same(text,"YES") || text=="1")return true;
    if(same(text,"FALSE") || same(text,"NO") || text=="0")return false;
    return std::nullopt;
}
std::optional<Bytes> parse_mac(std::string_view text){
    std::string digits;for(const char c:text)if(c!='-' && c!=':' && c!=' ')digits.push_back(c);
    return unhex(digits,6);
}
// CLSID 位元組（記憶體順序）與 {XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX} 文字
constexpr std::array<unsigned,16> guid_order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
std::string clsid_text(std::span<const std::uint8_t> id){
    static constexpr char digits[]="0123456789ABCDEF";std::string text="{";
    for(unsigned i=0;i<16;++i){
        if(i==4 || i==6 || i==8 || i==10)text.push_back('-');
        const auto v=id[guid_order[i]];text.push_back(digits[v>>4]);text.push_back(digits[v&15]);
    }
    return text+"}";
}
std::optional<Bytes> parse_clsid(std::string_view text){
    text=trim(text);if(text.size()==38 && text.front()=='{' && text.back()=='}')text=text.substr(1,36);
    if(text.size()!=36 || text[8]!='-' || text[13]!='-' || text[18]!='-' || text[23]!='-')return std::nullopt;
    std::string digits;for(const char c:text)if(c!='-')digits.push_back(c);
    const auto raw=unhex(digits,16);if(!raw)return std::nullopt;
    Bytes id(16);for(unsigned i=0;i<16;++i)id[guid_order[i]]=(*raw)[i];
    return id;
}
// 分割文字（不移除空項目）
std::vector<std::string_view> split(std::string_view text,char separator){
    std::vector<std::string_view> parts;std::size_t start=0;
    for(;;){const auto at=text.find(separator,start);parts.push_back(text.substr(start,at==std::string_view::npos?std::string_view::npos:at-start));
        if(at==std::string_view::npos)break;start=at+1;}
    return parts;
}

constexpr std::array<std::pair<std::uint32_t,std::string_view>,5> mac_names{{{1,"ETHERNET"},{2,"TOKENRING"},{3,"FDDI"},{4,"ATM"},{5,"IP/1394"}}};
std::string mac_type_text(std::uint32_t type){
    for(const auto& [value,text]:mac_names)if(value==type)return std::string(text);
    return std::to_string(type);
}
std::optional<std::uint32_t> parse_mac_type(std::string_view text){
    for(const auto& [value,name]:mac_names)if(same(trim(text),name))return value;
    const auto number=parse_number(text,UINT32_MAX,false);if(!number)return std::nullopt;return static_cast<std::uint32_t>(*number);
}

// x86／x64 結構版面（netmon.h；x86 的 PATTERNMATCH 以後為 1 位元組對齊）
struct Layout {
    bool x86;
    std::uint64_t pattern_size()const{return x86?27:28;}
    std::uint64_t port_at()const{return x86?5:6;}
    std::uint64_t offset_at()const{return x86?7:8;}
    std::uint64_t length_at()const{return x86?9:10;}
    std::uint64_t bytes_at()const{return x86?11:12;}
    std::uint64_t and_size()const{return 4+4*pattern_size();}
    std::uint64_t expression_size()const{return 4+4*and_size();}
    std::uint64_t trigger_flags_at()const{return x86?6:8;}
    std::uint64_t trigger_pattern_at()const{return x86?10:12;}
    std::uint64_t trigger_buffer_at()const{return trigger_pattern_at()+pattern_size();}
    std::uint64_t trigger_command_at()const{return trigger_buffer_at()+8;}
    std::uint64_t trigger_size()const{return trigger_command_at()+command_line_size;}
    std::uint64_t info_at(unsigned field)const{return (x86?26U:28U)+4U*field;} // LinkSpeed、MacType、MaxFrameSize、Flags、TimestampScaleFactor
    std::uint64_t node_at()const{return x86?46:48;}
    std::uint64_t pmode_at()const{return x86?78:80;}
    std::uint64_t comment_at()const{return x86?82:84;}
    std::uint64_t info_size()const{return x86?114:116;}
};
constexpr std::uint64_t pair_size=36,address_table_size=8+8*pair_size;

struct Pattern {std::uint32_t flags{};std::uint8_t basis{};std::uint16_t port{},offset{},length{};std::array<std::uint8_t,16> bytes{};};
std::string pattern_text(const Pattern& p){
    char head[64];std::snprintf(head,sizeof(head),"%08X %u %04X %u %u ",p.flags,p.basis,p.port,p.offset,p.length);
    return head+hex(p.bytes);
}
bool pattern_valid(const Pattern& p){return p.length<=16 && p.basis<=4;}
std::optional<Pattern> parse_pattern(std::string_view text){
    const auto fields=split(trim(text),' ');if(fields.size()!=6)return std::nullopt;
    Pattern p;const auto flags=unhex(fields[0],4),port=unhex(fields[2],2),bytes=unhex(fields[5],16);
    const auto basis=parse_number(fields[1],255,false),offset=parse_number(fields[3],65535,false),length=parse_number(fields[4],65535,false);
    if(!flags || !port || !bytes || !basis || !offset || !length)return std::nullopt;
    p.flags=static_cast<std::uint32_t>((*flags)[0])<<24|static_cast<std::uint32_t>((*flags)[1])<<16|static_cast<std::uint32_t>((*flags)[2])<<8|(*flags)[3];
    p.port=static_cast<std::uint16_t>((*port)[0]<<8|(*port)[1]);p.basis=static_cast<std::uint8_t>(*basis);
    p.offset=static_cast<std::uint16_t>(*offset);p.length=static_cast<std::uint16_t>(*length);std::copy(bytes->begin(),bytes->end(),p.bytes.begin());
    if(!pattern_valid(p))return std::nullopt;
    return p;
}
using Expression=std::vector<std::vector<Pattern>>;
std::string expression_text(const Expression& e){
    std::string text="OR(";
    for(std::size_t i=0;i<e.size();++i){
        if(i)text+=",";text+="AND(";
        for(std::size_t k=0;k<e[i].size();++k){if(k)text+=";";text+=pattern_text(e[i][k]);}
        text+=")";
    }
    return text+")";
}
std::optional<Expression> parse_expression(std::string_view text){
    text=trim(text);if(text.size()<4 || !same(text.substr(0,3),"OR(") || text.back()!=')')return std::nullopt;
    text=text.substr(3,text.size()-4);Expression e;if(trim(text).empty())return e;
    for(auto part:split(text,',')){
        part=trim(part);if(part.size()<5 || !same(part.substr(0,4),"AND(") || part.back()!=')')return std::nullopt;
        part=part.substr(4,part.size()-5);std::vector<Pattern> patterns;
        if(!trim(part).empty())for(const auto item:split(part,';')){const auto p=parse_pattern(item);if(!p)return std::nullopt;patterns.push_back(*p);}
        if(patterns.size()>4)return std::nullopt;e.push_back(std::move(patterns));
    }
    if(e.size()>4)return std::nullopt;
    return e;
}
struct Trigger {std::uint32_t active{},flags{},buffer{},reserved{};std::uint8_t type{},action{};Pattern pattern;std::string command;};
bool trigger_valid(const Trigger& t){
    if(!pattern_valid(t.pattern) || t.command.size()>=command_line_size)return false;
    if(!t.active)return true;
    const bool pattern=t.type==1 || t.type==3 || t.type==4,buffer=t.type>=2;
    return t.type>=1 && t.type<=4 && (t.action==0 || t.action==2 || t.action==3) && (!buffer || t.buffer<=3) && (!pattern || t.pattern.length>0);
}
std::string trigger_text(const Trigger& t){
    char head[96];std::snprintf(head,sizeof(head),"%u;%u;%u;%08X;%u;%u;",t.active,t.type,t.action,t.flags,t.buffer,t.reserved);
    return head+pattern_text(t.pattern)+";"+t.command;
}
std::optional<Trigger> parse_trigger(std::string_view text){
    std::vector<std::string_view> fields;std::size_t start=0;
    for(unsigned i=0;i<7;++i){const auto at=text.find(';',start);if(at==std::string_view::npos)return std::nullopt;fields.push_back(text.substr(start,at-start));start=at+1;}
    Trigger t;const auto active=parse_number(fields[0],UINT32_MAX,false),type=parse_number(fields[1],255,false),action=parse_number(fields[2],255,false);
    const auto flags=unhex(fields[3],4);
    const auto buffer=parse_number(fields[4],UINT32_MAX,false),reserved=parse_number(fields[5],UINT32_MAX,false);
    const auto pattern=parse_pattern(fields[6]);
    if(!active || !type || !action || !flags || !buffer || !reserved || !pattern)return std::nullopt;
    t.active=static_cast<std::uint32_t>(*active);t.type=static_cast<std::uint8_t>(*type);t.action=static_cast<std::uint8_t>(*action);
    t.flags=static_cast<std::uint32_t>((*flags)[0])<<24|static_cast<std::uint32_t>((*flags)[1])<<16|static_cast<std::uint32_t>((*flags)[2])<<8|(*flags)[3];
    t.buffer=static_cast<std::uint32_t>(*buffer);t.reserved=static_cast<std::uint32_t>(*reserved);t.pattern=*pattern;t.command=std::string(text.substr(start));
    if(!trigger_valid(t))return std::nullopt;
    return t;
}

// 每個入口中 HBLOB 參數的位置（LockBlob 的等待閘門用）；-1 為沒有
std::array<int,2> handle_slots(std::string_view name){
    static constexpr std::array<std::pair<std::string_view,std::array<int,2>>,14> special{{
        {"MergeBlob",{0,1}},{"FilterNPPBlob",{0,1}},{"GetNPPAddressFilterFromBlob",{0,2}},{"SetNPPPatternFilterInBlob",{0,2}},
        {"GetNPPPatternFilterFromBlob",{0,2}},{"SetNPPTriggerInBlob",{0,2}},{"GetNPPTriggerFromBlob",{0,2}},{"SetNPPEtypeSapFilter",{0,6}},
        {"GetNPPEtypeSapFilter",{0,6}},{"FindUnknownBlobCategories",{0,3}},{"FindUnknownBlobTags",{0,4}},{"RegCreateBlobKey",{2,-1}},
        {"UnlockBlob",{-1,-1}},{"GetNPPBlobFromUI",{-1,-1}}}};
    for(const auto& [entry,slots]:special)if(entry==name)return slots;
    static constexpr std::array<std::string_view,23> first{"DestroyBlob","LockBlob","DuplicateBlob","WriteBlobToFile","SetStringInBlob",
        "GetStringFromBlob","GetStringsFromBlob","RemoveFromBlob","SetDwordInBlob","GetDwordFromBlob","SetBoolInBlob","GetBoolFromBlob",
        "SetMacAddressInBlob","GetMacAddressFromBlob","SetClassIDInBlob","GetClassIDFromBlob","SetNetworkInfoInBlob","GetNetworkInfoFromBlob",
        "GetNPPMacTypeAsNumber","IsRemoteNPP","MarshalBlob","CreateNPPInterface","SetNPPAddressFilterInBlob"};
    if(std::find(first.begin(),first.end(),name)!=first.end())return {0,-1};
    return {-1,-1};
}

Bytes marshal(const NppState::Blob& b){
    Bytes out{'N','M','B','L'};
    const auto put=[&](std::uint32_t v){for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(v>>(8*i)));};
    put(marshal_version);put(static_cast<std::uint32_t>(b.entries.size()));
    for(const auto& e:b.entries)for(const auto* text:{&e.owner,&e.category,&e.tag,&e.value}){
        put(static_cast<std::uint32_t>(text->size()));out.insert(out.end(),text->begin(),text->end());
        if(out.size()>marshal_limit)throw Failure{nm_out_of_memory};
    }
    return out;
}
std::vector<NppState::Entry> unmarshal(std::span<const std::uint8_t> bytes){
    std::size_t at=0;
    const auto take=[&](std::size_t n){if(n>bytes.size()-at)throw Failure{nm_invalid_blob};const auto p=bytes.subspan(at,n);at+=n;return p;};
    const auto get=[&]{const auto p=take(4);return static_cast<std::uint32_t>(p[0])|static_cast<std::uint32_t>(p[1])<<8|static_cast<std::uint32_t>(p[2])<<16|static_cast<std::uint32_t>(p[3])<<24;};
    const auto magic=take(4);if(magic[0]!='N' || magic[1]!='M' || magic[2]!='B' || magic[3]!='L')throw Failure{nm_invalid_blob};
    const auto version=get();if(!version)throw Failure{nm_invalid_blob};if(version>marshal_version)throw Failure{nm_uplevel_blob};
    const auto count=get();if(count>(bytes.size()-at)/16)throw Failure{nm_invalid_blob};
    std::vector<NppState::Entry> entries;entries.reserve(count);
    for(std::uint32_t i=0;i<count;++i){
        NppState::Entry e;
        for(auto* text:{&e.owner,&e.category,&e.tag,&e.value}){
            const auto p=take(get());text->assign(p.begin(),p.end());
            if(text->find('\0')!=std::string::npos)throw Failure{nm_invalid_blob};
        }
        entries.push_back(std::move(e));
    }
    if(at!=bytes.size())throw Failure{nm_invalid_blob};
    return entries;
}

std::uint32_t npp_hresult(std::uint32_t hr,bool remote){
    if(!(hr&0x80000000U))return 0;
    switch(hr){
    case 0x80040154U:return nm_class_not_registered; // REGDB_E_CLASSNOTREG
    case 0x8007000EU:return nm_out_of_memory;
    case 0x80004002U:return nm_not_supported;        // E_NOINTERFACE
    case 0x800401F0U:return nm_not_initialized;      // CO_E_NOTINITIALIZED
    default:return remote?nm_rpc_remote_failure:nm_windows_error;
    }
}
}

std::span<const WindowsServiceDescriptor> npptools_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"npptools.dll","CreateBlob",1,0,0,0,true},{"npptools.dll","DestroyBlob",1,0,0,0,true},
        {"npptools.dll","LockBlob",1,0,0,0,true},{"npptools.dll","UnlockBlob",1,0,0,0,true},
        {"npptools.dll","DuplicateBlob",2,0,0,0,true},{"npptools.dll","MergeBlob",2,0,0,0,true},
        {"npptools.dll","WriteBlobToFile",2,0,0,0,true},{"npptools.dll","ReadBlobFromFile",2,0,0,0,true},
        {"npptools.dll","RegCreateBlobKey",3,0,0,0,true},{"npptools.dll","RegOpenBlobKey",3,0,0,0,true},
        {"npptools.dll","MarshalBlob",3,0,0,0,true},{"npptools.dll","UnMarshalBlob",3,0,0,0x2,true},
        {"npptools.dll","SetStringInBlob",5,0,0,0,true},{"npptools.dll","GetStringFromBlob",5,0,0,0,true},
        {"npptools.dll","GetStringsFromBlob",9,0,0,0,true},{"npptools.dll","RemoveFromBlob",4,0,0,0,true},
        {"npptools.dll","FindUnknownBlobCategories",4,0,0,0,true},{"npptools.dll","FindUnknownBlobTags",5,0,0,0,true},
        {"npptools.dll","SetDwordInBlob",5,0,0,0x10,true},{"npptools.dll","GetDwordFromBlob",5,0,0,0,true},
        {"npptools.dll","SetBoolInBlob",5,0,0,0x10,true},{"npptools.dll","GetBoolFromBlob",5,0,0,0,true},
        {"npptools.dll","SetMacAddressInBlob",5,0,0,0,true},{"npptools.dll","GetMacAddressFromBlob",5,0,0,0,true},
        {"npptools.dll","SetClassIDInBlob",5,0,0,0,true},{"npptools.dll","GetClassIDFromBlob",5,0,0,0,true},
        {"npptools.dll","SetNetworkInfoInBlob",2,0,0,0,true},{"npptools.dll","GetNetworkInfoFromBlob",2,0,0,0,true},
        {"npptools.dll","GetNPPMacTypeAsNumber",2,0,0,0,true},{"npptools.dll","IsRemoteNPP",1,0,0,0,true},
        {"npptools.dll","CreateNPPInterface",3,0,0,0,true},{"npptools.dll","GetNPPBlobTable",2,0,0,0,true},
        {"npptools.dll","GetNPPBlobFromUI",3,0,0,0,true},{"npptools.dll","SelectNPPBlobFromTable",3,0,0,0,true},
        {"npptools.dll","FilterNPPBlob",2,0,0,0,true},
        {"npptools.dll","SetNPPAddressFilterInBlob",2,0,0,0,true},{"npptools.dll","GetNPPAddressFilterFromBlob",3,0,0,0,true},
        {"npptools.dll","SetNPPPatternFilterInBlob",3,0,0,0,true},{"npptools.dll","GetNPPPatternFilterFromBlob",3,0,0,0,true},
        {"npptools.dll","SetNPPTriggerInBlob",3,0,0,0,true},{"npptools.dll","GetNPPTriggerFromBlob",3,0,0,0,true},
        {"npptools.dll","SetNPPEtypeSapFilter",7,0,0,0x26,true},{"npptools.dll","GetNPPEtypeSapFilter",7,0,0,0,true},
        {"npptools.dll","RaiseNMEvent",7,0,0,0x4e,true},{"npptools.dll","FindOneOf",2,0,0,0,true},
        {"npptools.dll","recursiveDeleteKey",2,0,0,0,true},{"npptools.dll","SubkeyExists",2,0,0,0,true},
        {"npptools.dll","setKeyAndValue",4,0,0,0,true},
    };
    return rows;
}

// 鎖定的執行緒已結束（或正在終止）：執行緒結束後紀錄仍留在 threads_.items（狀態改為 Exited），不能只看是否存在。
bool WindowsServices::npptools_lock_released(std::uint64_t thread) const{
    const auto found=threads_.items.find(thread);
    return found==threads_.items.end() || found->second.status==ThreadStatus::Exited || found->second.terminating;
}
// 有其他（仍存在的）執行緒鎖定了這次呼叫用到的 BLOB；鎖定的執行緒已結束時順便解除鎖定。
// 呼叫框架在協程第一次 co_await 之前建立，等待與實際操作共用同一個框架。
bool WindowsServices::npptools_blocked(const WindowsCall& arg,std::string_view symbol){
    if(!npptools_)return false;
    const auto slots=handle_slots(symbol);if(slots[0]<0)return false;
    const std::uint64_t mask=x86_?0xffffffffULL:~0ULL;
    for(const int slot:slots){
        if(slot<0)continue;
        const auto found=npptools_->blobs.find(arg(static_cast<unsigned>(slot))&mask);
        if(found==npptools_->blobs.end() || !found->second.lock_thread || found->second.lock_thread==threads_.current)continue;
        if(npptools_lock_released(found->second.lock_thread)){found->second.lock_thread=0;found->second.lock_depth=0;continue;}
        return true;
    }
    return false;
}

std::optional<std::uint32_t> WindowsServices::invoke_npptools(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!npptools_)npptools_=std::make_shared<NppState>();
    const std::string_view name=service.symbol;
    const bool interactive=name=="SelectNPPBlobFromTable" || name=="CreateNPPInterface";
    if(!service_callback::completed(this,threads_.current,service.symbol,state) && !interactive){
        const WindowsCall arg(state,memory,service);
        if(!npptools_blocked(arg,name))return npptools_operation(state,memory,arg,name);
    }
    return nested_continuation(state,memory,service.symbol,[this,service,interactive](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        // 等其他執行緒解除鎖定（LockBlob）；每次檢查之間讓出 1 ms。
        while(npptools_blocked(call,service.symbol))(void)co_await service_callback::call(resolve("kernel32.dll","Sleep").value,{1});
        if(!interactive)co_return npptools_operation(s,m,call,service.symbol);
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const std::uint64_t mask=x86_?0xffffffffULL:~0ULL;
        const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        std::uint32_t result=0;
        try{
            GuestScratch scratch(*this,m,s);
            auto& state_=*npptools_;
            const auto label_of=[&](std::uint64_t handle,std::size_t index){
                const auto found=state_.blobs.find(handle);
                if(found!=state_.blobs.end())
                    for(const auto& [category,tag]:std::array<std::pair<std::string_view,std::string_view>,5>{{{"Location","Friendly Name"},
                            {"Location","Connection Name"},{"Location","Name"},{"NetworkInfo","Comment"},{"NetworkInfo","NodeName"}}})
                        for(const auto& e:found->second.entries)
                            if(same(e.owner,npp_owner) && same(e.category,category) && same(e.tag,tag) && !e.value.empty())
                                return ansi_to_utf16_lossy(std::string_view{e.value}.substr(0,ansi_prefix_length(e.value,255))); // 對話框標籤上限 4096 字元
                return u"NPP "+utf8_to_utf16(std::to_string(index+1));
            };
            if(service.symbol==std::string_view{"SelectNPPBlobFromTable"}){
                // (hwnd, pBlobTable, phBlob)
                const auto table=call(1),out=call(2);if(!table || !out)throw Failure{nm_invalid_parameter};
                m.check(GuestAddress{out},unit,Access::Write);m.store(GuestAddress{out},bits,0);
                const auto count=static_cast<std::uint32_t>(m.load(GuestAddress{table},32));if(count>table_limit)throw Failure{nm_invalid_parameter};
                if(!count)throw Failure{nm_no_npps};
                std::vector<std::uint64_t> handles;std::u16string labels;
                for(std::uint32_t i=0;i<count;++i){
                    const auto handle=m.load(GuestAddress{table+unit+std::uint64_t{i}*unit},bits)&mask;
                    handles.push_back(handle);labels+=label_of(handle,i);labels.push_back(0);
                }
                // 對話框的失敗條件（擁有者無效、無原生 GUI、標籤過長）都在呼叫前排除，回 0 只代表使用者取消。
                if(!native_gui_ || !dialog_owner(call(0)).has_value())throw Failure{nm_windows_error};
                const auto title=scratch.text(u"選取網路監視提供者"),prompt=scratch.text(u"選取要使用的網路介面（NPP）："),list=scratch.text(labels);
                if(!title || !prompt || !list)throw Failure{nm_out_of_memory};
                const auto index=(co_await service_callback::call_value(resolve("internal-selection","SelectionDialog").value,{call(0),title,prompt,list,count}))&mask;
                if(!index || index>count)throw Failure{nm_no_npp_selected};
                m.store(GuestAddress{out},bits,handles[static_cast<std::size_t>(index-1)]);
            }else{
                // CreateNPPInterface(hBlob, iid, ppvObject)
                const auto iid=call(1),out=call(2);if(!iid || !out)throw Failure{nm_invalid_parameter};
                m.check(GuestAddress{out},unit,Access::Write);m.store(GuestAddress{out},bits,0);
                const auto handle=call(0)&mask;if(!handle)throw Failure{nm_blob_not_initialized};
                const auto found=state_.blobs.find(handle);if(found==state_.blobs.end())throw Failure{nm_invalid_blob};
                const auto value=[&](std::string_view category,std::string_view tag)->std::string{
                    bool owner=false,listed=false;
                    for(const auto& e:found->second.entries){
                        if(!same(e.owner,npp_owner))continue;owner=true;if(!same(e.category,category))continue;listed=true;
                        if(same(e.tag,tag))return e.value;
                    }
                    throw Failure{!owner?nm_owner_missing:!listed?nm_category_missing:nm_entry_missing};
                };
                const bool remote=npptools_remote(s,m,handle);
                const auto id=parse_clsid(value(remote?"Remote":"Location","ClassID"));if(!id)throw Failure{nm_conversion};
                const auto clsid=scratch.allocate(16);if(!clsid)throw Failure{nm_out_of_memory};m.write(GuestAddress{clsid},*id);
                std::uint32_t hr;
                if(!remote){
                    hr=static_cast<std::uint32_t>(co_await service_callback::call(resolve("ole32.dll","CoCreateInstance").value,{clsid,0,0x5,iid,out}));
                }else{
                    // COSERVERINFO｛dwReserved1, pwszName, pAuthInfo, dwReserved2｝與 MULTI_QI｛pIID, pItf, hr｝
                    auto computer=value("Remote","RemoteComputer");while(computer.starts_with("\\"))computer.erase(0,1);
                    const auto server=scratch.text(ansi_to_utf16_lossy(computer)),info=scratch.allocate(4*unit),query=scratch.allocate(3*unit);
                    if(!server || !info || !query)throw Failure{nm_out_of_memory};
                    m.store(GuestAddress{info+unit},bits,server);m.store(GuestAddress{query},bits,iid);
                    hr=static_cast<std::uint32_t>(co_await service_callback::call(resolve("ole32.dll","CoCreateInstanceEx").value,{clsid,0,0x10,info,1,query}));
                    if(!(hr&0x80000000U))hr=static_cast<std::uint32_t>(m.load(GuestAddress{query+2*unit},32));
                    if(!(hr&0x80000000U))m.store(GuestAddress{out},bits,m.load(GuestAddress{query+unit},bits));
                }
                result=npp_hresult(hr,remote);
            }
        }catch(const Failure& f){result=f.code;}
        catch(const MemoryFault&){result=nm_invalid_parameter;}
        catch(const HostCallFault&){result=nm_invalid_parameter;}
        catch(const std::bad_alloc&){result=nm_out_of_memory;}
        co_return finish(result);
    });
}

// NPP:Remote 類別存在，且 RemoteComputer（去掉開頭的 \）不是本機電腦名稱
bool WindowsServices::npptools_remote(GuestState& state,GuestMemory& memory,std::uint64_t handle){
    if(!npptools_)return false;
    const auto found=npptools_->blobs.find(handle);if(found==npptools_->blobs.end())return false;
    bool remote=false;std::optional<std::string> computer;
    for(const auto& e:found->second.entries){
        if(!same(e.owner,npp_owner) || !same(e.category,"Remote"))continue;remote=true;
        if(same(e.tag,"RemoteComputer"))computer=e.value;
    }
    if(!remote || !computer)return remote;
    while(computer->starts_with("\\"))computer->erase(0,1);
    GuestScratch scratch(*this,memory,state);
    const auto buffer=scratch.allocate(2*64),size=scratch.allocate(4);if(!buffer || !size)return true;
    memory.store(GuestAddress{size},32,64);
    if(!nested_service(state,memory,"kernel32.dll","GetComputerNameW",{buffer,size}))return true;
    const auto local=utf16_to_ansi(read_utf16_truncated(memory,GuestAddress{buffer},64));
    return !same(*computer,local);
}

std::optional<std::uint32_t> WindowsServices::npptools_operation(GuestState& state,GuestMemory& memory,const WindowsCall& arg,std::string_view name){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const std::uint64_t mask=x86_?0xffffffffULL:~0ULL;
    const Layout layout{x86_};
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    auto& s=*npptools_;
    const bool boolean=name=="FilterNPPBlob" || name=="IsRemoteNPP" || name=="RaiseNMEvent" || name=="SubkeyExists" || name=="setKeyAndValue";
    const bool pointer=name=="FindOneOf",win32=name=="recursiveDeleteKey";
    const auto load=[&](std::uint64_t p){return memory.load(GuestAddress{p},bits)&mask;};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto load16=[&](std::uint64_t p){return static_cast<std::uint16_t>(memory.load(GuestAddress{p},16));};
    const auto load8=[&](std::uint64_t p){return static_cast<std::uint8_t>(memory.load(GuestAddress{p},8));};
    const auto store=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v&mask);};
    const auto store32=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},32,v&0xffffffffU);};
    const auto store16=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},16,v&0xffffU);};
    const auto store8=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},8,v&0xffU);};
    const auto output=[&](std::uint64_t p,std::uint64_t size){if(!p)throw Failure{nm_invalid_parameter};memory.check(GuestAddress{p},size,Access::Write);};
    const auto read_bytes=[&](std::uint64_t p,std::size_t size){Bytes out(size);if(size)memory.read(GuestAddress{p},out);return out;};
    const auto zero=[&](std::uint64_t p,std::size_t size){memory.write(GuestAddress{p},Bytes(size,0));};
    const auto text=[&](std::uint64_t p){if(!p)throw Failure{nm_invalid_parameter};return read_ansi(memory,p,text_limit);};
    const auto optional_text=[&](std::uint64_t p)->std::optional<std::string>{if(!p)return std::nullopt;return read_ansi(memory,p,text_limit);};
    const auto fixed_text=[&](std::uint64_t p,std::size_t size){Bytes raw=read_bytes(p,size);const auto end=std::find(raw.begin(),raw.end(),0);return std::string(raw.begin(),end);};

    // BLOB 與項目
    const auto blob_at=[&](std::uint64_t handle)->NppState::Blob&{
        handle&=mask;if(!handle)throw Failure{nm_blob_not_initialized};
        const auto found=s.blobs.find(handle);if(found==s.blobs.end())throw Failure{nm_invalid_blob};
        return found->second;};
    const auto drop_copy=[&](NppState::Entry& e){if(e.copy){(void)free_heap(memory,e.copy,state);e.copy=0;}};
    const auto entry_copy=[&](NppState::Entry& e)->std::uint64_t{
        if(e.copy)return e.copy;
        Bytes all;for(const auto* part:{&e.owner,&e.category,&e.tag,&e.value}){all.insert(all.end(),part->begin(),part->end());all.push_back(0);}
        const auto a=allocate_heap(memory,all.size());if(!a)throw Failure{nm_out_of_memory};memory.write(GuestAddress{a},all);e.copy=a;return a;};
    const auto create_blob=[&](std::vector<NppState::Entry> entries)->std::uint64_t{
        const auto handle=allocate_heap(memory,16);if(!handle)throw Failure{nm_out_of_memory};
        NppState::Blob b;for(auto& e:entries){e.serial=b.next_serial++;e.copy=0;b.entries.push_back(std::move(e));}
        s.blobs[handle]=std::move(b);return handle;};
    const auto lookup=[&](NppState::Blob& b,std::string_view o,std::string_view c,std::string_view t)->NppState::Entry&{
        bool owner=false,category=false;
        for(auto& e:b.entries){
            if(!same(e.owner,o))continue;owner=true;if(!same(e.category,c))continue;category=true;
            if(same(e.tag,t))return e;
        }
        throw Failure{!owner?nm_owner_missing:!category?nm_category_missing:nm_entry_missing};};
    const auto find_value=[&](NppState::Blob& b,std::string_view c,std::string_view t)->const std::string*{
        for(const auto& e:b.entries)if(same(e.owner,npp_owner) && same(e.category,c) && same(e.tag,t))return &e.value;
        return nullptr;};
    const auto set_entry=[&](NppState::Blob& b,std::string o,std::string c,std::string t,std::string v){
        for(auto& e:b.entries)if(same(e.owner,o) && same(e.category,c) && same(e.tag,t)){if(e.value!=v){drop_copy(e);e.value=std::move(v);}return;}
        b.entries.push_back({std::move(o),std::move(c),std::move(t),std::move(v),b.next_serial++,0});};
    const auto set_npp=[&](NppState::Blob& b,std::string_view c,std::string_view t,std::string v){set_entry(b,npp_owner,std::string(c),std::string(t),std::move(v));};
    // 錯誤 BLOB（可為 NULL 或不是本模組的控制代碼，此時不記錄）
    const auto report=[&](std::uint64_t handle,std::string_view c,std::string_view t,std::string v){
        const auto found=s.blobs.find(handle&mask);if(found!=s.blobs.end())set_entry(found->second,npp_owner,std::string(c),std::string(t),std::move(v));};
    const auto names=[&](unsigned first){return std::array<std::string,3>{text(arg(first)),text(arg(first+1)),text(arg(first+2))};};
    const auto get_value=[&](unsigned first)->std::pair<NppState::Entry*,std::string>{
        auto& b=blob_at(arg(0));const auto n=names(first);auto& e=lookup(b,n[0],n[1],n[2]);return {&e,e.value};};
    const auto file_error=[&](bool writing)->std::uint32_t{
        return last_error_==2?nm_file_not_found:last_error_==3?nm_path_not_found:writing?nm_write_error:nm_read_error;};
    const auto read_pattern=[&](std::uint64_t p){
        Pattern pattern;pattern.flags=load32(p);pattern.basis=load8(p+4);pattern.port=load16(p+layout.port_at());
        pattern.offset=load16(p+layout.offset_at());pattern.length=load16(p+layout.length_at());
        const auto raw=read_bytes(p+layout.bytes_at(),16);std::copy(raw.begin(),raw.end(),pattern.bytes.begin());return pattern;};
    const auto write_pattern=[&](std::uint64_t p,const Pattern& pattern){
        store32(p,pattern.flags);store8(p+4,pattern.basis);store16(p+layout.port_at(),pattern.port);store16(p+layout.offset_at(),pattern.offset);
        store16(p+layout.length_at(),pattern.length);memory.write(GuestAddress{p+layout.bytes_at()},Bytes(pattern.bytes.begin(),pattern.bytes.end()));};

    try{
        if(name=="CreateBlob"){output(arg(0),unit);store(arg(0),0);store(arg(0),create_blob({}));return done(0);}
        if(name=="DestroyBlob"){
            auto& b=blob_at(arg(0));for(auto& e:b.entries)drop_copy(e);
            const auto handle=arg(0)&mask;s.blobs.erase(handle);(void)free_heap(memory,handle,state);return done(0);
        }
        if(name=="LockBlob"){
            auto& b=blob_at(arg(0));
            if(b.lock_thread && b.lock_thread!=threads_.current && npptools_lock_released(b.lock_thread)){b.lock_thread=0;b.lock_depth=0;}
            if(b.lock_thread==threads_.current){if(b.lock_depth>=lock_nesting_limit)return done(nm_lock_nesting);++b.lock_depth;return done(0);}
            b.lock_thread=threads_.current;b.lock_depth=1;return done(0); // 其他執行緒持有時已在閘門等待
        }
        if(name=="UnlockBlob"){
            auto& b=blob_at(arg(0));if(!b.lock_thread || b.lock_thread!=threads_.current)return done(nm_not_locked);
            if(!--b.lock_depth)b.lock_thread=0;return done(0);
        }
        if(name=="DuplicateBlob"){
            auto& b=blob_at(arg(0));output(arg(1),unit);store(arg(1),0);
            std::vector<NppState::Entry> copy=b.entries;store(arg(1),create_blob(std::move(copy)));return done(0);
        }
        if(name=="MergeBlob"){
            auto& dst=blob_at(arg(0));auto& src=blob_at(arg(1));if(&dst==&src)return done(0);
            for(const auto& e:src.entries)set_entry(dst,e.owner,e.category,e.tag,e.value);return done(0);
        }
        if(name=="MarshalBlob"){
            auto& b=blob_at(arg(0));output(arg(1),4);output(arg(2),unit);store32(arg(1),0);store(arg(2),0);
            const auto bytes=marshal(b);const auto a=allocate_heap(memory,bytes.size());if(!a)return done(nm_out_of_memory);
            memory.write(GuestAddress{a},bytes);store32(arg(1),bytes.size());store(arg(2),a);return done(0);
        }
        if(name=="UnMarshalBlob"){
            output(arg(0),unit);store(arg(0),0);const auto size=static_cast<std::uint32_t>(arg(1));
            if(size>marshal_limit)return done(nm_invalid_blob);if(size && !arg(2))return done(nm_invalid_parameter);
            const auto bytes=read_bytes(arg(2),size);store(arg(0),create_blob(unmarshal(bytes)));return done(0);
        }
        if(name=="WriteBlobToFile"){
            auto& b=blob_at(arg(0));const auto path=ansi_to_utf16_lossy(text(arg(1)));const auto bytes=marshal(b);
            return done(write_guest_file(state,memory,path,bytes)?0U:file_error(true));
        }
        if(name=="ReadBlobFromFile"){
            output(arg(0),unit);store(arg(0),0);const auto path=ansi_to_utf16_lossy(text(arg(1)));
            const auto bytes=read_guest_file(state,memory,path,12,marshal_limit);
            if(!bytes)return done(last_error_==13?nm_invalid_blob:file_error(false)); // 長度不在格式範圍（ERROR_INVALID_DATA）
            store(arg(0),create_blob(unmarshal(*bytes)));return done(0);
        }
        if(name=="RegCreateBlobKey" || name=="RegOpenBlobKey"){
            // (hkey, szBlobName, hBlob／phBlob)：hkey\szBlobName 的 REG_BINARY 值「Blob」
            const bool create=name=="RegCreateBlobKey";(void)text(arg(1));
            Bytes bytes;if(create)bytes=marshal(blob_at(arg(2)));else{output(arg(2),unit);store(arg(2),0);}
            GuestScratch scratch(*this,memory,state);
            const auto slot=scratch.allocate(8),value=scratch.allocate(8);if(!slot || !value)return done(nm_out_of_memory);
            memory.write(GuestAddress{value},Bytes{'B','l','o','b',0});
            const auto error=create?nested_service(state,memory,"advapi32.dll","RegCreateKeyExA",{arg(0),arg(1),0,0,0,0x20006,0,slot,0})
                                   :nested_service(state,memory,"advapi32.dll","RegOpenKeyExA",{arg(0),arg(1),0,0x20019,slot});
            if(static_cast<std::uint32_t>(error))return done(nm_reg_failed);
            const auto key=load(slot);std::uint32_t result=0;
            if(create){
                const auto data=scratch.allocate(bytes.empty()?1:bytes.size());
                if(!data)result=nm_out_of_memory;
                else{
                    memory.write(GuestAddress{data},bytes);
                    if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegSetValueExA",{key,value,0,3,data,bytes.size()})))result=nm_reg_failed;
                }
            }else{
                const auto type=scratch.allocate(4),size=scratch.allocate(4);
                if(!type || !size)result=nm_out_of_memory;
                else if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegQueryValueExA",{key,value,0,type,0,size})))result=nm_reg_failed;
                else if(load32(type)!=3)result=nm_invalid_blob; // REG_BINARY
                else if(load32(size)>marshal_limit)result=nm_invalid_blob;
                else{
                    const auto length=load32(size);const auto data=scratch.allocate(length?length:1);
                    if(!data)result=nm_out_of_memory;
                    else if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegQueryValueExA",{key,value,0,type,data,size})))result=nm_reg_failed;
                    else{
                        try{store(arg(2),create_blob(unmarshal(read_bytes(data,std::min<std::uint32_t>(load32(size),length)))));}
                        catch(const Failure& f){result=f.code;}
                    }
                }
            }
            (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{key});
            return done(result);
        }
        if(name=="SetStringInBlob"){
            auto& b=blob_at(arg(0));auto n=names(1);auto v=text(arg(4));
            set_entry(b,std::move(n[0]),std::move(n[1]),std::move(n[2]),std::move(v));return done(0);
        }
        if(name=="GetStringFromBlob"){
            output(arg(4),unit);store(arg(4),0);auto [entry,value]=get_value(1);
            const auto copy=entry_copy(*entry);
            store(arg(4),copy+entry->owner.size()+entry->category.size()+entry->tag.size()+3);return done(0);
        }
        if(name=="GetStringsFromBlob"){
            // (hBlob, 擁有者, 類別, 標記, ppOwner, ppCategory, ppTag, ppString, pRestartKey)
            auto& b=blob_at(arg(0));for(unsigned i=4;i<8;++i)output(arg(i),unit);output(arg(8),4);
            for(unsigned i=4;i<8;++i)store(arg(i),0);
            auto key=load32(arg(8));NppState::Query* query=nullptr;
            if(!key || key==initial_restart_key){
                NppState::Query fresh{0,0,optional_text(arg(1)),optional_text(arg(2)),optional_text(arg(3))};
                const auto used=[&](std::uint32_t k){return std::any_of(b.queries.begin(),b.queries.end(),[&](const auto& q){return q.key==k;});};
                do{key=b.next_key++;}while(!key || key==initial_restart_key || used(key));
                fresh.key=key;if(b.queries.size()>=query_limit)b.queries.erase(b.queries.begin());
                b.queries.push_back(std::move(fresh));query=&b.queries.back();
            }else{
                const auto found=std::find_if(b.queries.begin(),b.queries.end(),[&](const auto& q){return q.key==key;});
                if(found==b.queries.end())return done(nm_invalid_parameter);
                query=&*found;
            }
            const auto matches=[&](const NppState::Entry& e){
                return e.serial>query->after && (!query->owner || same(e.owner,*query->owner)) && (!query->category || same(e.category,*query->category)) &&
                       (!query->tag || same(e.tag,*query->tag));};
            const auto entry=std::find_if(b.entries.begin(),b.entries.end(),matches);
            if(entry==b.entries.end()){
                b.queries.erase(b.queries.begin()+(query-b.queries.data()));store32(arg(8),0);return done(nm_entry_missing);
            }
            query->after=entry->serial;const auto copy=entry_copy(*entry);
            const auto category=copy+entry->owner.size()+1,tag=category+entry->category.size()+1,value=tag+entry->tag.size()+1;
            store(arg(4),copy);store(arg(5),category);store(arg(6),tag);store(arg(7),value);store32(arg(8),query->key);return done(0);
        }
        if(name=="RemoveFromBlob"){
            auto& b=blob_at(arg(0));const auto owner=text(arg(1));const auto category=optional_text(arg(2)),tag=optional_text(arg(3));
            if(!category && tag)return done(nm_ambiguous);
            if(tag)(void)lookup(b,owner,*category,*tag); // 不存在時依層級回錯誤
            const auto doomed=[&](const NppState::Entry& e){
                return same(e.owner,owner) && (!category || same(e.category,*category)) && (!tag || same(e.tag,*tag));};
            if(std::none_of(b.entries.begin(),b.entries.end(),doomed)){
                const bool owned=std::any_of(b.entries.begin(),b.entries.end(),[&](const auto& e){return same(e.owner,owner);});
                return done(!owned?nm_owner_missing:nm_category_missing);
            }
            for(auto& e:b.entries)if(doomed(e))drop_copy(e);
            b.entries.erase(std::remove_if(b.entries.begin(),b.entries.end(),doomed),b.entries.end());return done(0);
        }
        if(name=="SetDwordInBlob" || name=="SetBoolInBlob" || name=="SetMacAddressInBlob" || name=="SetClassIDInBlob"){
            auto& b=blob_at(arg(0));auto n=names(1);std::string v;
            if(name=="SetDwordInBlob")v=std::to_string(static_cast<std::uint32_t>(arg(4)));
            else if(name=="SetBoolInBlob")v=static_cast<std::uint32_t>(arg(4))?"TRUE":"FALSE";
            else{
                if(!arg(4))return done(nm_invalid_parameter);
                const auto raw=read_bytes(arg(4),name=="SetMacAddressInBlob"?6:16);v=name=="SetMacAddressInBlob"?hex(raw):clsid_text(raw);
            }
            set_entry(b,std::move(n[0]),std::move(n[1]),std::move(n[2]),std::move(v));return done(0);
        }
        if(name=="GetDwordFromBlob" || name=="GetBoolFromBlob" || name=="GetMacAddressFromBlob" || name=="GetClassIDFromBlob"){
            const bool mac=name=="GetMacAddressFromBlob",clsid=name=="GetClassIDFromBlob";
            output(arg(4),mac?6:clsid?16:4);const auto [entry,value]=get_value(1);(void)entry;
            if(name=="GetDwordFromBlob"){const auto v=parse_dword(value);if(!v)return done(nm_conversion);store32(arg(4),*v);}
            else if(name=="GetBoolFromBlob"){const auto v=parse_bool(value);if(!v)return done(nm_conversion);store32(arg(4),*v?1:0);}
            else{const auto v=mac?parse_mac(value):parse_clsid(value);if(!v)return done(nm_conversion);memory.write(GuestAddress{arg(4)},*v);}
            return done(0);
        }
        if(name=="FindUnknownBlobCategories" || name=="FindUnknownBlobTags"){
            // (hBlob, 擁有者, [類別,] 已知名稱的 NULL 結尾陣列, hUnknownBlob)
            const bool tags=name=="FindUnknownBlobTags";auto& b=blob_at(arg(0));const auto owner=text(arg(1));
            const auto category=tags?std::optional<std::string>{text(arg(2))}:std::nullopt;
            const auto table=arg(tags?3:2);auto& unknown=blob_at(arg(tags?4:3));
            std::vector<std::string> known;
            for(std::size_t i=0;table;++i){
                if(i>=table_limit)return done(nm_invalid_parameter);
                const auto p=load(table+i*unit);if(!p)break;known.push_back(read_ansi(memory,p,text_limit));
            }
            const auto listed=[&](std::string_view n){return std::any_of(known.begin(),known.end(),[&](const auto& k){return same(k,n);});};
            std::vector<NppState::Entry> found;
            for(const auto& e:b.entries){
                if(!same(e.owner,owner) || (category && !same(e.category,*category)))continue;
                if(!listed(tags?e.tag:e.category))found.push_back(e);
            }
            for(const auto& e:found)set_entry(unknown,e.owner,e.category,e.tag,e.value);
            return done(0);
        }
        if(name=="SetNetworkInfoInBlob"){
            auto& b=blob_at(arg(0));const auto p=arg(1);if(!p)return done(nm_invalid_parameter);
            memory.check(GuestAddress{p},layout.info_size(),Access::Read);
            set_npp(b,"NetworkInfo","PermanentAddress",hex(read_bytes(p,6)));
            set_npp(b,"NetworkInfo","CurrentAddress",hex(read_bytes(p+6,6)));
            set_npp(b,"NetworkInfo","OtherAddress",hex(read_bytes(p+12,14)));
            set_npp(b,"NetworkInfo","LinkSpeed",std::to_string(load32(p+layout.info_at(0))));
            set_npp(b,"NetworkInfo","MacType",mac_type_text(load32(p+layout.info_at(1))));
            set_npp(b,"NetworkInfo","MaxFrameSize",std::to_string(load32(p+layout.info_at(2))));
            set_npp(b,"NetworkInfo","Flags",std::to_string(load32(p+layout.info_at(3))));
            set_npp(b,"NetworkInfo","TimeStampScaleFactor",std::to_string(load32(p+layout.info_at(4))));
            set_npp(b,"NetworkInfo","NodeName",fixed_text(p+layout.node_at(),32));
            set_npp(b,"NetworkInfo","PMode",load32(p+layout.pmode_at())?"TRUE":"FALSE");
            set_npp(b,"NetworkInfo","Comment",fixed_text(p+layout.comment_at(),32));
            return done(0);
        }
        if(name=="GetNetworkInfoFromBlob"){
            auto& b=blob_at(arg(0));const auto p=arg(1);output(p,layout.info_size());
            bool owner=false,category=false;
            for(const auto& e:b.entries)if(same(e.owner,npp_owner)){owner=true;if(same(e.category,"NetworkInfo"))category=true;}
            if(!category)return done(owner?nm_category_missing:nm_owner_missing);
            Bytes info(static_cast<std::size_t>(layout.info_size()),0);
            const auto put32=[&](std::uint64_t at,std::uint32_t v){for(unsigned i=0;i<4;++i)info[static_cast<std::size_t>(at)+i]=static_cast<std::uint8_t>(v>>(8*i));};
            // PermanentAddress／CurrentAddress 是 MAC 位址，與 GetMacAddressFromBlob 相同略過 - 與 :；OtherAddress 為 14 位元組十六進位。
            const auto bytes=[&](std::string_view tag,std::size_t at,std::size_t size)->bool{
                const auto* v=find_value(b,"NetworkInfo",tag);if(!v)return true;const auto raw=size==6?parse_mac(*v):unhex(*v,size);if(!raw)return false;
                std::copy(raw->begin(),raw->end(),info.begin()+static_cast<std::ptrdiff_t>(at));return true;};
            const auto number=[&](std::string_view tag,unsigned field,bool mac_type)->bool{
                const auto* v=find_value(b,"NetworkInfo",tag);if(!v)return true;const auto n=mac_type?parse_mac_type(*v):parse_dword(*v);if(!n)return false;
                put32(layout.info_at(field),*n);return true;};
            const auto fixed=[&](std::string_view tag,std::uint64_t at){
                const auto* v=find_value(b,"NetworkInfo",tag);if(!v)return;const auto n=ansi_prefix_length(*v,31);
                std::copy_n(v->begin(),n,info.begin()+static_cast<std::ptrdiff_t>(at));};
            if(!bytes("PermanentAddress",0,6) || !bytes("CurrentAddress",6,6) || !bytes("OtherAddress",12,14) || !number("LinkSpeed",0,false) ||
               !number("MacType",1,true) || !number("MaxFrameSize",2,false) || !number("Flags",3,false) || !number("TimeStampScaleFactor",4,false))
                return done(nm_conversion);
            if(const auto* v=find_value(b,"NetworkInfo","PMode")){const auto flag=parse_bool(*v);if(!flag)return done(nm_conversion);put32(layout.pmode_at(),*flag?1:0);}
            fixed("NodeName",layout.node_at());fixed("Comment",layout.comment_at());
            memory.write(GuestAddress{p},info);return done(0);
        }
        if(name=="GetNPPMacTypeAsNumber"){
            auto& b=blob_at(arg(0));output(arg(1),4);store32(arg(1),0); // MAC_TYPE_UNKNOWN
            const auto* v=find_value(b,"NetworkInfo","MacType");if(!v)return done(0);
            const auto type=parse_mac_type(*v);if(!type)return done(nm_conversion);store32(arg(1),*type);return done(0);
        }
        if(name=="IsRemoteNPP"){(void)blob_at(arg(0));return done(npptools_remote(state,memory,arg(0)&mask)?1:0);}
        if(name=="GetNPPBlobTable"){output(arg(1),unit);store(arg(1),0);return done(nm_no_npp_dlls);}
        if(name=="GetNPPBlobFromUI"){output(arg(2),unit);store(arg(2),0);return done(nm_no_npp_dlls);}
        if(name=="FilterNPPBlob"){
            auto& b=blob_at(arg(0));auto& filter=blob_at(arg(1));
            for(const auto& f:filter.entries)
                if(std::none_of(b.entries.begin(),b.entries.end(),[&](const auto& e){
                       return same(e.owner,f.owner) && same(e.category,f.category) && same(e.tag,f.tag) && same(e.value,f.value);}))
                    return done(0);
            return done(1);
        }
        if(name=="SetNPPAddressFilterInBlob"){
            auto& b=blob_at(arg(0));const auto p=arg(1);if(!p)return done(nm_invalid_parameter);
            const auto count=load32(p),nonmac=load32(p+4);
            if(count>8 || nonmac>count)return done(nm_out_of_range);
            std::string value=std::to_string(nonmac);
            for(std::uint32_t i=0;i<count;++i)value+=";"+hex(read_bytes(p+8+i*pair_size,pair_size));
            set_npp(b,"Config","AddressPair",std::move(value));return done(0);
        }
        if(name=="GetNPPAddressFilterFromBlob"){
            auto& b=blob_at(arg(0));const auto p=arg(1);output(p,address_table_size);
            Bytes table(static_cast<std::size_t>(address_table_size),0);
            if(const auto* v=find_value(b,"Config","AddressPair")){
                const auto parts=split(*v,';');const auto nonmac=parse_number(parts[0],8,false);bool valid=nonmac && parts.size()-1<=8 && *nonmac<=parts.size()-1;
                for(std::size_t i=1;valid && i<parts.size();++i){
                    const auto raw=unhex(parts[i],pair_size);if(!raw){valid=false;break;}
                    std::copy(raw->begin(),raw->end(),table.begin()+static_cast<std::ptrdiff_t>(8+(i-1)*pair_size));
                }
                if(!valid){report(arg(2),"Config","AddressPair",*v);return done(nm_conversion);}
                const auto count=static_cast<std::uint32_t>(parts.size()-1),non=static_cast<std::uint32_t>(*nonmac);
                for(unsigned i=0;i<4;++i){table[i]=static_cast<std::uint8_t>(count>>(8*i));table[4+i]=static_cast<std::uint8_t>(non>>(8*i));}
            }
            memory.write(GuestAddress{p},table);return done(0);
        }
        if(name=="SetNPPPatternFilterInBlob"){
            auto& b=blob_at(arg(0));const auto p=arg(1);if(!p)return done(nm_invalid_parameter);
            const auto ands=load32(p);if(ands>4){report(arg(2),"Config","Pattern","nAndExps "+std::to_string(ands));return done(nm_filter_invalid);}
            Expression e;
            for(std::uint32_t i=0;i<ands;++i){
                const auto at=p+4+i*layout.and_size();const auto count=load32(at);
                if(count>4){report(arg(2),"Config","Pattern","nPatternMatches "+std::to_string(count));return done(nm_filter_invalid);}
                std::vector<Pattern> patterns;
                for(std::uint32_t k=0;k<count;++k){
                    const auto pattern=read_pattern(at+4+k*layout.pattern_size());
                    if(!pattern_valid(pattern)){report(arg(2),"Config","Pattern",pattern_text(pattern));return done(nm_filter_invalid);}
                    patterns.push_back(pattern);
                }
                e.push_back(std::move(patterns));
            }
            set_npp(b,"Config","Pattern",expression_text(e));return done(0);
        }
        if(name=="GetNPPPatternFilterFromBlob"){
            auto& b=blob_at(arg(0));const auto p=arg(1);output(p,layout.expression_size());
            Expression e;
            if(const auto* v=find_value(b,"Config","Pattern")){
                const auto parsed=parse_expression(*v);if(!parsed){report(arg(2),"Config","Pattern",*v);return done(nm_filter_invalid);}
                e=*parsed;
            }
            zero(p,static_cast<std::size_t>(layout.expression_size()));store32(p,e.size());
            for(std::size_t i=0;i<e.size();++i){
                const auto at=p+4+i*layout.and_size();store32(at,e[i].size());
                for(std::size_t k=0;k<e[i].size();++k)write_pattern(at+4+k*layout.pattern_size(),e[i][k]);
            }
            return done(0);
        }
        if(name=="SetNPPTriggerInBlob"){
            auto& b=blob_at(arg(0));const auto p=arg(1);if(!p)return done(nm_invalid_parameter);
            Trigger t;t.active=load32(p);t.type=load8(p+4);t.action=load8(p+5);t.flags=load32(p+layout.trigger_flags_at());
            t.pattern=read_pattern(p+layout.trigger_pattern_at());t.buffer=load32(p+layout.trigger_buffer_at());t.reserved=load32(p+layout.trigger_buffer_at()+4);
            const auto raw=read_bytes(p+layout.trigger_command_at(),command_line_size);const auto end=std::find(raw.begin(),raw.end(),0);
            t.command.assign(raw.begin(),end);
            if(end==raw.end() || !trigger_valid(t)){
                if(end==raw.end())t.command.clear();
                report(arg(2),"Trigger","Trigger",trigger_text(t));return done(nm_illegal_trigger);
            }
            set_entry(b,npp_owner,"Trigger","Trigger",trigger_text(t));return done(0);
        }
        if(name=="GetNPPTriggerFromBlob"){
            auto& b=blob_at(arg(0));const auto p=arg(1);output(p,layout.trigger_size());
            Trigger t;
            if(const auto* v=find_value(b,"Trigger","Trigger")){
                const auto parsed=parse_trigger(*v);if(!parsed){report(arg(2),"Trigger","Trigger",*v);return done(nm_illegal_trigger);}
                t=*parsed;
            }
            zero(p,static_cast<std::size_t>(layout.trigger_size()));
            store32(p,t.active);store8(p+4,t.type);store8(p+5,t.action);store32(p+layout.trigger_flags_at(),t.flags);
            write_pattern(p+layout.trigger_pattern_at(),t.pattern);store32(p+layout.trigger_buffer_at(),t.buffer);store32(p+layout.trigger_buffer_at()+4,t.reserved);
            memory.write(GuestAddress{p+layout.trigger_command_at()},Bytes(t.command.begin(),t.command.end()));
            return done(0);
        }
        if(name=="SetNPPEtypeSapFilter"){
            // (hBlob, nSaps, nEtypes, lpSapTable, lpEtypeTable, FilterFlags, hErrorBlob)
            auto& b=blob_at(arg(0));const auto saps=static_cast<std::uint16_t>(arg(1)),etypes=static_cast<std::uint16_t>(arg(2));
            if((saps && !arg(3)) || (etypes && !arg(4)))return done(nm_invalid_parameter);
            std::string sap_text,etype_text;
            const auto sap_bytes=read_bytes(arg(3),saps);
            for(std::size_t i=0;i<sap_bytes.size();++i){if(i)sap_text+=",";sap_text+=hex(std::span(&sap_bytes[i],1));}
            for(std::uint32_t i=0;i<etypes;++i){
                if(i)etype_text+=",";const auto v=load16(arg(4)+2ULL*i);const std::array<std::uint8_t,2> word{static_cast<std::uint8_t>(v>>8),static_cast<std::uint8_t>(v)};
                etype_text+=hex(word);
            }
            set_npp(b,"Config","Saps",std::move(sap_text));set_npp(b,"Config","Etypes",std::move(etype_text));
            set_npp(b,"Config","FilterFlags",std::to_string(static_cast<std::uint32_t>(arg(5))));return done(0);
        }
        if(name=="GetNPPEtypeSapFilter"){
            // (hBlob, pnSaps, pnEtypes, ppSapTable, ppEtypeTable, pFilterFlags, hErrorBlob)
            auto& b=blob_at(arg(0));output(arg(1),2);output(arg(2),2);output(arg(3),unit);output(arg(4),unit);output(arg(5),4);
            store16(arg(1),0);store16(arg(2),0);store(arg(3),0);store(arg(4),0);store32(arg(5),0);
            const auto list=[&](std::string_view tag,std::size_t width)->std::optional<Bytes>{
                const auto* v=find_value(b,"Config",tag);Bytes out;if(!v || trim(*v).empty())return out;
                const auto parts=split(*v,',');if(parts.size()>65535)return std::nullopt;
                for(const auto part:parts){const auto raw=unhex(part,width);if(!raw)return std::nullopt;out.insert(out.end(),raw->begin(),raw->end());}
                return out;};
            const auto saps=list("Saps",1),etypes=list("Etypes",2);std::uint32_t flags=0;
            bool valid=saps && etypes;std::string_view bad=!saps?"Saps":"Etypes";
            if(valid)if(const auto* v=find_value(b,"Config","FilterFlags")){const auto f=parse_dword(*v);if(f)flags=*f;else{valid=false;bad="FilterFlags";}}
            if(!valid){if(const auto* v=find_value(b,"Config",bad))report(arg(6),"Config",bad,*v);return done(nm_conversion);}
            std::uint64_t sap_table=0,etype_table=0;
            if(!saps->empty()){sap_table=allocate_heap(memory,saps->size());if(!sap_table)return done(nm_out_of_memory);memory.write(GuestAddress{sap_table},*saps);}
            if(!etypes->empty()){
                etype_table=allocate_heap(memory,etypes->size());
                if(!etype_table){if(sap_table)(void)free_heap(memory,sap_table,state);return done(nm_out_of_memory);}
                for(std::size_t i=0;i<etypes->size();i+=2)store16(etype_table+i,static_cast<std::uint16_t>((*etypes)[i]<<8|(*etypes)[i+1]));
            }
            store16(arg(1),saps->size());store16(arg(2),etypes->size()/2);store(arg(3),sap_table);store(arg(4),etype_table);store32(arg(5),flags);
            return done(0);
        }
        if(name=="RaiseNMEvent"){
            // (hInstance, EventType, EventID, nStrings, aInsertStrs, lpvData, dwDataSize)
            GuestScratch scratch(*this,memory,state);std::u16string source=u"Network Monitor";
            if(const auto buffer=scratch.allocate(2*261)){
                const auto length=nested_service(state,memory,"kernel32.dll","GetModuleFileNameW",{arg(0),buffer,260})&0xffffffffU;
                if(length && length<260){
                    auto path=read_utf16_truncated(memory,GuestAddress{buffer},260);
                    if(const auto slash=path.find_last_of(u"\\/");slash!=std::u16string::npos)path.erase(0,slash+1);
                    if(const auto dot=path.find_last_of(u'.');dot!=std::u16string::npos && dot)path.erase(dot);
                    if(!path.empty())source=std::move(path);
                }
            }
            const auto source_text=scratch.text(source);if(!source_text)return done(0);
            const auto handle=nested_service(state,memory,"advapi32.dll","RegisterEventSourceW",{0,source_text})&mask;if(!handle)return done(0);
            // ReportEventA 可能以 HostCallFault／MemoryFault 結束（插入字串過長、比較模式），仍要登出事件來源，避免來源表累積。
            std::uint64_t ok=0;
            try{
                ok=nested_service(state,memory,"advapi32.dll","ReportEventA",
                    {handle,arg(1)&0xffffU,0,arg(2)&0xffffffffU,0,arg(3)&0xffffU,arg(6)&0xffffffffU,arg(4),arg(5)})&0xffffffffU;
            }catch(...){
                try{(void)nested_service(state,memory,"advapi32.dll","DeregisterEventSource",{handle});}catch(...){}
                throw;
            }
            (void)nested_service(state,memory,"advapi32.dll","DeregisterEventSource",{handle});
            return done(ok?1:0);
        }
        if(name=="FindOneOf"){
            if(!arg(0) || !arg(1))return done(0);
            const auto subject=read_ansi(memory,arg(0),text_limit),set=read_ansi(memory,arg(1),text_limit);
            const auto width=[](std::string_view t,std::size_t at)->std::size_t{return ansi_lead_byte(static_cast<std::uint8_t>(t[at])) && at+1<t.size()?2:1;};
            for(std::size_t i=0;i<subject.size();){
                const auto n=width(subject,i);const auto c=std::string_view(subject).substr(i,n);
                for(std::size_t k=0;k<set.size();){const auto m=width(set,k);if(std::string_view(set).substr(k,m)==c)return done(arg(0)+i+n);k+=m;}
                i+=n;
            }
            return done(0);
        }
        if(name=="recursiveDeleteKey"){
            if(!arg(1))return done(87);
            return done(nested_service(state,memory,"advapi32.dll","RegDeleteTreeA",{arg(0),arg(1)})&0xffffffffU);
        }
        if(name=="SubkeyExists" || name=="setKeyAndValue"){
            // HKEY_CLASSES_ROOT 下的 szKey[\szSubkey]
            const bool set_value=name=="setKeyAndValue";std::string path=text(arg(0));
            if(const auto sub=optional_text(arg(1)))path+="\\"+*sub;
            GuestScratch scratch(*this,memory,state);
            const auto path_at=scratch.allocate(path.size()+1),slot=scratch.allocate(8);if(!path_at || !slot)return done(0);
            Bytes raw(path.begin(),path.end());raw.push_back(0);memory.write(GuestAddress{path_at},raw);
            const auto root=x86_?classes_root32:classes_root64;
            if(!set_value){
                if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegOpenKeyExA",{root,path_at,0,0x20019,slot})))return done(0);
                (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{load(slot)});return done(1);
            }
            // REG_OPTION_NON_VOLATILE、KEY_ALL_ACCESS
            if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegCreateKeyExA",{root,path_at,0,0,0,0xF003F,0,slot,0})))return done(0);
            const auto key=load(slot);bool ok=true;
            if(const auto value=optional_text(arg(2))){
                const auto size=value->size()+1;
                ok=!static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegSetValueExA",{key,arg(3),0,1,arg(2),size}));
            }
            (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{key});
            return done(ok?1:0);
        }
        return done(boolean || pointer?0U:win32?1U:nm_invalid_parameter);
    }catch(const Failure& f){return done(boolean || pointer?0U:f.code);}
    catch(const MemoryFault&){return done(boolean || pointer?0U:win32?998U:nm_invalid_parameter);}
    catch(const HostCallFault&){return done(boolean || pointer?0U:win32?87U:nm_invalid_parameter);}
    catch(const std::bad_alloc&){return done(boolean || pointer?0U:win32?8U:nm_out_of_memory);}
}
}
