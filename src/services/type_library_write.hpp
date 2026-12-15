#pragma once
// MSFT 型別庫格式的寫入（oleaut32 CreateTypeLib／CreateTypeLib2 的 SaveAllChanges），與 type_library.cpp 的讀取器逐欄對應。
// 輸入是 type_library.hpp 的 Library 模型：內部型別與外部參照（external_references）的 reference 可以是任意互不相同的值，寫入時依 MSFT
// 重新編號——內部型別的 HREFTYPE 為型別資訊表內的位移（第 i 個型別＝i×100），外部型別為匯入資訊表內的位移 | 1。
// 版面：84 位元組檔頭（有 help DLL 時多 4 位元組）、型別資訊位移陣列、15 個區段的目錄（每項 16 位元組）、15 個區段，最後是每個型別的
// 成員資料（函式與變數記錄、成員識別碼、名稱與記錄位移）。區段：0 型別資訊（每個 100 位元組）、1 匯入資訊（12）、2 匯入檔案、
// 3 coclass 實作清單（16）、4 GUID 雜湊表（32 項）、5 GUID 表（24）、6 名稱雜湊表（128 項）、7 名稱表、8 字串表、9 型別描述（8）、
// 10 陣列描述、11 常數、12 自訂資料清單（12）、13～14 保留（空）。
// 限制：名稱與字串以模型中的位元組原樣寫入（引擎的讀取端以 UTF-8 解讀；Windows 以型別庫 LCID 的碼頁解讀，非 ASCII 文字可能不同）。
// 名稱雜湊依 LHashValOfNameSysA 的公式、只折疊 ASCII 大小寫（與 windows_oleaut32_dispatch.cpp 相同限制；讀取端不依賴雜湊）。
// 檔頭與記錄中沒有公開文件的保留欄位填入常見值。不能表示的資料（名稱超過 255 位元組、字串超過 65535 位元組、參照不存在、常數型別
// 不支援、非 coclass 有多個實作介面）丟 Error(invalid_data)。
#include "type_library.hpp"
#include <algorithm>
#include <map>
#include <string_view>

namespace x64arm::typelib {
namespace write_detail {
constexpr std::uint32_t none=UINT32_MAX;
[[noreturn]] inline void unrepresentable(){throw Error(invalid_data,"型別庫內容無法以 MSFT 格式表示");}
inline void put(std::vector<std::uint8_t>& out,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));}
inline void set(std::vector<std::uint8_t>& out,std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)out[at+i]=static_cast<std::uint8_t>(value>>(8*i));}
// 以 0x57 補到 4 的倍數且至少 minimum 位元組（Windows 寫出的填充值）。
inline void pad(std::vector<std::uint8_t>& out,std::size_t start,std::size_t minimum){while(out.size()-start<minimum || (out.size()-start)%4)out.push_back(0x57);}
// LHashValOfNameSysA：低 16 位元為 (37 倍累乘、初值 0x0deadbee) mod 65599，高位元組為 LCID 主要語言群組，SYS_MAC 另設位元 16。
inline std::uint32_t name_hash(std::string_view text,std::uint32_t system,std::uint32_t lcid){
    const auto language=(lcid?lcid:0x409U)&0x3ffU,sublanguage=((lcid?lcid:0x409U)>>10)&0x3fU;std::uint32_t group=16;
    switch(language){
    case 0x05:case 0x0e:case 0x15:case 0x1b:case 0x0a:group=32;break;
    case 0x0d:group=48;break;case 0x11:group=64;break;case 0x12:group=80;break;case 0x04:group=112;break;
    case 0x08:group=128;break;case 0x0f:group=144;break;case 0x1f:group=160;break;
    case 0x14:group=sublanguage==2?176U:16U;break;
    case 0x01:case 0x29:group=208;break;case 0x19:group=224;break;
    default:break;
    }
    std::uint32_t low=0x0deadbeeU;
    for(const auto c:text){const auto b=static_cast<std::uint8_t>(c);low=37U*low+(b>='a' && b<='z'?b-32U:b);}
    low=(low%65599U)&0xffffU;
    return ((group|(system==2?1U:0U))<<16)|low;
}
inline unsigned guid_hash(const Guid& g){unsigned h=0;for(unsigned i=0;i<16;i+=2)h^=g[i]|(static_cast<unsigned>(g[i+1])<<8);return h&0x1fU;}
inline bool zero(const Guid& g){return std::all_of(g.begin(),g.end(),[](std::uint8_t b){return b==0;});}
}

