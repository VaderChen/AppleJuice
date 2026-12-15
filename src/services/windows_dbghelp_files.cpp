// dbghelp 檔案工具：SymMatchFileName(W)、SymSetHomeDirectory(W)／SymGetHomeDirectory(W)、EnumDirTree(W)、
// SymSrvGetFileIndexInfo(W)、SymSrvGetFileIndexes(W)、SymSrvGetFileIndexString(W)、SymFindFileInPath(W)、
// SymSrvStoreFile(W)、SymSrvStoreSupplement(W)、SymSrvGetSupplement(W)、SymSrvDeltaName(W)、SymGetSymbolFile(W)。
// - 檔案索引與符號伺服器相同：PE 映像與 DBG 為 TimeDateStamp＋SizeOfImage；PDB 7.0（MSF 7.00）為 GUID＋Age（DBI 串流的 Age，
//   沒有 DBI 時取 PDB 串流），PDB 2.0（JG）為簽章＋Age。映像的 PDB／DBG 名稱取自 CodeView（RSDS／NB10）與 MISC 偵錯目錄項目。
// - 符號路徑以 ';' 分隔：一般目錄直接找同名檔；srv*／symsrv*／cache* 元素中的本機目錄依符號存放區版面（檔名\索引\檔名）尋找，
//   網址元素（http／https）不連線。
// - 家目錄預設為 dbghelp.dll 所在的系統目錄；檔案系統唯讀時改用 CSIDL_COMMON_APPDATA。
#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_system_paths.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "cabinet_archive.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace x64arm {
namespace {
struct BadFormat {};
std::uint64_t field(const std::vector<std::uint8_t>& bytes,std::uint64_t at,unsigned size){
    if(at>bytes.size() || size>bytes.size()-at)throw BadFormat{};
    std::uint64_t value=0;for(unsigned i=0;i<size;++i)value|=std::uint64_t{bytes[static_cast<std::size_t>(at)+i]}<<(8*i);return value;
}
std::u16string leaf_name(std::u16string_view path){return std::u16string(path.substr(path.find_last_of(u"\\/")+1));}
std::u16string join_path(std::u16string directory,std::u16string_view leaf){
    if(!directory.empty() && directory.back()!=u'\\' && directory.back()!=u'/')directory+=u'\\';
    directory.append(leaf);
    return directory;
}
// 以 NUL 結尾（或到 limit 為止）的 8 位元字串。
std::u16string narrow_text(const std::vector<std::uint8_t>& bytes,std::size_t at,std::size_t limit){
    std::string text;for(std::size_t i=at;i<bytes.size() && i<at+limit && bytes[i];++i)text.push_back(static_cast<char>(bytes[i]));return utf8_to_utf16_lossy(text);
}
struct FileIndex {
    enum class Kind {Image,Pdb,Dbg} kind{};
    std::u16string dbg,pdb;bool stripped{},guid_present{};
    std::uint32_t timestamp{},size{},sig{},age{};std::array<std::uint8_t,16> guid{};
};
// PE 與 DBG 共用：IMAGE_DEBUG_DIRECTORY 陣列（每項 28 bytes）的 CodeView（2）與 MISC（4）項目。
void read_debug_entries(const std::vector<std::uint8_t>& bytes,std::uint64_t at,std::uint64_t count,
                        const std::function<std::optional<std::uint64_t>(std::uint32_t,std::uint32_t)>& offset,FileIndex& index){
    for(std::uint64_t i=0;i<count && i<1024;++i){
        const auto entry=at+i*28;const auto type=field(bytes,entry+12,4),size=field(bytes,entry+16,4);
        const auto position=offset(static_cast<std::uint32_t>(field(bytes,entry+20,4)),static_cast<std::uint32_t>(field(bytes,entry+24,4)));
        if(!position || *position>bytes.size() || size>bytes.size()-*position)continue;
        const auto data=static_cast<std::size_t>(*position);
        if(type==2 && size>=16){
            const auto magic=field(bytes,data,4);
            if(magic==0x53445352U && size>=24){ // RSDS：GUID、Age、PDB 路徑（UTF-8）
                std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(data+4),16,index.guid.begin());index.guid_present=true;
                index.age=static_cast<std::uint32_t>(field(bytes,data+20,4));index.pdb=leaf_name(narrow_text(bytes,data+24,static_cast<std::size_t>(size-24)));
            }else if(magic==0x3031424eU){ // NB10：位移、簽章、Age、PDB 路徑
                index.sig=static_cast<std::uint32_t>(field(bytes,data+8,4));index.age=static_cast<std::uint32_t>(field(bytes,data+12,4));
                index.pdb=leaf_name(narrow_text(bytes,data+16,static_cast<std::size_t>(size-16)));
            }
        }else if(type==4 && size>=12 && field(bytes,data,4)==1){ // IMAGE_DEBUG_MISC_EXENAME：DBG 檔名
            const auto length=std::min<std::uint64_t>(field(bytes,data+4,4),size);
            if(length>12){
                std::u16string name;
                if(bytes[data+8]){for(std::size_t at_char=data+12;at_char+1<data+length;at_char+=2){const auto c=static_cast<char16_t>(field(bytes,at_char,2));if(!c)break;name.push_back(c);}}
                else name=narrow_text(bytes,data+12,static_cast<std::size_t>(length-12));
                index.dbg=leaf_name(name);
            }
        }
    }
}
FileIndex image_index(const std::vector<std::uint8_t>& bytes){
    FileIndex index;index.kind=FileIndex::Kind::Image;
    const auto pe=field(bytes,60,4);if(field(bytes,pe,4)!=0x4550U)throw BadFormat{};
    const auto sections=field(bytes,pe+6,2),optional_size=field(bytes,pe+20,2);
    index.timestamp=static_cast<std::uint32_t>(field(bytes,pe+8,4));index.stripped=(field(bytes,pe+22,2)&0x200U)!=0;
    const auto optional=pe+24,magic=field(bytes,optional,2);if(magic!=0x10bU && magic!=0x20bU)throw BadFormat{};
    index.size=static_cast<std::uint32_t>(field(bytes,optional+56,4));
    const bool plus=magic==0x20bU;const auto directories=optional+(plus?112U:96U),count=field(bytes,optional+(plus?108U:92U),4);
    if(count<=6 || directories+56>optional+optional_size)return index;
    const auto table=optional+optional_size;
    const auto to_offset=[&](std::uint32_t address)->std::optional<std::uint64_t>{
        for(std::uint64_t s=0;s<sections && s<96;++s){
            const auto header=table+s*40;const auto virtual_size=field(bytes,header+8,4),virtual_address=field(bytes,header+12,4),raw_size=field(bytes,header+16,4),raw=field(bytes,header+20,4);
            if(address>=virtual_address && address-virtual_address<std::max(virtual_size,raw_size) && address-virtual_address<raw_size)return raw+(address-virtual_address);
        }
        return std::nullopt;
    };
    const auto rva=static_cast<std::uint32_t>(field(bytes,directories+48,4));const auto size=field(bytes,directories+52,4);
    if(rva && size)if(const auto at=to_offset(rva))
        read_debug_entries(bytes,*at,size/28,[&](std::uint32_t data_rva,std::uint32_t pointer){return pointer?std::optional<std::uint64_t>{pointer}:to_offset(data_rva);},index);
    return index;
}
FileIndex dbg_index(const std::vector<std::uint8_t>& bytes){
    // IMAGE_SEPARATE_DEBUG_HEADER（48 bytes）後接節區標頭、匯出名稱與偵錯目錄。
    FileIndex index;index.kind=FileIndex::Kind::Dbg;
    index.stripped=(field(bytes,6,2)&0x200U)!=0;index.timestamp=static_cast<std::uint32_t>(field(bytes,8,4));index.size=static_cast<std::uint32_t>(field(bytes,20,4));
    const auto sections=field(bytes,24,4),exported=field(bytes,28,4),debug_size=field(bytes,32,4);
    if(sections>96)throw BadFormat{};
    read_debug_entries(bytes,48+sections*40+exported,debug_size/28,[](std::uint32_t,std::uint32_t pointer){return pointer?std::optional<std::uint64_t>{pointer}:std::nullopt;},index);
    return index;
}
// MSF 7.00：區塊大小、目錄大小與目錄區塊表位址；目錄＝串流數、各串流大小、各串流的區塊編號。
std::vector<std::vector<std::uint8_t>> msf_streams(const std::vector<std::uint8_t>& bytes,std::size_t wanted){
    const auto block=field(bytes,32,4),directory_size=field(bytes,44,4),map=field(bytes,52,4);
    if(block<512 || block>65536 || (block&(block-1)) || directory_size>16U*1024U*1024U)throw BadFormat{};
    const auto read_blocks=[&](std::vector<std::uint64_t> numbers,std::uint64_t size){
        std::vector<std::uint8_t> out;out.reserve(static_cast<std::size_t>(size));
        for(const auto number:numbers){const auto at=number*block;if(at>bytes.size() || block>bytes.size()-at)throw BadFormat{};
            out.insert(out.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at),bytes.begin()+static_cast<std::ptrdiff_t>(at+block));}
        out.resize(static_cast<std::size_t>(size));return out;
    };
    const auto directory_blocks=(directory_size+block-1)/block;std::vector<std::uint64_t> numbers;
    for(std::uint64_t i=0;i<directory_blocks;++i)numbers.push_back(field(bytes,map*block+i*4,4));
    const auto directory=read_blocks(numbers,directory_size);
    const auto count=field(directory,0,4);if(count>65536)throw BadFormat{};
    std::vector<std::vector<std::uint8_t>> streams;std::uint64_t cursor=4+count*4;
    for(std::uint64_t s=0;s<count && s<=wanted;++s){
        auto size=field(directory,4+s*4,4);if(size==0xffffffffU)size=0;
        const auto blocks=(size+block-1)/block;std::vector<std::uint64_t> list;
        for(std::uint64_t i=0;i<blocks;++i)list.push_back(field(directory,cursor+i*4,4));cursor+=blocks*4;
        streams.push_back(read_blocks(std::move(list),size));
    }
    return streams;
}
// PDB 2.00（JG）：頁面大小與根串流的頁面表（16 位元頁碼）；根串流＝串流數、各串流 {大小, 保留}、各串流頁碼。
std::vector<std::vector<std::uint8_t>> jg_streams(const std::vector<std::uint8_t>& bytes,std::size_t wanted){
    const auto page=field(bytes,44,4),root_size=field(bytes,52,4);
    if(page<512 || page>65536 || root_size>16U*1024U*1024U)throw BadFormat{};
    const auto read_pages=[&](std::uint64_t table,std::uint64_t size,const std::vector<std::uint8_t>& source){
        std::vector<std::uint8_t> out;const auto pages=(size+page-1)/page;
        for(std::uint64_t i=0;i<pages;++i){const auto at=field(source,table+i*2,2)*page;if(at>bytes.size() || page>bytes.size()-at)throw BadFormat{};
            out.insert(out.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at),bytes.begin()+static_cast<std::ptrdiff_t>(at+page));}
        out.resize(static_cast<std::size_t>(size));return out;
    };
    const auto root=read_pages(60,root_size,bytes);
    const auto count=field(root,0,2);std::vector<std::vector<std::uint8_t>> streams;std::uint64_t cursor=4+count*8;
    for(std::uint64_t s=0;s<count && s<=wanted;++s){
        auto size=field(root,4+s*8,4);if(size==0xffffffffU)size=0;
        streams.push_back(read_pages(cursor,size,root));cursor+=((size+page-1)/page)*2;
    }
    return streams;
}
FileIndex pdb_index(const std::vector<std::uint8_t>& bytes,bool msf){
    FileIndex index;index.kind=FileIndex::Kind::Pdb;
    const auto streams=msf?msf_streams(bytes,3):jg_streams(bytes,1);
    if(streams.size()<2 || streams[1].size()<12)throw BadFormat{};
    // PDB 串流：Version、Signature、Age，7.0 之後接 GUID。
    const auto& info=streams[1];index.sig=static_cast<std::uint32_t>(field(info,4,4));index.age=static_cast<std::uint32_t>(field(info,8,4));
    if(msf){
        if(info.size()<28)throw BadFormat{};std::copy_n(info.begin()+12,16,index.guid.begin());index.guid_present=true;
        // DBI 串流（3）：VersionSignature、VersionHeader、Age；與映像 CodeView 記錄的 Age 一致。
        if(streams.size()>3 && streams[3].size()>=12 && field(streams[3],0,4)==0xffffffffU)index.age=static_cast<std::uint32_t>(field(streams[3],8,4));
    }
    return index;
}
FileIndex file_index(const std::vector<std::uint8_t>& bytes){
    static constexpr char msf7[]="Microsoft C/C++ MSF 7.00\r\n\x1a""DS\0\0";
    static constexpr char jg[]="Microsoft C/C++ program database 2.00\r\n\x1a""JG\0";
    const auto starts=[&](const char* magic,std::size_t length){return bytes.size()>=length && std::equal(magic,magic+length,bytes.begin(),[](char a,std::uint8_t b){return static_cast<std::uint8_t>(a)==b;});};
    if(starts(msf7,sizeof msf7))return pdb_index(bytes,true);
    if(starts(jg,sizeof jg))return pdb_index(bytes,false);
    if(bytes.size()>=64 && bytes[0]=='M' && bytes[1]=='Z')return image_index(bytes);
    if(bytes.size()>=48 && bytes[0]=='D' && bytes[1]=='I')return dbg_index(bytes);
    throw BadFormat{};
}
// 符號存放區的索引字串：映像與 DBG 為 %08X%x（時間戳記、映像大小）；PDB 為 GUID 十六進位（無分隔）＋Age，舊式 PDB 為簽章＋Age。
std::u16string index_string(const FileIndex& index){
    char text[64];
    if(index.kind!=FileIndex::Kind::Pdb)std::snprintf(text,sizeof text,"%08X%x",index.timestamp,index.size);
    else if(index.guid_present){
        const auto& g=index.guid;const auto d1=static_cast<unsigned>(g[0])|(static_cast<unsigned>(g[1])<<8)|(static_cast<unsigned>(g[2])<<16)|(static_cast<unsigned>(g[3])<<24);
        std::snprintf(text,sizeof text,"%08X%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%x",d1,static_cast<unsigned>(g[4])|(static_cast<unsigned>(g[5])<<8),static_cast<unsigned>(g[6])|(static_cast<unsigned>(g[7])<<8),
                      g[8],g[9],g[10],g[11],g[12],g[13],g[14],g[15],index.age);
    }else std::snprintf(text,sizeof text,"%08X%x",index.sig,index.age);
    return utf8_to_utf16(text);
}
bool same_fold(std::u16string a,std::u16string b){
    for(auto& c:a)c=unicode_case_unit(c,true);for(auto& c:b)c=unicode_case_unit(c,true);return a==b;
}
bool starts_fold(std::u16string_view text,std::u16string_view prefix){return text.size()>=prefix.size() && same_fold(std::u16string(text.substr(0,prefix.size())),std::u16string(prefix));}
// 符號存放區的壓縮檔名：最後一個字元換成 '_'（foo.pdb → foo.pd_）。
std::u16string compressed_name(std::u16string leaf){if(!leaf.empty())leaf.back()=u'_';return leaf;}
// FILETIME（UTC）→ CAB 的 DOS 日期／時間；1980 年以前取 1980-01-01，2107 年以後取上限。
std::pair<std::uint16_t,std::uint16_t> dos_date_time(std::uint64_t filetime){
    constexpr std::uint64_t unix_epoch=116444736000000000ULL,dos_epoch=unix_epoch+315532800ULL*10000000ULL;
    if(filetime<dos_epoch)return {std::uint16_t{0x21},std::uint16_t{0}};
    const auto seconds=static_cast<std::int64_t>((filetime-unix_epoch)/10000000ULL);const auto rest=seconds%86400;
    const std::int64_t days=seconds/86400+719468,era=days/146097,doe=days-era*146097,yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
    const std::int64_t doy=doe-(365*yoe+yoe/4-yoe/100),mp=(5*doy+2)/153,day=doy-(153*mp+2)/5+1,month=mp<10?mp+3:mp-9;
    const std::int64_t year=yoe+era*400+(month<=2?1:0);
    if(year>2107)return {static_cast<std::uint16_t>((127<<9)|(12<<5)|31),static_cast<std::uint16_t>((23<<11)|(59<<5)|29)};
    return {static_cast<std::uint16_t>(((year-1980)<<9)|(month<<5)|day),static_cast<std::uint16_t>(((rest/3600)<<11)|(((rest/60)%60)<<5)|((rest%60)/2))};
}
// SYMSTOREOPT_COMPRESS 的存放格式：單一檔案、不壓縮（typeCompress＝0）的 CAB，讀取端照一般 CAB 展開。
// CFHEADER（36 位元組）、一個 CFFOLDER（8）、一個 CFFILE（16＋名稱＋NUL）、每 32768 位元組一個 CFDATA（csum 0 表示不檢查、cbData＝cbUncomp）。
std::optional<std::vector<std::uint8_t>> stored_cabinet(std::span<const std::uint8_t> data,const std::string& name,bool utf8,std::uint16_t date,std::uint16_t time){
    constexpr std::size_t block=32768;
    const auto blocks=(data.size()+block-1)/block;
    if(blocks>65535 || data.size()>UINT32_MAX)return std::nullopt;
    const std::size_t files_at=36+8,data_at=files_at+16+name.size()+1,total=data_at+blocks*8+data.size();
    if(total>UINT32_MAX)return std::nullopt;
    std::vector<std::uint8_t> out;out.reserve(total);
    const auto put=[&](std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
    put(0x4643534dU,4);put(0,4);put(total,4);put(0,4);put(files_at,4);put(0,4);out.push_back(3);out.push_back(1); // 'MSCF'、版本 1.3
    put(1,2);put(1,2);put(0,2);put(0,2);put(0,2);                    // cFolders、cFiles、flags、setID、iCabinet
    put(data_at,4);put(blocks,2);put(0,2);                            // CFFOLDER：coffCabStart、cCFData、typeCompress＝NONE
    put(data.size(),4);put(0,4);put(0,2);put(date,2);put(time,2);put(0x20U|(utf8?0x80U:0U),2); // CFFILE：_A_ARCH，名稱非 ASCII 時 _A_NAME_IS_UTF
    out.insert(out.end(),name.begin(),name.end());out.push_back(0);
    for(std::size_t at=0;at<data.size();at+=block){
        const auto size=std::min(block,data.size()-at);put(0,4);put(size,2);put(size,2);
        out.insert(out.end(),data.begin()+static_cast<std::ptrdiff_t>(at),data.begin()+static_cast<std::ptrdiff_t>(at+size));
    }
    return out;
}
// 存放區壓縮檔（CAB）中的第一個檔案，共用 cabinet_archive.hpp 的讀取器（未壓縮與 MSZIP）。
std::optional<std::vector<std::uint8_t>> cabinet_first_file(std::span<const std::uint8_t> bytes){
    const auto archive=cabinet::parse(bytes);if(!archive || archive->files.empty())return std::nullopt;
    auto data=cabinet::file_data(bytes,*archive,archive->files.front());if(data.error)return std::nullopt;
    return std::move(data.bytes);
}
// 搜尋候選：一般檔、存放區的壓縮檔（file 與 index 用來決定展開位置）或 file.ptr 指標檔。
struct SearchCandidate {std::u16string path;bool verify;enum class Kind {Plain,Compressed,Pointer} kind{Kind::Plain};std::u16string file,index;};
}

