#pragma once
// NLS 碼頁表的共用解析與轉換：c_XXXX.nls 檔案格式（RtlInitCodePageTable、RtlInitNlsTables）、CPTABLEINFO 結構
// （RtlCustomCPToUnicodeN 家族）與 RtlResetRtlTranslations 之後的 Rtl ANSI／OEM 轉換共用同一套查表規則。
// 表格本身留在客體記憶體（呼叫端對映的 NLS 區段或自備緩衝），這裡只讀取 NlsCodePageTable 記下的位址。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include <span>
#include <string>
#include <vector>

namespace x64arm::nls_table {
// CPTABLEINFO：七個 USHORT、LeadByte[12]，指標從 28（x86）或 32（x64）位元組開始，共四個指標。
inline std::uint64_t pointer_offset(bool x86){return x86?28:32;}
inline std::uint64_t info_size(bool x86){return pointer_offset(x86)+4*(x86?4U:8U);}
// UTF-8 沒有碼頁檔，CPTABLEINFO 只有這六個欄位（DBCSCodePage 為 0、表格指標為 NULL）。
inline NlsCodePageTable utf8_table(){
    NlsCodePageTable table;table.page=65001;table.max_bytes=4;table.default_char='?';table.uni_default=0xfffd;
    table.trans_default='?';table.trans_uni_default='?';return table;
}
inline std::uint16_t word(const GuestMemory& memory,std::uint64_t address){return static_cast<std::uint16_t>(memory.load(GuestAddress{address},16));}
// c_XXXX.nls：[表頭 WORD 數][CodePage][MaximumCharacterSize][DefaultChar][UniDefaultChar][TransDefaultChar][TransUniDefaultChar]
// [LeadByte 12 位元組]，接著 [到 WideCharTable 的 WORD 數] MultiByteTable[256]、[字形表旗標（非 0 時接 256 項）]、
// [DBCS 範圍數] 與各前導位元組的位移表（前 256 項是各位元組的列位移，0 表示不是前導位元組）。表頭第二個 WORD 為 65001 時沒有表格。
inline NlsCodePageTable parse_file(const GuestMemory& memory,std::uint64_t base){
    if(word(memory,base+2)==65001)return utf8_table();
    NlsCodePageTable table;
    table.page=word(memory,base+2);table.max_bytes=word(memory,base+4);table.default_char=word(memory,base+6);
    table.uni_default=word(memory,base+8);table.trans_default=word(memory,base+10);table.trans_uni_default=word(memory,base+12);
    memory.read(GuestAddress{base+14},table.lead);
    auto at=base+std::uint64_t{word(memory,base)}*2;
    table.wide=at+(std::uint64_t{word(memory,at)}+1)*2;table.multi=at+2;at=table.multi+512;
    const auto glyph=at;at+=2;if(word(memory,glyph))at+=512;
    table.ranges=at;table.dbcs=word(memory,at)!=0?1:0;table.offsets=table.dbcs?at+2:0;
    return table;
}
inline NlsCodePageTable read_info(const GuestMemory& memory,std::uint64_t info,bool x86){
    NlsCodePageTable table;const auto unit=x86?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const auto pointers=pointer_offset(x86);
    table.page=word(memory,info);table.max_bytes=word(memory,info+2);table.default_char=word(memory,info+4);table.uni_default=word(memory,info+6);
    table.trans_default=word(memory,info+8);table.trans_uni_default=word(memory,info+10);table.dbcs=word(memory,info+12);
    memory.read(GuestAddress{info+14},table.lead);
    table.multi=memory.load(GuestAddress{info+pointers},bits);table.wide=memory.load(GuestAddress{info+pointers+unit},bits);
    table.ranges=memory.load(GuestAddress{info+pointers+2*unit},bits);table.offsets=memory.load(GuestAddress{info+pointers+3*unit},bits);
    return table;
}
inline void write_info(GuestMemory& memory,std::uint64_t info,bool x86,const NlsCodePageTable& table){
    const auto unit=x86?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const auto pointers=pointer_offset(x86);
    memory.write(GuestAddress{info},std::vector<std::uint8_t>(static_cast<std::size_t>(info_size(x86))));
    const std::uint16_t fields[]{table.page,table.max_bytes,table.default_char,table.uni_default,table.trans_default,table.trans_uni_default,table.dbcs};
    for(unsigned i=0;i<7;++i)memory.store(GuestAddress{info+i*2},16,fields[i]);
    memory.write(GuestAddress{info+14},table.lead);
    memory.store(GuestAddress{info+pointers},bits,table.multi);memory.store(GuestAddress{info+pointers+unit},bits,table.wide);
    memory.store(GuestAddress{info+pointers+2*unit},bits,table.ranges);memory.store(GuestAddress{info+pointers+3*unit},bits,table.offsets);
}
inline bool high_surrogate(char16_t c){return c>=0xd800 && c<=0xdbff;}
// 位元組 → UTF-16，最多輸出 limit 個碼元（RtlCustomCPToUnicodeN 的目的容量）。DBCS 前導位元組有下一個位元組時查該列，
// 否則（字串結尾）查 MultiByteTable；UTF-8 表以 U+FFFD 取代無效序列，截斷時不留下單獨的高代理字元。
inline std::u16string decode(const GuestMemory& memory,const NlsCodePageTable& table,std::span<const std::uint8_t> input,std::size_t limit=SIZE_MAX){
    if(table.page==65001){
        auto text=utf8_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(input.data()),input.size()));
        if(text.size()>limit){text.resize(limit);if(!text.empty() && high_surrogate(text.back()))text.pop_back();}
        return text;
    }
    std::u16string text;
    for(std::size_t i=0;i<input.size() && text.size()<limit;++i){
        auto value=word(memory,table.multi+std::uint64_t{input[i]}*2);
        if(table.dbcs){
            const auto row=word(memory,table.offsets+std::uint64_t{input[i]}*2);
            if(row && i+1<input.size())value=word(memory,table.offsets+(std::uint64_t{row}+input[++i])*2);
        }
        text.push_back(static_cast<char16_t>(value));
    }
    return text;
}
// UTF-16 → 位元組，不超過 capacity 位元組且不切斷字元。SBCS 的 WideCharTable 每項一個位元組；DBCS 每項一個 WORD，
// 高位元組非零時依序輸出前導與尾隨位元組。
inline std::vector<std::uint8_t> encode(const GuestMemory& memory,const NlsCodePageTable& table,std::u16string_view text,std::size_t capacity=SIZE_MAX){
    std::vector<std::uint8_t> out;
    if(table.page==65001){
        const auto narrow=utf16_to_utf8_lossy(text);out.assign(narrow.begin(),narrow.end());
        if(out.size()>capacity){std::size_t keep=capacity;while(keep && (out[keep]&0xc0U)==0x80U)--keep;out.resize(keep);}
        return out;
    }
    for(const auto c:text){
        if(!table.dbcs){if(out.size()+1>capacity)break;out.push_back(static_cast<std::uint8_t>(memory.load(GuestAddress{table.wide+c},8)));continue;}
        const auto value=word(memory,table.wide+std::uint64_t{c}*2);
        if(value&0xff00U){if(out.size()+2>capacity)break;out.push_back(static_cast<std::uint8_t>(value>>8));out.push_back(static_cast<std::uint8_t>(value));}
        else{if(out.size()+1>capacity)break;out.push_back(static_cast<std::uint8_t>(value));}
    }
    return out;
}
// 已編碼位元組不超過 maximum、且不切斷多位元組字元的前綴長度。
inline std::size_t prefix(const GuestMemory& memory,const NlsCodePageTable& table,std::span<const std::uint8_t> bytes,std::size_t maximum){
    if(bytes.size()<=maximum)return bytes.size();
    if(table.page==65001){std::size_t keep=maximum;while(keep && (bytes[keep]&0xc0U)==0x80U)--keep;return keep;}
    std::size_t at=0;
    while(at<bytes.size()){
        const std::size_t length=table.dbcs && at+1<bytes.size() && word(memory,table.offsets+std::uint64_t{bytes[at]}*2)?2:1;
        if(at+length>maximum)break;
        at+=length;
    }
    return at;
}
}