class MsftWriter {
    const Library& lib;
    unsigned unit;
    std::array<std::vector<std::uint8_t>,15> seg;
    std::array<std::uint32_t,32> guid_heads;
    std::array<std::uint32_t,128> name_heads;
    std::map<std::string,std::uint32_t> names,strings;
    std::map<Guid,std::uint32_t> guids;
    std::map<std::vector<std::uint8_t>,std::uint32_t> descriptors;
    std::map<std::uint32_t,std::uint32_t> refs;   // 模型 reference → 檔案 HREFTYPE
    std::uint32_t name_count{},name_chars{};

    std::uint32_t name(std::string_view text,std::uint32_t hreftype){
        using namespace write_detail;
        if(text.empty())return none;if(text.size()>255)unrepresentable();
        auto& s=seg[7];
        if(const auto found=names.find(std::string(text));found!=names.end()){
            const auto at=found->second;
            const auto current=static_cast<std::uint32_t>(s[at])|(static_cast<std::uint32_t>(s[at+1])<<8)|(static_cast<std::uint32_t>(s[at+2])<<16)|(static_cast<std::uint32_t>(s[at+3])<<24);
            if(hreftype!=none && current==none)set(s,at,hreftype,4);
            return found->second;
        }
        const auto at=static_cast<std::uint32_t>(s.size());const auto hash=name_hash(text,lib.system,lib.lcid);const auto slot=hash&0x7fU;
        put(s,hreftype,4);put(s,name_heads[slot],4);put(s,(text.size()&0xffU)|((hash&0xffffU)<<16),4);s.insert(s.end(),text.begin(),text.end());pad(s,at,12);
        name_heads[slot]=at;names.emplace(std::string(text),at);++name_count;name_chars+=static_cast<std::uint32_t>(text.size());return at;
    }
    std::uint32_t string(std::string_view text){
        using namespace write_detail;
        if(text.empty())return none;if(text.size()>0xffff)unrepresentable();
        if(const auto found=strings.find(std::string(text));found!=strings.end())return found->second;
        auto& s=seg[8];const auto at=static_cast<std::uint32_t>(s.size());
        put(s,text.size(),2);s.insert(s.end(),text.begin(),text.end());pad(s,at,8);strings.emplace(std::string(text),at);return at;
    }
    std::uint32_t guid(const Guid& value,std::uint32_t hreftype){
        using namespace write_detail;
        if(const auto found=guids.find(value);found!=guids.end())return found->second;
        auto& s=seg[5];const auto at=static_cast<std::uint32_t>(s.size());const auto slot=guid_hash(value);
        s.insert(s.end(),value.begin(),value.end());put(s,hreftype,4);put(s,guid_heads[slot],4);guid_heads[slot]=at;guids.emplace(value,at);return at;
    }
    // 常數：可放進 26 位元的整數直接編碼在參照值（最高位元＝1、位元 26～30 為 VARTYPE），其餘存在區段 11（VARTYPE 接資料，補到 4 的倍數）。
    std::uint32_t constant(const Constant& value){
        using namespace write_detail;const auto vt=value.vartype;
        switch(vt){
        case 0:case 1:return 0x80000000U|(std::uint32_t{vt}<<26);
        case 16:case 17:return 0x80000000U|(std::uint32_t{vt}<<26)|static_cast<std::uint32_t>(value.bits&0xffU);
        case 2:case 11:case 18:return 0x80000000U|(std::uint32_t{vt}<<26)|static_cast<std::uint32_t>(value.bits&0xffffU);
        case 3:case 10:case 19:case 22:case 23:case 25:
            if((value.bits&0xffffffffU)<0x4000000U)return 0x80000000U|(std::uint32_t{vt}<<26)|static_cast<std::uint32_t>(value.bits&0xffffffffU);
            break;
        case 4:case 24:case 5:case 6:case 7:case 20:case 21:case 64:case 8:break;
        default:unrepresentable();
        }
        auto& s=seg[11];const auto at=static_cast<std::uint32_t>(s.size());put(s,vt,2);
        if(vt==8){
            if(value.text){if(value.text->size()>0x7fffffffU)unrepresentable();put(s,value.text->size(),4);s.insert(s.end(),value.text->begin(),value.text->end());}
            else put(s,none,4);
        }else if(vt==5 || vt==6 || vt==7 || vt==20 || vt==21 || vt==64)put(s,value.bits,8);
        else put(s,value.bits&0xffffffffU,4);
        pad(s,at,0);return at;
    }
    std::uint32_t custom(const std::vector<CustomData>& values){
        using namespace write_detail;
        if(values.empty())return none;std::vector<std::size_t> rows;
        for(const auto& item:values){
            const auto g=guid(item.guid,none),c=constant(item.value);auto& s=seg[12];
            rows.push_back(s.size());put(s,g,4);put(s,c,4);put(s,none,4);
        }
        for(std::size_t i=0;i+1<rows.size();++i)set(seg[12],rows[i]+8,rows[i+1],4);
        return static_cast<std::uint32_t>(rows.front());
    }
    std::uint32_t reference(std::uint32_t model){const auto found=refs.find(model);if(found==refs.end())write_detail::unrepresentable();return found->second;}
    // 型別：簡單型別編碼在參照值（最高位元＝1、高低字組都是 VARTYPE）；指標、SAFEARRAY、固定陣列與使用者定義型別存在區段 9（8 位元組）。
    std::uint32_t type(const Type& value,unsigned depth=0){
        using namespace write_detail;
        if(depth>64)unrepresentable();const auto vt=value.vartype;
        if(vt<=31 && (vt<26 || vt>29))return 0x80000000U|(std::uint32_t{vt}<<16)|vt;
        std::vector<std::uint8_t> row;put(row,0x7fff0000U|vt,4);
        if(vt==26 || vt==27){if(!value.element)unrepresentable();put(row,type(*value.element,depth+1),4);}
        else if(vt==28){
            if(!value.element || value.bounds.empty() || value.bounds.size()>64)unrepresentable();
            const auto element=type(*value.element,depth+1);auto& a=seg[10];const auto at=static_cast<std::uint32_t>(a.size());
            put(a,element,4);put(a,value.bounds.size(),2);put(a,value.element->vartype,2);
            for(const auto& b:value.bounds){put(a,b.count,4);put(a,static_cast<std::uint32_t>(b.lower),4);}
            put(row,at,4);
        }else if(vt==29)put(row,reference(value.reference),4);
        else unrepresentable();
        if(const auto found=descriptors.find(row);found!=descriptors.end())return found->second;
        auto& s=seg[9];const auto at=static_cast<std::uint32_t>(s.size());s.insert(s.end(),row.begin(),row.end());descriptors.emplace(std::move(row),at);return at;
    }
    std::vector<std::uint8_t> members(const TypeInfo& t){
        using namespace write_detail;
        std::vector<std::uint8_t> records;std::vector<std::uint32_t> ids,labels,offsets;
        const std::size_t total=t.functions.size()+t.variables.size();if(total>0xffff)unrepresentable();
        for(std::size_t k=0;k<t.functions.size();++k){
            const auto& f=t.functions[k];const auto n=f.parameters.size();
            if(f.kind>4 || !f.invocation || f.invocation>8 || (f.invocation&(f.invocation-1)) || f.calling_convention>8)unrepresentable();
            const bool custom_any=!f.custom.empty() || std::any_of(f.parameters.begin(),f.parameters.end(),[](const Parameter& p){return !p.custom.empty();});
            const bool defaults=std::any_of(f.parameters.begin(),f.parameters.end(),[](const Parameter& p){return p.default_value.has_value();});
            const bool entry=f.entry_ordinal || f.entry_name;
            const std::size_t optional=custom_any?7+n:f.doc.string_context?6:entry?3:!f.doc.help.empty()?2:f.doc.context?1:0;
            const std::size_t size=24+optional*4+(defaults?n*4:0)+n*12;if(size>0xfffc)unrepresentable();
            const std::uint32_t attrs=f.kind|(std::uint32_t{f.invocation}<<3)|(std::uint32_t{f.calling_convention}<<8)|(defaults?0x1000U:0U)|(f.entry_ordinal?0x2000U:0U)|(custom_any?0x80U:0U);
            // 重建後 FUNCDESC 與其 ELEMDESC、PARAMDESCEX 的大小（資訊用）。
            const std::size_t described=(unit==4?52U:88U)+n*(unit==4?16U:32U)+static_cast<std::size_t>(std::count_if(f.parameters.begin(),f.parameters.end(),[](const Parameter& p){return p.default_value.has_value();}))*(unit==4?24U:32U);
            std::vector<std::uint32_t> extra;
            if(optional>0)extra.push_back(f.doc.context);
            if(optional>1)extra.push_back(string(f.doc.help));
            if(optional>2)extra.push_back(f.entry_ordinal?std::uint32_t{*f.entry_ordinal}:f.entry_name?string(*f.entry_name):none);
            if(optional>3){extra.push_back(none);extra.push_back(none);}
            if(optional>5)extra.push_back(f.doc.string_context);
            if(optional>6){extra.push_back(custom(f.custom));for(const auto& p:f.parameters)extra.push_back(custom(p.custom));}
            std::vector<std::uint32_t> values;std::vector<std::array<std::uint32_t,3>> parameters;
            for(const auto& p:f.parameters){
                if(defaults)values.push_back(p.default_value?constant(*p.default_value):none);
                const auto flags=static_cast<std::uint32_t>(p.default_value?(p.flags|0x20U):(p.flags&~0x20U));
                parameters.push_back({type(p.type),name(p.name,none),flags});
            }
            const auto result=type(f.result);
            const auto at=records.size();
            put(records,size|(k<<16),4);put(records,result,4);put(records,f.flags,4);put(records,f.kind==4?0U:f.vtable_offset,2);
            put(records,std::min<std::size_t>(described,0xffff),2);put(records,attrs,4);put(records,n,2);put(records,static_cast<std::uint16_t>(f.optional_parameters),2);
            for(const auto value:extra)put(records,value,4);
            for(const auto value:values)put(records,value,4);
            for(const auto& p:parameters)for(const auto value:p)put(records,value,4);
            ids.push_back(static_cast<std::uint32_t>(f.id));labels.push_back(name(f.doc.name,none));offsets.push_back(static_cast<std::uint32_t>(at));
        }
        for(std::size_t k=0;k<t.variables.size();++k){
            const auto& v=t.variables[k];if(v.kind>3 || (v.kind==2 && !v.value))unrepresentable();
            const std::size_t optional=v.doc.string_context?20:!v.custom.empty()?16:!v.doc.help.empty()?8:v.doc.context?4:0;
            const auto data=v.kind==2?constant(*v.value):v.instance_offset;const auto value_type=type(v.type);
            std::vector<std::uint32_t> extra;
            if(optional>=4)extra.push_back(v.doc.context);
            if(optional>=8)extra.push_back(string(v.doc.help));
            if(optional>=16){extra.push_back(none);extra.push_back(custom(v.custom));}
            if(optional>=20)extra.push_back(v.doc.string_context);
            const auto at=records.size();
            put(records,(20+optional)|((t.functions.size()+k)<<16),4);put(records,value_type,4);put(records,v.flags,4);put(records,v.kind,2);
            put(records,(unit==4?36U:64U)+(v.kind==2?(unit==4?16U:24U):0U),2);put(records,data,4);
            for(const auto value:extra)put(records,value,4);
            ids.push_back(static_cast<std::uint32_t>(v.id));labels.push_back(name(v.doc.name,none));offsets.push_back(static_cast<std::uint32_t>(at));
        }
        if(!total)return {};
        std::vector<std::uint8_t> block;put(block,records.size(),4);block.insert(block.end(),records.begin(),records.end());
        for(const auto value:ids)put(block,value,4);for(const auto value:labels)put(block,value,4);for(const auto value:offsets)put(block,value,4);
        return block;
    }
public:
    explicit MsftWriter(const Library& source):lib(source),unit(source.system==3?8U:4U){guid_heads.fill(write_detail::none);name_heads.fill(write_detail::none);}
    std::vector<std::uint8_t> run(){
        using namespace write_detail;
        if(lib.system>3 || lib.types.size()>0xffffU || lib.external_references.size()>0xffffU)unrepresentable();
        // 參照重新編號。
        for(std::size_t i=0;i<lib.types.size();++i)if(!refs.emplace(lib.types[i].reference,static_cast<std::uint32_t>(i*100)).second)unrepresentable();
        for(std::size_t j=0;j<lib.external_references.size();++j)if(!refs.emplace(lib.external_references[j].reference,static_cast<std::uint32_t>(j*12)|1U).second)unrepresentable();
        const auto library_guid=guid(lib.guid,0xfffffffeU);
        const auto library_name=name(lib.doc.name,none),help=string(lib.doc.help),help_file=string(lib.help_file),library_custom=custom(lib.custom);
        const bool help_dll=!lib.help_dll.empty();const auto help_dll_offset=help_dll?string(lib.help_dll):none;
        // 匯入檔案與匯入資訊。
        std::vector<std::uint32_t> imports;
        for(const auto& item:lib.imports){
            if(item.file.size()>0x3fff)unrepresentable();
            const auto g=guid(item.guid,none);auto& s=seg[2];const auto at=static_cast<std::uint32_t>(s.size());
            put(s,g,4);put(s,item.lcid,4);put(s,item.major,2);put(s,item.minor,2);put(s,item.file.size()<<2,2);s.insert(s.end(),item.file.begin(),item.file.end());pad(s,at,0);
            imports.push_back(at);
        }
        for(const auto& ref:lib.external_references){
            if(ref.import_index>=imports.size() || ref.kind>7)unrepresentable();
            const auto target=ref.guid?guid(*ref.guid,none):ref.type_index;auto& s=seg[1];
            put(s,(std::uint32_t{ref.kind}<<24)|(ref.guid?0x10000U:0U),4);put(s,imports[ref.import_index],4);put(s,target,4);
        }
        // 型別資訊與成員資料（成員資料的檔案位置在區段大小確定後回填）。
        std::vector<std::vector<std::uint8_t>> blocks;
        for(std::size_t i=0;i<lib.types.size();++i){
            const auto& t=lib.types[i];const auto offset=static_cast<std::uint32_t>(i*100);
            if(t.kind>7 || (t.kind!=5 && t.implementations.size()>1) || ((t.kind==2 || t.kind==6) && !t.implementations.empty()) || (t.kind==6 && !t.alias))unrepresentable();
            const auto g=zero(t.guid)?none:guid(t.guid,offset);const auto label=name(t.doc.name,offset),doc=string(t.doc.help),data_custom=custom(t.custom);
            std::uint32_t datatype1=none,datatype2=0;
            if(t.kind==6)datatype1=type(*t.alias);
            else if(t.kind==2)datatype1=string(t.dll);
            else if(t.kind==5){
                std::vector<std::size_t> rows;
                for(const auto& impl:t.implementations){
                    const auto ref=reference(impl.reference),c=custom(impl.custom);auto& s=seg[3];
                    rows.push_back(s.size());put(s,ref,4);put(s,impl.flags,4);put(s,c,4);put(s,none,4);
                }
                for(std::size_t k=0;k+1<rows.size();++k)set(seg[3],rows[k]+12,rows[k+1],4);
                if(!rows.empty())datatype1=static_cast<std::uint32_t>(rows.front());
            }else if(!t.implementations.empty())datatype1=reference(t.implementations.front().reference);
            if((t.kind==3 || t.kind==4) && !t.implementations.empty()){
                // 高字組：繼承的方法數；低字組：繼承層數（沿本程式庫內的基底介面計算，外部基底算一層）。
                const bool dispatch_only=t.kind==4 && !(t.flags&0x40U);
                const auto own=dispatch_only?0U:static_cast<unsigned>(t.functions.size());const auto slots=t.vtable_size/unit;
                unsigned levels=0;const TypeInfo* current=&t;
                while(current && !current->implementations.empty() && levels<0xffff){
                    ++levels;const auto base=current->implementations.front().reference;
                    const auto next=std::find_if(lib.types.begin(),lib.types.end(),[&](const TypeInfo& x){return x.reference==base;});
                    current=next==lib.types.end()?nullptr:&*next;
                }
                datatype2=((dispatch_only?7U:(slots>own?slots-own:0U))<<16)|levels;
            }
            auto block=members(t);const std::size_t count=t.functions.size()+t.variables.size();
            auto& s=seg[0];
            put(s,t.kind|(std::uint32_t{std::min<std::uint16_t>(t.alignment,31)}<<11),4);put(s,none,4); // 成員資料位置稍後回填
            put(s,count?count*0x40:0,4);put(s,count?(count-1)*0x10:none,4);put(s,3,4);put(s,0,4);
            put(s,t.functions.size()|(t.variables.size()<<16),4);put(s,0,4);put(s,0,4);put(s,0,4);put(s,0,4);
            put(s,g,4);put(s,t.flags,4);put(s,label,4);put(s,t.major|(std::uint32_t{t.minor}<<16),4);put(s,doc,4);
            put(s,t.doc.string_context,4);put(s,t.doc.context,4);put(s,data_custom,4);
            put(s,(t.kind==2 || t.kind==6)?0U:t.implementations.size(),2);put(s,t.vtable_size,2);put(s,t.size,4);
            put(s,datatype1,4);put(s,datatype2,4);put(s,0,4);put(s,none,4);
            blocks.push_back(std::move(block));
        }
        const auto dispatch=lib.dispatch_reference==none?none:[&]{const auto f=refs.find(lib.dispatch_reference);return f==refs.end()?none:f->second;}();
        for(const auto head:guid_heads)put(seg[4],head,4);
        for(const auto head:name_heads)put(seg[6],head,4);
        // 版面。
        const std::size_t header=84+(help_dll?4:0),directory=header+lib.types.size()*4;std::size_t at=directory+240;
        std::array<std::pair<std::uint32_t,std::uint32_t>,15> places{};
        for(unsigned i=0;i<15;++i){
            if(seg[i].empty()){places[i]={none,0};continue;}
            if(seg[i].size()%4 || seg[i].size()>0x7fffffffU)unrepresentable();
            places[i]={static_cast<std::uint32_t>(at),static_cast<std::uint32_t>(seg[i].size())};at+=seg[i].size();
        }
        std::vector<std::size_t> positions;for(const auto& block:blocks){positions.push_back(at);at+=block.size();}
        if(at>0x7fffffffU)unrepresentable();
        for(std::size_t i=0;i<blocks.size();++i)set(seg[0],i*100+4,blocks[i].empty()?at:positions[i],4);
        std::vector<std::uint8_t> out;out.reserve(at);
        put(out,0x5446534dU,4);put(out,0x00010002U,4);put(out,library_guid,4);put(out,lib.lcid,4);put(out,lib.locale,4);
        put(out,lib.system|0x40U|(help_dll?0x100U:0U),4);put(out,lib.major|(std::uint32_t{lib.minor}<<16),4);put(out,lib.flags&~8U,4);
        put(out,lib.types.size(),4);put(out,help,4);put(out,lib.doc.string_context,4);put(out,lib.doc.context,4);
        put(out,name_count,4);put(out,name_chars,4);put(out,library_name,4);put(out,help_file,4);put(out,library_custom,4);
        put(out,0x20,4);put(out,0x80,4);put(out,dispatch,4);put(out,lib.external_references.size(),4);
        if(help_dll)put(out,help_dll_offset,4);
        for(std::size_t i=0;i<lib.types.size();++i)put(out,i*100,4);
        for(const auto& [start,length]:places){put(out,start,4);put(out,length,4);put(out,none,4);put(out,0x0f,4);}
        for(const auto& s:seg)out.insert(out.end(),s.begin(),s.end());
        for(const auto& block:blocks)out.insert(out.end(),block.begin(),block.end());
        return out;
    }
};
inline std::vector<std::uint8_t> write(const Library& lib){return MsftWriter(lib).run();}
}