std::optional<std::uint32_t> WindowsServices::invoke_dbghelp_files(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto name=service.symbol;const bool wide=name.ends_with('W');
    const unsigned unit=wide?2U:1U;
    const auto read_text=[wide](const GuestMemory& m,std::uint64_t pointer){return wide?read_utf16(m,GuestAddress{pointer},32768):ansi_to_utf16(read_ansi(m,pointer,32768));};
    const auto encode=[wide](const std::u16string& text){
        if(wide)return utf16_bytes(text);auto narrow=utf16_to_ansi(text);std::vector<std::uint8_t> bytes(narrow.begin(),narrow.end());bytes.push_back(0);return bytes;};
    // 開檔並取得索引：找不到檔案等開檔錯誤原樣回傳，格式不符為 ERROR_BAD_FORMAT。
    const auto index_of=[this](const std::u16string& path,std::uint32_t& error)->std::optional<FileIndex>{
        const auto opened=filesystem_.open(utf16_to_utf8(normalized_windows_path(path,runtime_.current_directory)));
        if(opened.error || !opened.bytes){error=opened.error?opened.error:2U;return std::nullopt;}
        try{return file_index(*opened.bytes);}catch(const BadFormat&){error=11;return std::nullopt;}
    };
    const auto path_exists=[this](const std::u16string& path,bool directory){
        try{
            const auto info=filesystem_.information(utf16_to_utf8(normalized_windows_path(path,runtime_.current_directory)));
            return !info.error && bool(info.metadata.attributes&16U)==directory;
        }catch(const std::invalid_argument&){return false;}
    };
    const auto exists=[path_exists](const std::u16string& path){return path_exists(path,false);};
    // 符號路徑的候選檔案（SymFindFileInPath 與 SymGetSymbolFile 共用）：以 ';' 分隔；srv*／symsrv*／cache* 的本機目錄與含 pingme.txt 的目錄
    // 依存放區版面（檔名\索引\檔名，有 index2.txt 時多一層檔名前兩字元）並核對索引；網址元素不連線；一般目錄直接找同名檔
    // （SYMOPT_EXACT_SYMBOLS 0x400 時也核對索引）。check 為 false 時沒有可用的索引，存放區略過。
    const auto search_candidates=[this,exists](const std::u16string& path,const std::u16string& file,const std::u16string& index,bool check){
        std::vector<SearchCandidate> candidates;
        const auto add_store=[&](std::u16string root){
            if(!check)return;
            if(exists(join_path(root,u"index2.txt")))root=join_path(root,file.substr(0,2));
            const auto directory=join_path(join_path(std::move(root),file),index);
            candidates.push_back({join_path(directory,file),true,SearchCandidate::Kind::Plain,file,index});
            candidates.push_back({join_path(directory,compressed_name(file)),true,SearchCandidate::Kind::Compressed,file,index});
            candidates.push_back({join_path(directory,u"file.ptr"),true,SearchCandidate::Kind::Pointer,file,index});
        };
        for(std::size_t at=0;at<=path.size();){
            const auto end=path.find(u';',at);auto element=path.substr(at,end==path.npos?path.npos:end-at);at=end==path.npos?path.size()+1:end+1;
            while(!element.empty() && element.front()==u' ')element.erase(0,1);while(!element.empty() && element.back()==u' ')element.pop_back();
            if(element.empty())continue;
            if(starts_fold(element,u"srv*") || starts_fold(element,u"symsrv*") || starts_fold(element,u"cache*")){
                // 符號存放區：symsrv* 的第二段是伺服器 DLL 名稱。
                if(!check)continue;std::vector<std::u16string> parts;
                for(std::size_t p=element.find(u'*')+1;p<=element.size();){const auto q=element.find(u'*',p);parts.push_back(element.substr(p,q==element.npos?element.npos:q-p));p=q==element.npos?element.size()+1:q+1;}
                if(starts_fold(element,u"symsrv*") && !parts.empty())parts.erase(parts.begin());
                for(const auto& store:parts)if(!store.empty() && !starts_fold(store,u"http://") && !starts_fold(store,u"https://"))
                    add_store(store);
            }else if(exists(join_path(element,u"pingme.txt"))){
                add_store(element);
            }else candidates.push_back({join_path(element,file),check && (runtime_.symbol_options&0x400U),SearchCandidate::Kind::Plain,file,{}});
        }
        return candidates;
    };
    // 候選對應的實際檔案：一般檔直接採用；壓縮檔（CAB）展開到 家目錄\sym\檔名\索引\檔名（預設下游存放區，已展開過就沿用）；
    // file.ptr 讀出 "PATH:" 之後的路徑（"MSG:" 等其他內容表示沒有檔案）。比對模式不允許宿主寫入，不展開壓縮檔。
    const auto resolve_candidate=[this,path_exists](const SearchCandidate& item)->std::optional<std::u16string>{
        const auto present=[&](const std::u16string& path){return path_exists(path,false);};
        std::u16string path;
        try{path=normalized_windows_path(item.path,runtime_.current_directory);}catch(const std::invalid_argument&){return std::nullopt;}
        if(!present(path))return std::nullopt;
        if(item.kind==SearchCandidate::Kind::Plain)return path;
        const auto opened=filesystem_.open(utf16_to_utf8(path));if(opened.error || !opened.bytes)return std::nullopt;
        if(item.kind==SearchCandidate::Kind::Pointer){
            std::string text(opened.bytes->begin(),opened.bytes->end());
            if(!text.starts_with("PATH:"))return std::nullopt;
            text.erase(0,5);while(!text.empty() && (text.back()=='\r' || text.back()=='\n' || text.back()==' '))text.pop_back();
            std::u16string target;
            try{target=normalized_windows_path(utf8_to_utf16_lossy(text),runtime_.current_directory);}catch(const std::invalid_argument&){return std::nullopt;}
            if(!present(target))return std::nullopt;
            return target;
        }
        if(!runtime_.network.external_io || item.file.empty() || item.index.empty())return std::nullopt;
        const auto home=runtime_.symbol_home_directory.empty()?std::u16string(x86_?windows_wow64_directory:windows_system_directory):runtime_.symbol_home_directory;
        std::u16string directory,target;
        try{
            directory=normalized_windows_path(join_path(join_path(join_path(home,u"sym"),item.file),item.index),runtime_.current_directory);
            target=join_path(directory,item.file);
        }catch(const std::invalid_argument&){return std::nullopt;}
        if(present(target))return target;
        const auto expanded=cabinet_first_file(*opened.bytes);if(!expanded)return std::nullopt;
        if(windows_dos_path_type(directory)!=WindowsDosPathType::DriveAbsolute)return std::nullopt;
        for(std::size_t at=3;at<=directory.size();++at){
            if(at<directory.size() && directory[at]!=u'\\')continue;
            const auto part=directory.substr(0,at);if(path_exists(part,true))continue;
            if(const auto error=filesystem_.create_directory(utf16_to_utf8(part));error && error!=183)return std::nullopt;
        }
        auto output=filesystem_.open_host(utf16_to_utf8(target),0x40000000U,2U,0x80U);
        if(output.error || !output.file)return std::nullopt;
        if(!expanded->empty()){const auto written=output.file->write(*expanded,0);if(written.error || written.bytes!=expanded->size())return std::nullopt;}
        return target;
    };
    if(name.starts_with("EnumDirTree") || name.starts_with("SymFindFileInPath") || name=="FindFileInPath" || name=="FindFileInSearchPath")
        return nested_continuation(state,memory,"dbghelp 檔案搜尋",[this,service,unit,read_text,encode,index_of,search_candidates,resolve_candidate](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const auto symbol=service.symbol;
            const auto finish=[&](bool ok,std::uint32_t error){if(!ok)last_error_=error;call.return_to(s,ok?1U:0U);return std::optional<std::uint32_t>{};};
            std::uint64_t buffer=0;
            struct Release {WindowsServices& self;GuestMemory& m;GuestState& s;std::uint64_t& block;~Release(){if(block)(void)self.free_heap(m,block,s);}} cleanup{*this,m,s,buffer};
            try{
                if(symbol.starts_with("EnumDirTree")){
                    // (hProcess, RootPath, InputPathName, OutputPathBuffer[MAX_PATH], Callback, CallbackData)：深度優先列出同名檔案，
                    // 每個符合者寫入輸出緩衝並呼叫回呼；回呼傳回 TRUE 即停止並成功。沒有回呼時找到第一個即成功。
                    if(!call(1) || !call(2))co_return finish(false,87);
                    const auto callback=call(4),data=call(5),output=call(3);
                    const auto matches=find_tree_files(read_text(m,call(1)),read_text(m,call(2)),callback?4096U:1U);
                    if(callback && !output){buffer=allocate_heap(m,261*unit);if(!buffer)co_return finish(false,8);}
                    for(const auto& path:matches){
                        if(path.size()>=260)continue;const auto bytes=encode(path);
                        if(output)m.write(GuestAddress{output},bytes);if(buffer)m.write(GuestAddress{buffer},bytes);
                        if(!callback)co_return finish(true,0);
                        if(co_await service_callback::call_value(callback,{output?output:buffer,data})&UINT32_MAX)co_return finish(true,0);
                    }
                    co_return finish(false,2);
                }
                // SymFindFileInPath(hProcess, SearchPath, FileName, id, two, three, flags, FoundFile[MAX_PATH], callback, context)：
                // 逐一搜尋路徑元素；指定 id 時以檔案索引核對（SSRVOPT_GUIDPTR 8：id 指向 GUID；SSRVOPT_DWORDPTR 4：指向 DWORD；
                // 其餘為 DWORD 值），two 為映像大小或 PDB Age。回呼傳回 FALSE 表示接受該檔案，TRUE 繼續找下一個。
                const bool dword_search=symbol=="FindFileInSearchPath";
                const auto output=call(dword_search?6:7);
                const auto callback=symbol.starts_with("SymFindFileInPath")?call(8):0;
                if(!call(2) || !output)co_return finish(false,87);
                const auto flags=dword_search?2U:static_cast<std::uint32_t>(call(6)),two=static_cast<std::uint32_t>(call(4));
                std::array<std::uint8_t,16> guid{};std::uint32_t id=0;bool check=false;
                if(flags&8U){if(!call(3))co_return finish(false,87);m.read(GuestAddress{call(3)},guid);check=true;}
                else if(flags&4U){if(!call(3))co_return finish(false,87);id=static_cast<std::uint32_t>(m.load(GuestAddress{call(3)},32));check=true;}
                else {id=static_cast<std::uint32_t>(call(3));check=id!=0 || two!=0;}
                std::u16string path;
                if(call(1))path=read_text(m,call(1));
                else if(const auto session=runtime_.symbol_sessions.find(call(0));session!=runtime_.symbol_sessions.end())path=session->second.search_path;
                else co_return finish(false,6);
                const auto file=leaf_name(read_text(m,call(2)));if(file.empty())co_return finish(false,87);
                // 要求的索引字串：GUID 為 PDB 版面；DWORD 依副檔名決定（.pdb 為簽章＋Age，其餘為映像時間戳記＋大小）。
                FileIndex wanted;wanted.kind=flags&8U?FileIndex::Kind::Pdb:file.size()>4 && same_fold(file.substr(file.size()-4),u".pdb")?FileIndex::Kind::Pdb:FileIndex::Kind::Image;
                if(flags&8U){wanted.guid=guid;wanted.guid_present=true;wanted.age=two;}
                else if(wanted.kind==FileIndex::Kind::Pdb){wanted.sig=id;wanted.age=two;}else {wanted.timestamp=id;wanted.size=two;}
                const auto matches=[&](const FileIndex& candidate){
                    if(!check)return true;
                    if(flags&8U)return candidate.kind==FileIndex::Kind::Pdb && candidate.guid_present && candidate.guid==guid && candidate.age==two;
                    if(candidate.kind==FileIndex::Kind::Pdb)return !candidate.guid_present?candidate.sig==id && candidate.age==two:false;
                    return candidate.timestamp==id && candidate.size==two;
                };
                const auto candidates=search_candidates(path,file,index_string(wanted),check);
                for(const auto& item:candidates){
                    const auto resolved=resolve_candidate(item);if(!resolved)continue;
                    const auto& candidate=*resolved;
                    if(item.verify){
                        std::uint32_t error=0;
                        const auto index=index_of(candidate,error);
                        if(!index || !matches(*index))continue;
                    }
                    const auto bytes=encode(candidate);
                    if(bytes.size()>261*unit)continue;
                    if(callback){
                        if(!buffer){buffer=allocate_heap(m,261*unit);if(!buffer)co_return finish(false,8);}
                        m.write(GuestAddress{buffer},bytes);
                        if(co_await service_callback::call_value(callback,{buffer,call(9)})&UINT32_MAX)continue;
                    }
                    m.write(GuestAddress{output},bytes);co_return finish(true,0);
                }
                co_return finish(false,2);
            }catch(const MemoryFault&){co_return finish(false,998);}
            catch(const std::bad_alloc&){co_return finish(false,8);}
        });
    const WindowsCall arg(state,memory,service);
    const auto fail=[&](std::uint32_t error,std::uint64_t value=0){last_error_=error;arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(name=="SymMatchFileName" || name=="SymMatchFileNameW"){
            // (FileName, Match, FileNameStop*, MatchStop*)：自尾端往前比對（不分大小寫，'\\' 與 '/' 視為相同），Match 全部吻合即成功；
            // 兩個停止位置指向第一個不吻合的字元（全部吻合時為字串開頭的前一個位置）。
            if(!arg(0) || !arg(1))return fail(87);
            const auto file=read_text(memory,arg(0)),match=read_text(memory,arg(1));
            std::int64_t i=static_cast<std::int64_t>(file.size())-1,j=static_cast<std::int64_t>(match.size())-1;
            const auto separator=[](char16_t c){return c==u'\\' || c==u'/';};
            while(i>=0 && j>=0){
                const auto a=file[static_cast<std::size_t>(i)],b=match[static_cast<std::size_t>(j)];
                if(!(separator(a) && separator(b)) && unicode_case_unit(a,true)!=unicode_case_unit(b,true))break;--i;--j;
            }
            // ANSI 版的停止位置以位元組計算。
            const auto units=[&](const std::u16string& text,std::int64_t index)->std::int64_t{
                if(wide || index<0)return index;return static_cast<std::int64_t>(utf16_to_utf8(text.substr(0,static_cast<std::size_t>(index))).size());};
            const unsigned pointer=x86_?32:64;
            if(arg(2))memory.store(GuestAddress{arg(2)},static_cast<std::uint8_t>(pointer),arg(0)+static_cast<std::uint64_t>(units(file,i)*static_cast<std::int64_t>(unit)));
            if(arg(3))memory.store(GuestAddress{arg(3)},static_cast<std::uint8_t>(pointer),arg(1)+static_cast<std::uint64_t>(units(match,j)*static_cast<std::int64_t>(unit)));
            return done(j<0?1U:0U);
        }
        const auto default_home=[&]{return std::u16string(x86_?windows_wow64_directory:windows_system_directory);};
        if(name=="SymSetHomeDirectory" || name=="SymSetHomeDirectoryW"){
            // (hProcess, dir)：設定家目錄（符號快取 dir\sym、原始碼 dir\src）；NULL 恢復預設。唯讀檔案系統改用 CSIDL_COMMON_APPDATA。
            // 成功時傳回 dir；NULL 時傳回程序內保存的家目錄字串。
            std::u16string home=default_home();
            if(arg(1)){home=normalized_windows_path(read_text(memory,arg(1)),runtime_.current_directory);while(home.size()>3 && (home.back()==u'\\' || home.back()==u'/'))home.pop_back();}
            if(home.empty())return fail(87);
            if(!filesystem_.writable() && arg(1)){
                const auto found=runtime_.environment.find(u"programdata");home=found!=runtime_.environment.end() && !found->second.second.empty()?found->second.second:u"C:\\ProgramData";}
            runtime_.symbol_home_directory=home;
            if(arg(1))return done(arg(1));
            auto& block=runtime_.symbol_home_text[wide?1:0];const auto bytes=encode(home);
            if(block)(void)free_heap(memory,block,state);block=allocate_heap(memory,bytes.size());if(!block)return fail(8);
            memory.write(GuestAddress{block},bytes);return done(block);
        }
        if(name=="SymGetHomeDirectory" || name=="SymGetHomeDirectoryW"){
            // (type, dir, size)：hdBase（0）家目錄、hdSym（1）dir\sym、hdSrc（2）dir\src；size 以字元計，不足為 ERROR_INSUFFICIENT_BUFFER。
            const auto type=static_cast<std::uint32_t>(arg(0));if(type>2 || !arg(1))return fail(87);
            auto home=runtime_.symbol_home_directory.empty()?default_home():runtime_.symbol_home_directory;
            if(type==1)home+=u"\\sym";else if(type==2)home+=u"\\src";
            const auto bytes=encode(home);if(arg(2)<bytes.size()/unit)return fail(122);
            memory.write(GuestAddress{arg(1)},bytes);return done(arg(1));
        }
        if(name=="SymSrvIsStore" || name=="SymSrvIsStoreW"){
            if(arg(0) && !runtime_.symbol_sessions.contains(arg(0)))return fail(6);
            if(!arg(1))return fail(87);
            const auto path=read_text(memory,arg(1));
            if(path.empty())return fail(87);
            const bool explicit_store=starts_fold(path,u"srv*") || starts_fold(path,u"cache*") ||
                                      starts_fold(path,u"symsrv*symsrv.dll*");
            const auto first=explicit_store?path.find_last_of(u'*')+1:0;
            const auto root=path.substr(first);
            if(explicit_store && root.empty())return done(1);
            if(starts_fold(root,u"http://") || starts_fold(root,u"https://")){
                const auto host=root.find(u'/')+2;
                if(host<root.size() && root.find_first_of(u"/?#",host)!=host)return done(1);
                return fail(87);
            }
            if(explicit_store?path_exists(root,true):exists(join_path(root,u"pingme.txt")))return done(1);
            return fail(2);
        }
        // ---- 符號存放區寫入、補充檔、差異檔名與 SymGetSymbolFile ----
        // 回傳 PCSTR／PCWSTR 的入口共用一塊程序內緩衝區（下一次呼叫時重新配置，依文件呼叫端須立即複製）。
        const auto result_text=[&](const std::u16string& text)->std::optional<std::uint32_t>{
            auto& block=runtime_.symbol_server_text[wide?1:0];const auto bytes=encode(text);
            if(block){(void)free_heap(memory,block,state);block=0;}
            block=allocate_heap(memory,bytes.size());if(!block)return fail(8);
            memory.write(GuestAddress{block},bytes);return done(block);
        };
        const auto host_path=[this](const std::u16string& path){return utf16_to_utf8(normalized_windows_path(path,runtime_.current_directory));};
        const auto session_path=[this](std::uint64_t process)->std::optional<std::u16string>{
            const auto found=runtime_.symbol_sessions.find(process);if(found==runtime_.symbol_sessions.end())return std::nullopt;return found->second.search_path;};
        // 符號路徑中的本機存放區：srv*／symsrv*DLL*／cache* 的各段；plain 為 true 時一般目錄也算。remote 表示有網址存放區（無法寫入）。
        struct Roots {std::vector<std::u16string> local;bool remote{};};
        const auto store_roots=[&](const std::u16string& path,bool plain){
            Roots roots;
            for(std::size_t at=0;at<=path.size();){
                const auto end=path.find(u';',at);auto element=path.substr(at,end==path.npos?path.npos:end-at);at=end==path.npos?path.size()+1:end+1;
                while(!element.empty() && element.front()==u' ')element.erase(0,1);while(!element.empty() && element.back()==u' ')element.pop_back();
                if(element.empty())continue;
                const bool standard=starts_fold(element,u"srv*") || starts_fold(element,u"symsrv*") || starts_fold(element,u"cache*");
                std::vector<std::u16string> parts;
                if(!standard){if(plain)parts.push_back(element);}
                else{
                    for(std::size_t q=element.find(u'*')+1;q<=element.size();){const auto r=element.find(u'*',q);parts.push_back(element.substr(q,r==element.npos?element.npos:r-q));q=r==element.npos?element.size()+1:r+1;}
                    if(starts_fold(element,u"symsrv*") && !parts.empty())parts.erase(parts.begin());
                }
                for(const auto& part:parts){
                    if(part.empty())continue;
                    if(starts_fold(part,u"http://") || starts_fold(part,u"https://")){roots.remote=true;continue;}
                    roots.local.push_back(part);
                }
            }
            return roots;
        };
        const auto make_directories=[&](const std::u16string& directory)->std::uint32_t{
            const auto full=normalized_windows_path(directory,runtime_.current_directory);
            const auto type=windows_dos_path_type(full);
            const std::size_t start=type==WindowsDosPathType::DriveAbsolute?3:type==WindowsDosPathType::UncAbsolute?windows_unc_root_length(full)+1:0;
            if(!start)return 3;
            for(std::size_t index=start;index<=full.size();++index){
                if(index<full.size() && full[index]!=u'\\')continue;
                const auto part=full.substr(0,index);if(part.size()<start || path_exists(part,true))continue;
                if(const auto error=filesystem_.create_directory(utf16_to_utf8(part));error && error!=183)return error;
            }
            return 0;
        };
        const auto write_file=[&](const std::u16string& path,std::span<const std::uint8_t> bytes,bool overwrite)->std::uint32_t{
            auto output=filesystem_.open_host(host_path(path),0x40000000U,overwrite?2U:1U,0x80U);
            if(output.error)return output.error;if(!output.file)return 5;
            if(bytes.empty())return 0;
            const auto written=output.file->write(bytes,0);
            return written.error?written.error:written.bytes!=bytes.size()?112U:0U;
        };
        const auto read_file=[&](const std::u16string& path,std::uint32_t& error)->std::shared_ptr<const std::vector<std::uint8_t>>{
            const auto opened=filesystem_.open(host_path(path));
            if(opened.error || !opened.bytes){error=opened.error?opened.error:2U;return nullptr;}
            return opened.bytes;
        };
        // 存成壓縮檔（不壓縮資料的 CAB）：CAB 內的檔名是原始檔名，日期取原始檔的修改時間。
        const auto store_compressed=[&](const std::u16string& source,const std::u16string& target)->std::uint32_t{
            std::uint32_t error=0;const auto bytes=read_file(source,error);if(!bytes)return error;
            const auto info=filesystem_.information(host_path(source));
            const auto [date,time]=dos_date_time(info.error?0:info.metadata.modified);
            const auto leaf=leaf_name(source);const auto name=utf16_to_utf8(leaf);
            const bool ascii=std::all_of(leaf.begin(),leaf.end(),[](char16_t c){return c<0x80;});
            const auto cabinet=stored_cabinet(*bytes,name,!ascii,date,time);if(!cabinet)return 8;
            return write_file(target,*cabinet,true);
        };
        const auto writable_check=[&]{if(!runtime_.network.external_io)throw HostCallFault("比較模式不允許符號存放區的宿主寫入");};
        if(name=="SymSrvStoreFile" || name=="SymSrvStoreFileW"){
            // (hProcess, SrvPath, File, Flags)：存到 存放區\檔名\索引\檔名（有 index2.txt 時多一層檔名前兩字元），回傳存放後的完整路徑。
            // SYMSTOREOPT_COMPRESS（1）存成 檔名末字元改 '_' 的 CAB；OVERWRITE（2）覆寫既有檔案；RETURNINDEX（4）只回傳索引字串、不存放；
            // POINTER（8）在同一目錄寫 file.ptr（內容 "PATH:" 加原始檔完整路徑）；PASS_IF_EXISTS（0x40）既有檔案視為成功。
            // SrvPath 為 NULL 時用工作階段的搜尋路徑；寫到第一個本機存放區，只有網址存放區時 ERROR_NOT_SUPPORTED。
            if(arg(0) && !runtime_.symbol_sessions.contains(arg(0)))return fail(6);
            const auto flags=static_cast<std::uint32_t>(arg(3));
            if(!arg(2) || (flags&~0x4fU))return fail(87);
            const auto file=read_text(memory,arg(2));const auto leaf=leaf_name(file);if(leaf.empty())return fail(87);
            std::uint32_t error=0;const auto index=index_of(file,error);if(!index)return fail(error);
            const auto index_text=index_string(*index);
            if(flags&4U)return result_text(index_text);
            std::u16string path;
            if(arg(1))path=read_text(memory,arg(1));
            else if(const auto found=session_path(arg(0)))path=*found;
            const auto roots=store_roots(path,true);
            if(roots.local.empty())return fail(roots.remote?50U:87U);
            writable_check();
            const auto& root=roots.local.front();
            auto store=root;if(exists(join_path(store,u"index2.txt")))store=join_path(store,leaf.substr(0,2));
            const auto directory=join_path(join_path(store,leaf),index_text);
            const auto target=normalized_windows_path(join_path(directory,(flags&8U)?std::u16string(u"file.ptr"):(flags&1U)?compressed_name(leaf):leaf),runtime_.current_directory);
            if(exists(target) && !(flags&2U)){if(flags&0x40U)return result_text(target);return fail(80);}
            if(const auto created=make_directories(directory))return fail(created);
            if(!exists(join_path(root,u"pingme.txt")))(void)write_file(join_path(root,u"pingme.txt"),{},false); // 新存放區的標記檔
            std::uint32_t result=0;
            if(flags&8U){
                const auto pointer=utf16_to_utf8(u"PATH:"+normalized_windows_path(file,runtime_.current_directory));
                result=write_file(target,{reinterpret_cast<const std::uint8_t*>(pointer.data()),pointer.size()},true);
            }else if(flags&1U)result=store_compressed(file,target);
            else result=filesystem_.copy(host_path(file),host_path(target),false);
            if(result)return fail(result);
            return result_text(target);
        }
        // 補充檔的目錄：存放區\supplement\Node\<副檔名>（同副檔名的補充檔放在同一目錄；沒有副檔名時直接放在 Node 目錄）。
        const auto supplement_directory=[&](const std::u16string& root,const std::u16string& node,const std::u16string& leaf){
            auto directory=join_path(join_path(root,u"supplement"),leaf_name(node));
            if(const auto dot=leaf.find_last_of(u'.');dot!=leaf.npos && dot+1<leaf.size())directory=join_path(directory,leaf.substr(dot+1));
            return directory;
        };
        if(name=="SymSrvStoreSupplement" || name=="SymSrvStoreSupplementW"){
            // (hProcess, SymPath, Node, File, Flags)：只支援 SYMSTOREOPT_COMPRESS。存放區根目錄有唯讀的 Supplement 檔時不可寫入（ERROR_ACCESS_DENIED）。
            if(arg(0) && !runtime_.symbol_sessions.contains(arg(0)))return fail(6);
            const auto flags=static_cast<std::uint32_t>(arg(4));
            if(!arg(2) || !arg(3) || (flags&~1U))return fail(87);
            const auto node=read_text(memory,arg(2)),file=read_text(memory,arg(3));const auto leaf=leaf_name(file);
            if(leaf_name(node).empty() || leaf.empty())return fail(87);
            std::u16string path;
            if(arg(1))path=read_text(memory,arg(1));
            else if(const auto found=session_path(arg(0)))path=*found;
            const auto roots=store_roots(path,true);
            if(roots.local.empty())return fail(roots.remote?50U:87U);
            const auto& root=roots.local.front();
            if(const auto lock=filesystem_.information(host_path(join_path(root,u"Supplement")));!lock.error && !(lock.metadata.attributes&16U) && (lock.metadata.attributes&1U))return fail(5);
            std::uint32_t error=0;if(!read_file(file,error))return fail(error);
            writable_check();
            const auto directory=supplement_directory(root,node,leaf);
            if(const auto created=make_directories(directory))return fail(created);
            const auto target=normalized_windows_path(join_path(directory,(flags&1U)?compressed_name(leaf):leaf),runtime_.current_directory);
            const auto result=(flags&1U)?store_compressed(file,target):filesystem_.copy(host_path(file),host_path(target),false);
            if(result)return fail(result);
            return result_text(target);
        }
        if(name=="SymSrvGetSupplement" || name=="SymSrvGetSupplementW"){
            // (hProcess, SymPath, Node, File)：與 SymSrvStoreSupplement 相同的存放區規則（srv*／symsrv*／cache* 的本機各段與一般目錄）；NULL 用工作階段的搜尋路徑。
            // 只有壓縮檔（CAB，未壓縮或 MSZIP）時展開到第一個存放區的同一位置後回傳；無法展開視為找不到。
            if(arg(0) && !runtime_.symbol_sessions.contains(arg(0)))return fail(6);
            if(!arg(2) || !arg(3))return fail(87);
            const auto node=read_text(memory,arg(2)),leaf=leaf_name(read_text(memory,arg(3)));
            if(leaf_name(node).empty() || leaf.empty())return fail(87);
            std::u16string path;
            if(arg(1))path=read_text(memory,arg(1));
            else if(const auto found=session_path(arg(0)))path=*found;else return fail(6);
            const auto roots=store_roots(path,true);
            for(const auto& root:roots.local){
                const auto directory=supplement_directory(root,node,leaf);
                if(const auto plain=join_path(directory,leaf);exists(plain))return result_text(normalized_windows_path(plain,runtime_.current_directory));
            }
            for(const auto& root:roots.local){
                const auto packed=join_path(supplement_directory(root,node,leaf),compressed_name(leaf));if(!exists(packed))continue;
                std::uint32_t error=0;const auto bytes=read_file(packed,error);if(!bytes)continue;
                const auto expanded=cabinet_first_file(*bytes);if(!expanded)continue;
                writable_check();
                const auto directory=supplement_directory(roots.local.front(),node,leaf);
                if(const auto created=make_directories(directory))return fail(created);
                const auto target=normalized_windows_path(join_path(directory,leaf),runtime_.current_directory);
                if(const auto result=write_file(target,*expanded,true))return fail(result);
                return result_text(target);
            }
            return fail(2);
        }
        if(name=="SymSrvDeltaName" || name=="SymSrvDeltaNameW"){
            // (hProcess, SymPath, Type, File1, File2)：兩個檔案標頭的索引以 '-' 相接，加上副檔名 Type（例如 3F3D5C755000-3F3D647621000.xml）。
            if(arg(0) && !runtime_.symbol_sessions.contains(arg(0)))return fail(6);
            if(!arg(2) || !arg(3) || !arg(4))return fail(87);
            auto type=read_text(memory,arg(2));if(!type.empty() && type.front()==u'.')type.erase(0,1);if(type.empty())return fail(87);
            std::uint32_t error=0;
            const auto first=index_of(read_text(memory,arg(3)),error);if(!first)return fail(error);
            const auto second=index_of(read_text(memory,arg(4)),error);if(!second)return fail(error);
            return result_text(index_string(*first)+u"-"+index_string(*second)+u"."+type);
        }
        if(name=="SymGetSymbolFile" || name=="SymGetSymbolFileW"){
            // (hProcess, SymPath, ImageFile, Type, SymbolFile, cSymbolFile, DbgFile, cDbgFile)：Type 為 sfImage（0）、sfDbg（1）、sfPdb（2），sfMpd（3）保留。
            // 依映像標頭的索引（映像與 DBG：時間戳記＋映像大小；PDB：CodeView 的 GUID 或簽章＋Age）在符號路徑中找相符的檔案；
            // SymbolFile 收到符號檔名、DbgFile 收到完整路徑，兩者大小以字元計。hProcess 為 0 時 SymPath 不可為 NULL。
            const auto type=static_cast<std::uint32_t>(arg(3));
            if(!arg(2) || type>2 || !arg(4) || !arg(6))return fail(87);
            if(!arg(0) && !arg(1))return fail(87);
            if(arg(0) && !runtime_.symbol_sessions.contains(arg(0)))return fail(6);
            std::u16string path;if(arg(1))path=read_text(memory,arg(1));
            if(path.empty()){if(const auto found=session_path(arg(0)))path=*found;else return fail(87);}
            const auto image=read_text(memory,arg(2));
            std::uint32_t error=0;const auto index=index_of(image,error);if(!index)return fail(error);
            if(index->kind!=FileIndex::Kind::Image)return fail(11);
            FileIndex wanted=*index;std::u16string file;
            if(type==0)file=leaf_name(image);
            else if(type==1){file=leaf_name(index->dbg);wanted.kind=FileIndex::Kind::Dbg;}
            else {file=leaf_name(index->pdb);wanted.kind=FileIndex::Kind::Pdb;}
            if(file.empty())return fail(2);
            const auto wanted_text=index_string(wanted);
            for(const auto& item:search_candidates(path,file,wanted_text,true)){
                const auto resolved=resolve_candidate(item);if(!resolved)continue;
                const auto& candidate=*resolved;
                std::uint32_t candidate_error=0;const auto found=index_of(candidate,candidate_error);
                if(!found || found->kind!=wanted.kind || index_string(*found)!=wanted_text)continue;
                const auto name_bytes=encode(file),path_bytes=encode(candidate);
                if(name_bytes.size()/unit>arg(5) || path_bytes.size()/unit>arg(7))return fail(122);
                memory.write(GuestAddress{arg(4)},name_bytes);memory.write(GuestAddress{arg(6)},path_bytes);return done(1);
            }
            return fail(2);
        }
        if(name.starts_with("SymSrvGetFileIndexInfo")){
            // (File, SYMSRV_INDEX_INFO(W)*, Flags)：sizeofstruct 須為 828（A）／1608（W）。
            const std::uint32_t size=wide?1608U:828U;
            if(!arg(0) || !arg(1) || memory.load(GuestAddress{arg(1)},32)!=size)return fail(87);
            const auto path=read_text(memory,arg(0));std::uint32_t error=0;const auto index=index_of(path,error);if(!index)return fail(error);
            memory.check(GuestAddress{arg(1)},size,Access::Write);std::vector<std::uint8_t> bytes(size);
            const auto put=[&](std::size_t at,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
            const auto put_text=[&](std::size_t at,const std::u16string& text){auto data=encode(text);data.resize(std::min<std::size_t>(data.size(),260*unit));std::copy(data.begin(),data.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));};
            const std::size_t file_at=4,stripped_at=wide?528:268,timestamp_at=stripped_at+4,size_at=stripped_at+8,dbg_at=stripped_at+12,pdb_at=dbg_at+261*unit,guid_at=wide?1584:804;
            put(0,size);put_text(file_at,leaf_name(path));put(stripped_at,index->stripped?1U:0U);put(timestamp_at,index->timestamp);put(size_at,index->size);
            put_text(dbg_at,index->kind==FileIndex::Kind::Dbg?leaf_name(path):index->dbg);put_text(pdb_at,index->kind==FileIndex::Kind::Pdb?leaf_name(path):index->pdb);
            if(index->guid_present)std::copy(index->guid.begin(),index->guid.end(),bytes.begin()+static_cast<std::ptrdiff_t>(guid_at));
            put(guid_at+16,index->sig);put(guid_at+20,index->age);
            memory.write(GuestAddress{arg(1)},bytes);return done(1);
        }
        if(name.starts_with("SymSrvGetFileIndexes")){
            // (File, GUID* Id, DWORD* Val1, DWORD* Val2, Flags)：映像為 {時間戳記}、映像大小；PDB 為 GUID（或簽章）、Age。Val2 為 0。
            if(!arg(0))return fail(87);
            std::uint32_t error=0;const auto index=index_of(read_text(memory,arg(0)),error);if(!index)return fail(error);
            std::array<std::uint8_t,16> id{};std::uint32_t first=0,second=0;
            if(index->kind==FileIndex::Kind::Pdb){if(index->guid_present)id=index->guid;else first=index->sig;second=index->age;}
            else {first=index->timestamp;second=index->size;}
            if(!index->guid_present || index->kind!=FileIndex::Kind::Pdb)for(unsigned i=0;i<4;++i)id[i]=static_cast<std::uint8_t>(first>>(8*i));
            if(arg(1))memory.write(GuestAddress{arg(1)},id);if(arg(2))memory.store(GuestAddress{arg(2)},32,second);if(arg(3))memory.store(GuestAddress{arg(3)},32,0);
            return done(1);
        }
        if(name.starts_with("SymSrvGetFileIndexString")){
            // (hProcess, SrvPath, File, Index, Size, Flags)：符號存放區目錄中的索引字串；Size 以字元計。
            if(!arg(2) || !arg(3))return fail(87);
            std::uint32_t error=0;const auto index=index_of(read_text(memory,arg(2)),error);if(!index)return fail(error);
            const auto bytes=encode(index_string(*index));if(arg(4)<bytes.size()/unit)return fail(122);
            memory.write(GuestAddress{arg(3)},bytes);return done(1);
        }
    }catch(const MemoryFault&){return fail(998);}
    catch(const std::bad_alloc&){return fail(8);}
    catch(const std::invalid_argument&){return fail(87);}
    throw HostCallFault("未知的 dbghelp 檔案工具："+std::string(name));
}
bool dbghelp_file_tool(std::string_view name){
    if(name=="FindFileInPath" || name=="FindFileInSearchPath")return true;
    for(const auto* candidate:{"SymMatchFileName","SymSetHomeDirectory","SymGetHomeDirectory","EnumDirTree","SymSrvGetFileIndexInfo","SymSrvGetFileIndexes","SymSrvGetFileIndexString","SymSrvIsStore","SymFindFileInPath",
                               "SymSrvStoreFile","SymSrvStoreSupplement","SymSrvGetSupplement","SymSrvDeltaName","SymGetSymbolFile"}){
        const std::string_view base(candidate);if(name==base || (name.size()==base.size()+1 && name.starts_with(base) && name.back()=='W'))return true;}
    return false;
}
}
