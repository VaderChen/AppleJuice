// XPS 套件讀取：ZIP 中央目錄、deflate、交錯部分、關係與內容型別（見 xps_package.hpp）。
#include "xps_package.hpp"
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <zlib.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

namespace x64arm::xps {
namespace {
constexpr std::uint32_t zip_corrupted=0x80511002U,zip_decompression=0x80511004U,zip_unsupported=0x80511008U,
    zip_missing_end=0x8051100FU,zip_duplicate=0x8051100BU,e_outofmemory=0x8007000EU,xps_invalid_markup=0x8052000CU;
[[noreturn]] void fail(std::uint32_t code,const char* reason){throw PackageError{code,reason};}
std::uint16_t u16(std::span<const std::uint8_t> b,std::size_t at){
    if(at>b.size() || b.size()-at<2)fail(zip_corrupted,"ZIP 欄位超出資料範圍");
    return static_cast<std::uint16_t>(b[at]|(b[at+1]<<8));
}
std::uint32_t u32(std::span<const std::uint8_t> b,std::size_t at){
    if(at>b.size() || b.size()-at<4)fail(zip_corrupted,"ZIP 欄位超出資料範圍");
    return std::uint32_t{b[at]}|std::uint32_t{b[at+1]}<<8|std::uint32_t{b[at+2]}<<16|std::uint32_t{b[at+3]}<<24;
}
std::uint64_t u64(std::span<const std::uint8_t> b,std::size_t at){return std::uint64_t{u32(b,at)}|std::uint64_t{u32(b,at+4)}<<32;}
char lower(char c){return c>='A' && c<='Z'?static_cast<char>(c+32):c;}
int hex(char c){return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;}
std::string percent_decode(std::string_view s){
    std::string out;out.reserve(s.size());
    for(std::size_t i=0;i<s.size();++i){
        if(s[i]=='%' && i+2<s.size() && hex(s[i+1])>=0 && hex(s[i+2])>=0){out.push_back(static_cast<char>(hex(s[i+1])*16+hex(s[i+2])));i+=2;}
        else out.push_back(s[i]);
    }
    return out;
}
// 路徑區段正規化：移除 "." 與空區段，".." 往上一層（不越過根）。
std::string normalize_path(std::string_view path){
    std::vector<std::string> parts;std::size_t at=0;
    while(at<=path.size()){
        const auto slash=path.find('/',at);const auto end=slash==std::string_view::npos?path.size():slash;
        const auto segment=path.substr(at,end-at);
        if(segment==".."){if(!parts.empty())parts.pop_back();}
        else if(!segment.empty() && segment!=".")parts.emplace_back(segment);
        if(slash==std::string_view::npos)break;at=slash+1;
    }
    std::string out;for(const auto& p:parts){out.push_back('/');out+=p;}
    return out.empty()?"/":out;
}
std::vector<std::uint8_t> inflate_raw(std::span<const std::uint8_t> input,std::uint64_t expected){
    if(expected>part_limit)fail(e_outofmemory,"部分解壓後超過上限");
    // 多留一個位元組：串流比中央目錄宣告的大時可以察覺。
    std::vector<std::uint8_t> out(static_cast<std::size_t>(expected)+1);
    z_stream stream{};
    if(inflateInit2(&stream,-MAX_WBITS)!=Z_OK)fail(e_outofmemory,"zlib 初始化失敗");
    stream.next_out=out.data();stream.avail_out=static_cast<uInt>(out.size());
    std::size_t consumed=0;int status=Z_OK;
    // avail_in 是 uInt：大於 4 GiB 的輸入分段送入。
    while(status==Z_OK){
        if(!stream.avail_in && consumed<input.size()){
            const auto chunk=std::min<std::size_t>(input.size()-consumed,std::numeric_limits<uInt>::max());
            stream.next_in=const_cast<Bytef*>(input.data()+consumed);stream.avail_in=static_cast<uInt>(chunk);consumed+=chunk;
        }
        status=inflate(&stream,Z_NO_FLUSH);
    }
    const auto produced=static_cast<std::uint64_t>(stream.total_out);inflateEnd(&stream);
    if(status!=Z_STREAM_END)fail(zip_decompression,"deflate 資料錯誤");
    if(produced!=expected)fail(zip_corrupted,"解壓大小與中央目錄不符");
    out.resize(static_cast<std::size_t>(expected));
    return out;
}
struct Entry {std::string name;std::uint16_t method{},flags{};std::uint64_t compressed{},size{},local{};};
std::string xml_attr(xmlNode* n,const char* name){
    xmlChar* v=xmlGetNoNsProp(n,reinterpret_cast<const xmlChar*>(name));std::string out=v?reinterpret_cast<const char*>(v):"";if(v)xmlFree(v);return out;
}
struct XmlDoc {xmlDocPtr doc{};~XmlDoc(){if(doc)xmlFreeDoc(doc);}};
// 不載入外部 DTD、不展開實體、不連網；含 DOCTYPE 的文件視為格式錯誤（防止實體擴張）。
xmlDocPtr parse_xml(std::span<const std::uint8_t> bytes){
    if(bytes.size()>static_cast<std::size_t>(std::numeric_limits<int>::max()))fail(xps_invalid_markup,"XML 過大");
    auto* doc=xmlReadMemory(reinterpret_cast<const char*>(bytes.data()),static_cast<int>(bytes.size()),nullptr,nullptr,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING);
    if(!doc)fail(xps_invalid_markup,"XML 格式錯誤");
    if(doc->intSubset || doc->extSubset){xmlFreeDoc(doc);fail(xps_invalid_markup,"XML 含 DOCTYPE");}
    return doc;
}
std::string lower_text(std::string_view s){std::string out(s);for(auto& c:out)c=lower(c);return out;}
}

std::string part_key(std::string_view name){
    if(const auto hash=name.find('#');hash!=std::string_view::npos)name=name.substr(0,hash);
    return lower_text(name);
}
std::string_view uri_fragment(std::string_view uri){
    const auto hash=uri.find('#');return hash==std::string_view::npos?std::string_view{}:uri.substr(hash+1);
}
std::string resolve_uri(std::string_view base_part,std::string_view uri){
    if(const auto hash=uri.find('#');hash!=std::string_view::npos)uri=uri.substr(0,hash);
    if(const auto query=uri.find('?');query!=std::string_view::npos)uri=uri.substr(0,query);
    while(!uri.empty() && (uri.front()==' ' || uri.front()=='\t'))uri.remove_prefix(1);
    while(!uri.empty() && (uri.back()==' ' || uri.back()=='\t'))uri.remove_suffix(1);
    if(uri.empty())return {};
    // 帶配置的 URI（scheme:）不是套件內部分。
    for(std::size_t i=0;i<uri.size();++i){const char c=uri[i];if(c==':')return {};if(c=='/' || c=='.' || c=='?')break;}
    std::string text=percent_decode(uri);std::replace(text.begin(),text.end(),'\\','/');
    if(!text.empty() && text.front()=='/')return normalize_path(text);
    std::string base(base_part);const auto slash=base.rfind('/');base=slash==std::string::npos?"/":base.substr(0,slash+1);
    return normalize_path(base+text);
}

std::string part_name_from_uri(std::string_view path){
    std::string name=percent_decode(path);std::replace(name.begin(),name.end(),'\\','/');
    if(name.empty() || name.front()!='/')name.insert(name.begin(),'/');
    return name;
}
Package Package::from_parts(std::vector<Part> parts){
    Package package;
    std::size_t total=0;
    for(auto& part:parts){
        if(part.data.size()>part_limit || total>package_limit-part.data.size())fail(e_outofmemory,"套件過大");
        total+=part.data.size();
        auto key=part_key(part.name);
        package.parts_.emplace(std::move(key),std::move(part));
    }
    return package;
}
Package Package::parse(std::span<const std::uint8_t> bytes){
    // 尋找 End of Central Directory（註解最多 65535 位元組）。
    if(bytes.size()<22)fail(zip_missing_end,"資料過短");
    std::size_t eocd=std::string::npos;
    const std::size_t lowest=bytes.size()>22+65535?bytes.size()-22-65535:0;
    for(std::size_t i=bytes.size()-22+1;i-->lowest;)if(u32(bytes,i)==0x06054b50U){eocd=i;break;}
    if(eocd==std::string::npos)fail(zip_missing_end,"找不到 ZIP 中央目錄結尾");
    std::uint64_t count=u16(bytes,eocd+10),directory_size=u32(bytes,eocd+12),directory=u32(bytes,eocd+16);
    if(u16(bytes,eocd+4)!=u16(bytes,eocd+6))fail(zip_unsupported,"不支援分割的 ZIP");
    // ZIP64：結尾定位器在 EOCD 前 20 位元組。
    if((count==0xFFFF || directory_size==0xFFFFFFFFU || directory==0xFFFFFFFFU) && eocd>=20 && u32(bytes,eocd-20)==0x07064b50U){
        const auto record=u64(bytes,eocd-20+8);
        if(record>bytes.size() || u32(bytes,static_cast<std::size_t>(record))!=0x06064b50U)fail(zip_corrupted,"ZIP64 結尾記錄錯誤");
        const auto at=static_cast<std::size_t>(record);count=u64(bytes,at+32);directory_size=u64(bytes,at+40);directory=u64(bytes,at+48);
    }
    if(count>entry_limit)fail(e_outofmemory,"ZIP 項目過多");
    if(directory>bytes.size() || directory_size>bytes.size()-directory)fail(zip_corrupted,"中央目錄超出資料範圍");
    std::vector<Entry> entries;entries.reserve(static_cast<std::size_t>(count));
    std::size_t at=static_cast<std::size_t>(directory);
    for(std::uint64_t i=0;i<count;++i){
        if(u32(bytes,at)!=0x02014b50U)fail(zip_corrupted,"中央目錄項目簽章錯誤");
        Entry e;e.flags=u16(bytes,at+8);e.method=u16(bytes,at+10);e.compressed=u32(bytes,at+20);e.size=u32(bytes,at+24);
        const std::size_t name_length=u16(bytes,at+28),extra_length=u16(bytes,at+30),comment_length=u16(bytes,at+32);e.local=u32(bytes,at+42);
        const auto name_at=at+46;
        if(name_at>bytes.size() || name_length+extra_length+comment_length>bytes.size()-name_at)fail(zip_corrupted,"中央目錄項目超出範圍");
        e.name.assign(reinterpret_cast<const char*>(bytes.data()+name_at),name_length);
        // ZIP64 擴充欄位：依序只出現值為 0xFFFFFFFF 的欄位。
        for(std::size_t x=name_at+name_length,end=x+extra_length;x+4<=end;){
            const auto id=u16(bytes,x),length=u16(bytes,x+2);if(x+4+length>end)break;
            if(id==1){std::size_t p=x+4;const auto take=[&](std::uint64_t& v){if(v==0xFFFFFFFFU){if(p+8>x+4+length)fail(zip_corrupted,"ZIP64 欄位過短");v=u64(bytes,p);p+=8;}};
                take(e.size);take(e.compressed);take(e.local);}
            x+=4+length;
        }
        if(e.flags&1U)fail(zip_unsupported,"不支援加密的 ZIP 項目");
        if(e.method!=0 && e.method!=8)fail(zip_unsupported,"不支援的 ZIP 壓縮方式");
        entries.push_back(std::move(e));at=name_at+name_length+extra_length+comment_length;
    }
    Package package;std::size_t total=0;
    // 交錯部分：名稱為「部分/[n].piece」或「部分/[n].last.piece」，依 n 由 0 起連續。
    struct Pieces {std::map<std::uint64_t,std::vector<std::uint8_t>> chunks;std::optional<std::uint64_t> last;std::string name;};
    std::map<std::string,Pieces> pieces;
    for(const auto& e:entries){
        if(e.name.empty() || e.name.back()=='/')continue; // 目錄項目
        if(e.local>bytes.size() || u32(bytes,static_cast<std::size_t>(e.local))!=0x04034b50U)fail(zip_corrupted,"本機檔頭簽章錯誤");
        const auto local=static_cast<std::size_t>(e.local);
        const std::size_t data_at=local+30+u16(bytes,local+26)+u16(bytes,local+28);
        if(data_at>bytes.size() || e.compressed>bytes.size()-data_at)fail(zip_corrupted,"項目資料超出範圍");
        const auto raw=bytes.subspan(data_at,static_cast<std::size_t>(e.compressed));
        if(e.size>part_limit)fail(e_outofmemory,"部分超過上限");
        std::vector<std::uint8_t> data;
        if(e.method==0){if(e.compressed!=e.size)fail(zip_corrupted,"儲存項目的大小不一致");data.assign(raw.begin(),raw.end());}
        else data=inflate_raw(raw,e.size);
        total+=data.size();if(total>package_limit)fail(e_outofmemory,"套件解壓後超過上限");
        std::string name="/"+percent_decode(e.name);std::replace(name.begin(),name.end(),'\\','/');
        // 交錯部分的片段名稱
        const auto slash=name.rfind('/');const std::string_view leaf=std::string_view(name).substr(slash+1);
        if(leaf.size()>8 && leaf.front()=='[' && slash>0){
            const auto close=leaf.find(']');
            const auto suffix=close==std::string_view::npos?std::string_view{}:leaf.substr(close+1);
            const bool last=lower_text(suffix)==".last.piece",piece=last || lower_text(suffix)==".piece";
            std::uint64_t index=0;bool digits=close!=std::string_view::npos && close>1;
            for(std::size_t i=1;digits && i<close;++i){if(leaf[i]<'0' || leaf[i]>'9' || index>1000000)digits=false;else index=index*10+static_cast<unsigned>(leaf[i]-'0');}
            if(piece && digits){
                const auto owner=name.substr(0,slash);auto& p=pieces[part_key(owner)];p.name=owner;
                if(!p.chunks.emplace(index,std::move(data)).second)fail(zip_duplicate,"交錯片段重複");
                if(last){if(p.last)fail(zip_corrupted,"交錯部分有兩個結尾片段");p.last=index;}
                continue;
            }
        }
        const auto key=part_key(name);
        if(!package.parts_.emplace(key,Part{name,std::move(data),{}}).second)fail(zip_duplicate,"部分名稱重複");
    }
    for(auto& [key,p]:pieces){
        if(!p.last || p.chunks.size()!=*p.last+1 || p.chunks.rbegin()->first!=*p.last)fail(zip_corrupted,"交錯部分不完整");
        std::vector<std::uint8_t> data;std::size_t size=0;for(const auto& [i,c]:p.chunks)size+=c.size();
        if(size>part_limit)fail(e_outofmemory,"部分超過上限");data.reserve(size);
        for(auto& [i,c]:p.chunks)data.insert(data.end(),c.begin(),c.end());
        if(!package.parts_.emplace(key,Part{p.name,std::move(data),{}}).second)fail(zip_duplicate,"部分名稱重複");
    }
    // 內容型別：Default（副檔名）與 Override（部分名稱）。
    if(const auto* types=package.find("/[Content_Types].xml")){
        XmlDoc doc{parse_xml(types->data)};
        for(auto* n=xmlDocGetRootElement(doc.doc)?xmlDocGetRootElement(doc.doc)->children:nullptr;n;n=n->next){
            if(n->type!=XML_ELEMENT_NODE)continue;
            const std::string element=reinterpret_cast<const char*>(n->name);
            if(element=="Default")package.defaults_[lower_text(xml_attr(n,"Extension"))]=xml_attr(n,"ContentType");
            else if(element=="Override")package.overrides_[part_key(xml_attr(n,"PartName"))]=xml_attr(n,"ContentType");
        }
        for(auto& [key,part]:package.parts_){
            if(const auto o=package.overrides_.find(key);o!=package.overrides_.end()){part.content_type=o->second;continue;}
            const auto dot=key.rfind('.');
            if(dot!=std::string::npos && key.find('/',dot)==std::string::npos)
                if(const auto d=package.defaults_.find(key.substr(dot+1));d!=package.defaults_.end())part.content_type=d->second;
        }
    }
    return package;
}
const Part* Package::find(std::string_view name) const {
    const auto found=parts_.find(part_key(name));return found==parts_.end()?nullptr:&found->second;
}
std::optional<std::string> Package::relationship(std::string_view source,std::initializer_list<std::string_view> types) const {
    // 來源 "/" 的關係在 /_rels/.rels；其他部分在同目錄的 _rels/<名稱>.rels。
    std::string rels;
    if(source=="/" || source.empty())rels="/_rels/.rels";
    else {const auto slash=source.rfind('/');rels=std::string(source.substr(0,slash+1))+"_rels/"+std::string(source.substr(slash+1))+".rels";}
    const auto* part=find(rels);if(!part)return std::nullopt;
    XmlDoc doc{parse_xml(part->data)};auto* root=xmlDocGetRootElement(doc.doc);if(!root)return std::nullopt;
    for(const auto type:types)for(auto* n=root->children;n;n=n->next){
        if(n->type!=XML_ELEMENT_NODE || std::strcmp(reinterpret_cast<const char*>(n->name),"Relationship"))continue;
        if(xml_attr(n,"Type")!=type || xml_attr(n,"TargetMode")=="External")continue;
        const auto base=source=="/" || source.empty()?std::string("/"):std::string(source);
        auto target=resolve_uri(base,xml_attr(n,"Target"));if(!target.empty())return target;
    }
    return std::nullopt;
}
}
