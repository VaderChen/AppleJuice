// aclui.dll：存取控制編輯器。CreateSecurityPage／EditSecurity／EditSecurityAdvanced 以呼叫端的 ISecurityInformation
// 取得物件資訊、存取權限清單與安全性描述元，建立記憶體內對話方塊範本的屬性頁（comctl32 CreatePropertySheetPageW／PropertySheetW）。
// 頁面：基本權限（主體清單＋各一般權限的允許／拒絕）、進階權限（DACL 項目）、稽核（SACL 項目）、擁有者、有效權限。
// 套用時 DACL 以標準順序（明確拒絕→明確允許→其他明確→繼承）重建，經 ISecurityInformation::SetSecurity 寫回；
// 帳戶名稱經 LookupAccountNameW／LookupAccountSidW 解析，也接受 S-1-… 字串。
// 限制：不使用 ISecurityInformation2／IEffectivePermission／ISecurityObjectTypeInfo；有效權限只以主體、Everyone、
// Authenticated Users、Users（目前使用者改用權杖群組）計算；物件 ACE 的物件類型不可編輯；頁面文字為引擎介面語言。
#include "x64arm/windows_services.hpp"
#include "x64arm/security_descriptor.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_runtime.hpp"
#include "dialog_template.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace x64arm {
namespace {
// SI_OBJECT_INFO.dwFlags
constexpr std::uint32_t si_edit_owner=1,si_edit_audits=2,si_container=4,si_readonly=8,si_advanced=0x10,si_reset=0x20,si_owner_readonly=0x40,
    si_owner_recurse=0x100,si_no_acl_protect=0x200,si_page_title=0x800,si_reset_dacl_tree=0x4000,si_reset_sacl_tree=0x8000,
    si_object_guid=0x10000,si_edit_effective=0x20000,si_reset_dacl=0x40000,si_reset_sacl=0x80000,si_reset_owner=0x100000,si_view_only=0x400000,
    si_disable_deny_ace=0x80000000U;
// SI_ACCESS.dwFlags
constexpr std::uint32_t access_specific=0x10000,access_general=0x20000,access_container=0x40000,access_property=0x80000;
constexpr std::uint32_t e_invalidarg=0x80070057U,e_fail=0x80004005U;
enum Kind:std::uint32_t{basic=0,permissions=1,audit=2,owner=3,effective=4};
constexpr unsigned none=0xffffU,list_id=1001,add_id=1002,remove_id=1003,caption_id=1004,advanced_id=1005,reset_id=1006,type_id=1007,
    apply_id=1008,protect_id=1009,tree_id=1010,recurse_id=1011,name_edit_id=1012,select_id=1013,row_base=1100,deny_base=1200,label_base=1300;
constexpr std::size_t basic_rows=8,ace_rows=12,effective_rows=26;
using GuidBytes=std::array<std::uint8_t,16>;
using Bytes=std::vector<std::uint8_t>;

struct AccessRight{std::uint32_t mask{},mapped{},flags{};std::u16string name;};
struct InheritType{std::uint32_t flags{};std::u16string name;};
struct AclEntry{Bytes raw;std::uint32_t mapped{};};
struct AcluiPage{
    std::uint64_t info{},instance{},window{};Kind kind{};std::uint32_t type{},flags{};
    std::u16string object;GuidBytes object_type{};
    std::vector<AccessRight> rights;std::size_t default_right{};std::vector<InheritType> inherit;
    std::vector<std::size_t> rows;     // 頁面上顯示的權限（rights 索引）
    std::vector<std::uint64_t> blocks; // 範本、標題與 PROPSHEETPAGEW
    bool has_apply{};
    std::uint8_t inherit_flags{};      // 新增明確 ACE 的繼承旗標：容器 OI｜CI 經 MapGeneric 調整（例如登錄機碼只有 CI）
    // 目前編輯中的描述元（GetSecurity 取得）
    Bytes owner,original_owner;std::vector<AclEntry> acl;std::vector<Bytes> preserved;std::uint16_t control{};
    bool null_acl{},protect{},loaded_protect{},failed{};
    std::vector<Bytes> principals,candidates;std::map<Bytes,std::u16string> names;
    std::ptrdiff_t selected{-1};Bytes subject;bool dirty{},tree{},recurse{};
};
}
struct AcluiState{std::map<std::uint64_t,AcluiPage> pages;std::uint64_t next{1};std::map<std::uint64_t,std::u16string> entered;};
namespace {
std::uint32_t le32(std::span<const std::uint8_t> b,std::size_t at){
    return static_cast<std::uint32_t>(b[at])|static_cast<std::uint32_t>(b[at+1])<<8|static_cast<std::uint32_t>(b[at+2])<<16|static_cast<std::uint32_t>(b[at+3])<<24;
}
void put32(Bytes& b,std::size_t at,std::uint32_t v){for(unsigned i=0;i<4;++i)b[at+i]=static_cast<std::uint8_t>(v>>(8*i));}
// ACE 內 SID 的位置：物件 ACE 在 Flags 之後依序有 ObjectType／InheritedObjectType。
std::size_t sid_offset(const Bytes& ace){
    if(!security::object_ace_type(ace[0]))return 8;
    if(ace.size()<12)return ace.size();
    const auto flags=le32(ace,8);return 12U+((flags&1U)?16U:0U)+((flags&2U)?16U:0U);
}
Bytes ace_sid(const Bytes& ace){
    if(ace.size()<8)return {};
    const auto at=sid_offset(ace);if(at+8>ace.size())return {};
    const std::size_t length=8U+4U*ace[at+1];if(ace[at+1]>15 || at+length>ace.size())return {};
    return Bytes(ace.begin()+static_cast<std::ptrdiff_t>(at),ace.begin()+static_cast<std::ptrdiff_t>(at+length));
}
bool inherited(const AclEntry& e){return e.raw[1]&0x10U;}
bool inherit_only(const AclEntry& e){return e.raw[1]&0x08U;}
unsigned base_kind(const AclEntry& e){return security::ace_base_kind(e.raw[0]);}
Bytes make_ace(std::uint8_t type,std::uint8_t flags,std::uint32_t mask,const Bytes& sid){
    Bytes ace(8+sid.size());ace[0]=type;ace[1]=flags;ace[2]=static_cast<std::uint8_t>(ace.size());ace[3]=static_cast<std::uint8_t>(ace.size()>>8);
    put32(ace,4,mask);std::copy(sid.begin(),sid.end(),ace.begin()+8);return ace;
}
Bytes known_sid(std::uint8_t authority,std::initializer_list<std::uint32_t> subs){
    Bytes sid(8+4*subs.size());sid[0]=1;sid[1]=static_cast<std::uint8_t>(subs.size());sid[7]=authority;
    std::size_t i=0;for(const auto v:subs)put32(sid,8+4*i++,v);return sid;
}
const Bytes& everyone(){static const Bytes sid=known_sid(1,{0});return sid;}
const Bytes& authenticated_users(){static const Bytes sid=known_sid(5,{11});return sid;}
const Bytes& builtin_users(){static const Bytes sid=known_sid(5,{32,545});return sid;}
const Bytes& administrators(){static const Bytes sid=known_sid(5,{32,544});return sid;}
std::u16string sid_text(const Bytes& sid){
    if(sid.size()<8)return u"";
    std::uint64_t authority=0;for(unsigned i=2;i<8;++i)authority=(authority<<8)|sid[i];
    std::string s="S-"+std::to_string(sid[0])+"-"+std::to_string(authority);
    for(std::size_t i=0;i<static_cast<std::size_t>(sid[1]) && 12+4*i<=sid.size();++i)s+="-"+std::to_string(le32(sid,8+4*i));
    return utf8_to_utf16(s);
}
// S-1-<識別碼授權>-<子授權>…（最多 15 個子授權；授權可用十進位或 0x 十六進位）。
std::optional<Bytes> parse_sid_text(std::u16string_view text){
    if(text.size()<5 || (text[0]!=u'S' && text[0]!=u's') || text[1]!=u'-')return std::nullopt;
    std::vector<std::uint64_t> parts;std::size_t i=2;
    while(i<=text.size()){
        std::uint64_t value=0;std::size_t digits=0;bool hex=false;
        if(i+1<text.size() && text[i]==u'0' && (text[i+1]==u'x' || text[i+1]==u'X')){hex=true;i+=2;}
        for(;i<text.size() && text[i]!=u'-';++i,++digits){
            const auto c=text[i];unsigned d=0;
            if(c>=u'0' && c<=u'9')d=static_cast<unsigned>(c-u'0');
            else if(hex && c>=u'a' && c<=u'f')d=static_cast<unsigned>(c-u'a')+10U;
            else if(hex && c>=u'A' && c<=u'F')d=static_cast<unsigned>(c-u'A')+10U;
            else return std::nullopt;
            value=value*(hex?16U:10U)+d;if(value>0xffffffffffffULL)return std::nullopt;
        }
        if(!digits)return std::nullopt;
        parts.push_back(value);++i;
    }
    if(parts.size()<2 || parts.size()>17 || parts[0]!=1)return std::nullopt;
    Bytes sid(8+4*(parts.size()-2));sid[0]=1;sid[1]=static_cast<std::uint8_t>(parts.size()-2);
    for(unsigned k=0;k<6;++k)sid[2+k]=static_cast<std::uint8_t>(parts[1]>>(8*(5-k)));
    for(std::size_t k=2;k<parts.size();++k){if(parts[k]>0xffffffffULL)return std::nullopt;put32(sid,8+4*(k-2),static_cast<std::uint32_t>(parts[k]));}
    return sid;
}
bool well_known_group(const Bytes& sid){
    // Everyone、CREATOR／NT AUTHORITY 的固定 RID（非網域帳戶）與 BUILTIN 群組。
    if(sid.size()<12)return true;
    if(sid[7]==1 || sid[7]==3)return true;
    if(sid[7]==5){const auto first=le32(sid,8);return first!=21;}
    return false;
}
void canonical(std::vector<AclEntry>& acl){
    std::vector<AclEntry> deny,allow,other,from_parent;
    for(auto& e:acl){
        if(inherited(e))from_parent.push_back(std::move(e));
        else if(base_kind(e)==1)deny.push_back(std::move(e));
        else if(base_kind(e)==0)allow.push_back(std::move(e));
        else other.push_back(std::move(e));
    }
    acl.clear();
    for(auto* part:{&deny,&allow,&other,&from_parent})for(auto& e:*part)acl.push_back(std::move(e));
}
// 基本頁編輯的「主要」ACE：明確、對本物件有效的基本允許／拒絕，且繼承旗標等於頁面預設值（容器 OI｜CI，否則 0）。
// 其他（繼承的、繼承旗標不同的明確項目）只計入 other，不在基本頁修改，以免改變其繼承範圍。
std::uint8_t default_inherit(const AcluiPage& p){return p.inherit_flags;}
struct Masks{std::uint32_t allow{},deny{},allow_other{},deny_other{};};
Masks masks_of(const AcluiPage& p,const Bytes& sid){
    Masks m;
    for(const auto& e:p.acl){
        if((e.raw[0]!=0 && e.raw[0]!=1) || inherit_only(e) || ace_sid(e.raw)!=sid)continue;
        const bool primary=!inherited(e) && (e.raw[1]&0x0fU)==default_inherit(p);
        auto& target=e.raw[0]==0?(primary?m.allow:m.allow_other):(primary?m.deny:m.deny_other);target|=e.mapped;
    }
    return m;
}
// 取消權限 removed：變更前已完整包含、且不是 removed 超集合的其他列保持（SYNCHRONIZE 等共用位元不被連帶移除）。
// opposite：因另一欄勾選 removed 而清除本欄；removed 的子集列也一併清除（允許與拒絕同一列互斥）。
std::uint32_t clear_right(const AcluiPage& p,std::uint32_t mask,std::uint32_t removed,bool opposite=false){
    std::uint32_t kept=mask&~removed;
    for(const auto r:p.rows){
        const auto row=p.rights[r].mapped;
        if(row && (mask&row)==row && (row&removed)!=removed && (!opposite || (row&~removed)!=0))kept|=row;
    }
    return kept;
}
// 頁面上完整勾選的列所涵蓋的位元；遮罩超出部分即「特殊權限」。
std::uint32_t covered_rights(const AcluiPage& p,std::uint32_t mask){
    std::uint32_t covered=0;
    for(const auto r:p.rows){const auto row=p.rights[r].mapped;if(row && (mask&row)==row)covered|=row;}
    return covered;
}
// 以新的允許／拒絕遮罩取代主體的主要 ACE；其他 ACE 保持不變。
void set_principal(AcluiPage& p,const Bytes& sid,std::uint32_t allow,std::uint32_t deny){
    const auto flags=default_inherit(p);
    std::erase_if(p.acl,[&](const AclEntry& e){return (e.raw[0]==0 || e.raw[0]==1) && !inherited(e) && (e.raw[1]&0x0fU)==flags && ace_sid(e.raw)==sid;});
    if(deny)p.acl.push_back({make_ace(1,flags,deny,sid),deny});
    if(allow)p.acl.push_back({make_ace(0,flags,allow,sid),allow});
    canonical(p.acl);
}
void rebuild_principals(AcluiPage& p){
    Bytes chosen;if(p.selected>=0 && static_cast<std::size_t>(p.selected)<p.principals.size())chosen=p.principals[static_cast<std::size_t>(p.selected)];
    p.principals.clear();
    for(const auto& e:p.acl){
        if(base_kind(e)>1)continue;
        auto sid=ace_sid(e.raw);if(sid.empty() || std::find(p.principals.begin(),p.principals.end(),sid)!=p.principals.end())continue;
        p.principals.push_back(std::move(sid));
    }
    const auto found=std::find(p.principals.begin(),p.principals.end(),chosen);
    p.selected=found!=p.principals.end()?found-p.principals.begin():(p.principals.empty()?-1:0);
}
bool readonly(const AcluiPage& p){
    if(p.failed)return true;
    const bool view=(p.flags&(si_readonly|si_view_only))!=0;
    switch(p.kind){
    case owner:return view || !(p.flags&si_edit_owner) || (p.flags&si_owner_readonly);
    case audit:return view || !(p.flags&si_edit_audits);
    case effective:return true;
    default:return view;
    }
}
bool resettable(const AcluiPage& p){
    const auto f=p.flags;
    switch(p.kind){
    case permissions:return f&(si_reset|si_reset_dacl);
    case audit:return f&(si_reset|si_reset_sacl);
    case owner:return f&(si_reset|si_reset_owner);
    default:return false;
    }
}
std::u16string page_title(const AcluiPage& p,std::u16string custom){
    switch(p.kind){
    case basic:return (p.flags&si_page_title) && !custom.empty()?std::move(custom):std::u16string(u"安全性");
    case permissions:return u"權限";
    case audit:return u"稽核";
    case owner:return u"擁有者";
    default:return u"有效權限";
    }
}
Bytes page_template(const AcluiPage& p,const std::u16string& title){
    DialogTemplate t;
    t.dword(0x40c00040U);t.dword(0);t.word(0);t.word(0);t.word(0);t.word(252);t.word(218);t.word(0);t.word(0);t.text(title);t.word(9);t.text(u"Segoe UI");
    constexpr std::uint32_t text=0U,plain=0x80U,center=0x81U,listbox=0x00a10101U,button=0x00010000U,check=0x00010002U,combo=0x00210003U;
    const auto add=[&](std::uint32_t style,int x,int y,int cx,int cy,unsigned id,std::uint16_t atom,const std::u16string& label){
        t.item(style,x,y,cx,cy,id==none?-1:static_cast<std::int32_t>(id),atom,u"",label);};
    const auto name=[&](std::size_t i)->const std::u16string&{return p.rights[p.rows[i]].name;};
    const bool container=(p.flags&si_container)!=0;
    switch(p.kind){
    case basic:
        add(plain,7,4,238,9,none,0x82,u"物件名稱："+p.object);
        add(text,7,16,238,9,none,0x82,u"群組或使用者名稱(&G)：");
        add(listbox,7,26,238,50,list_id,0x83,u"");
        add(button,137,80,52,14,add_id,0x80,u"新增(&D)...");
        add(button,193,80,52,14,remove_id,0x80,u"移除(&R)");
        add(plain,7,99,146,9,caption_id,0x82,u"權限");
        add(center,153,99,40,9,none,0x82,u"允許");
        if(!(p.flags&si_disable_deny_ace))add(center,197,99,40,9,none,0x82,u"拒絕");
        for(std::size_t i=0;i<p.rows.size();++i){
            const auto y=static_cast<int>(110+11*i);const auto k=static_cast<unsigned>(i);
            add(plain,7,y,146,9,label_base+k,0x82,name(i));
            add(check,169,y,10,9,row_base+k,0x80,u"");
            if(!(p.flags&si_disable_deny_ace))add(check,213,y,10,9,deny_base+k,0x80,u""); // SI_DISABLE_DENY_ACE：沒有拒絕欄
        }
        if(p.flags&si_advanced){
            add(plain,7,206,180,9,none,0x82,u"如需特殊權限或進階設定，請按一下「進階」。");
            add(button,193,202,52,14,advanced_id,0x80,u"進階(&V)");
        }
        break;
    case permissions:case audit:{
        const bool dacl=p.kind==permissions;
        add(text,7,4,238,9,none,0x82,dacl?u"權限項目(&T)：":u"稽核項目(&T)：");
        add(listbox,7,14,238,66,list_id,0x83,u"");
        add(button,7,84,52,14,add_id,0x80,u"新增(&D)...");add(button,63,84,52,14,remove_id,0x80,u"移除(&R)");
        if(resettable(p))add(button,193,84,52,14,reset_id,0x80,u"預設值(&F)");
        add(plain,7,104,30,9,none,0x82,u"類型：");add(combo,37,102,70,60,type_id,0x85,u"");
        if(p.has_apply){add(plain,113,104,40,9,none,0x82,u"套用到：");add(combo,153,102,92,80,apply_id,0x85,u"");}
        for(std::size_t i=0;i<p.rows.size();++i){
            const auto col=static_cast<int>(i%2),row=static_cast<int>(i/2);
            add(check,7+col*120,120+row*10,116,9,row_base+static_cast<unsigned>(i),0x80,name(i));
        }
        if(!(p.flags&si_no_acl_protect))
            add(check,7,182,238,9,protect_id,0x80,dacl?u"包含從此物件的父項繼承的權限(&I)":u"包含從此物件的父項繼承的稽核項目(&I)");
        if(p.flags&(dacl?si_reset_dacl_tree:si_reset_sacl_tree))
            add(check,7,194,238,9,tree_id,0x80,dacl?u"以此物件的可繼承權限取代所有子物件的權限(&P)":u"以此物件的可繼承稽核項目取代所有子物件的稽核項目(&P)");
        break;
    }
    case owner:
        add(plain,7,4,238,9,caption_id,0x82,u"目前的擁有者：");
        add(text,7,20,238,9,none,0x82,u"將擁有者變更為(&O)：");
        add(listbox,7,30,238,90,list_id,0x83,u"");
        if(container && (p.flags&si_owner_recurse))add(check,7,126,238,9,recurse_id,0x80,u"取代子容器與物件的擁有者(&R)");
        if(resettable(p))add(button,193,140,52,14,reset_id,0x80,u"預設值(&F)");
        break;
    case effective:
        add(plain,7,4,238,18,none,0x82,u"下列清單依據物件的存取控制清單，列出所選群組或使用者的有效權限。");
        add(text,7,26,238,9,none,0x82,u"群組或使用者名稱(&N)：");
        add(0x00810880U,7,36,180,12,name_edit_id,0x81,u""); // WS_BORDER｜WS_TABSTOP｜ES_READONLY｜ES_AUTOHSCROLL
        add(button,193,35,52,14,select_id,0x80,u"選取(&S)...");
        add(text,7,54,238,9,none,0x82,u"有效權限(&P)：");
        for(std::size_t i=0;i<p.rows.size();++i){
            const auto col=static_cast<int>(i%2),row=static_cast<int>(i/2);
            add(0x08000002U,7+col*120,66+row*10,116,9,row_base+static_cast<unsigned>(i),0x80,name(i)); // WS_DISABLED｜BS_CHECKBOX
        }
        break;
    }
    t.bytes[8]=static_cast<std::uint8_t>(t.count);t.bytes[9]=static_cast<std::uint8_t>(t.count>>8);
    return t.bytes;
}
Bytes name_template(){
    DialogTemplate t;
    t.dword(0x80000000U|0x00C00000U|0x00080000U|0x80U|0x40U|0x800U);t.dword(0); // WS_POPUP｜WS_CAPTION｜WS_SYSMENU｜DS_MODALFRAME｜DS_SETFONT｜DS_CENTER
    t.word(0);t.word(0);t.word(0);t.word(240);t.word(74);t.word(0);t.word(0);t.text(u"選取使用者或群組");t.word(9);t.text(u"Segoe UI");
    t.item(0x80U,7,7,226,18,-1,0x82,u"",u"輸入物件名稱（例如：Administrators、X64ARM\\user 或 S-1-5-32-545）：");
    t.item(0x00810080U,7,28,226,12,1001,0x81,u"",u"");
    t.item(0x00010001U,122,52,54,14,1,0x80,u"",u"確定");
    t.item(0x00010000U,180,52,54,14,2,0x80,u"",u"取消");
    t.bytes[8]=static_cast<std::uint8_t>(t.count);t.bytes[9]=0;
    return t.bytes;
}
// 有效權限：依 ACL 順序累計允許與拒絕（先決定者優先），擁有者另有 READ_CONTROL｜WRITE_DAC。
std::uint32_t effective_access(const AcluiPage& p,const Bytes& subject,const std::vector<Bytes>& groups,const std::vector<Bytes>& deny_only){
    if(p.null_acl)return 0xffffffffU;
    std::uint32_t granted=0,denied=0;
    const auto member=[&](const std::vector<Bytes>& set,const Bytes& sid){return std::find(set.begin(),set.end(),sid)!=set.end();};
    for(const auto& e:p.acl){
        const auto kind=base_kind(e);if(kind>1 || inherit_only(e))continue;
        if(security::object_ace_type(e.raw[0]) && e.raw.size()>=12 && (le32(e.raw,8)&1U))continue; // 只套用到特定物件類型
        const auto sid=ace_sid(e.raw);
        if(!(sid==subject || member(groups,sid) || (kind==1 && member(deny_only,sid))))continue;
        if(kind==0)granted|=e.mapped&~denied;else denied|=e.mapped&~granted;
    }
    if(!p.owner.empty() && p.owner==subject)granted|=0x00060000U;
    return granted;
}
std::u16string hresult_text(std::uint32_t hr){char text[16];std::snprintf(text,sizeof text,"0x%08X",hr);return utf8_to_utf16(text);}
}

std::span<const WindowsServiceDescriptor> aclui_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"aclui.dll","CreateSecurityPage",1},{"aclui.dll","EditSecurity",2},{"aclui.dll","EditSecurityAdvanced",3,0,0,0x4},
        {"internal-aclui","Page",2,0,0,0x2},{"internal-aclui","Sheet",3,0,0,0x4},
        {"internal-aclui","PageProc",4,0,0,0x2},{"internal-aclui","PageCallback",3,0,0,0x2},{"internal-aclui","NameProc",4,0,0,0x2},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_aclui(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!aclui_)aclui_=std::make_shared<AcluiState>();
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    // 續行完成後以進入點狀態重入一次取回結果；下列前置檢查讀的狀態（頁面紀錄、視窗）可能已被續行改變，先取回才不會留下過期續行。
    for(const std::string_view kind:{"AcluiName","AcluiCallback","AcluiCreatePage","AcluiSheet","AcluiPageProc"})
        if(service_callback::completed(this,threads_.current,kind,state))
            return nested_continuation(state,memory,kind,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{
                throw HostCallFault("aclui 續行不應重新開始");});

    // ── NameProc：選取使用者或群組的輸入對話方塊 ──
    if(family=="internal-aclui" && name=="NameProc"){
        const auto message=static_cast<std::uint32_t>(arg(1));const auto command=static_cast<std::uint32_t>(arg(2)&0xffffU);
        if(message==0x110)return finish(1);
        if(message!=0x111 || (command!=1 && command!=2))return finish(0);
        return nested_continuation(state,memory,"AcluiName",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const auto window=call(0);const auto id=call(2)&0xffffU;
            if(id==1){
                GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(512);
                if(buffer){
                    m.store(GuestAddress{buffer},16,0);
                    (void)co_await service_callback::call(resolve("user32.dll","GetDlgItemTextW").value,{window,1001,buffer,256});
                    aclui_->entered[threads_.current]=read_utf16_truncated(m,GuestAddress{buffer},255);
                }
            }
            (void)co_await service_callback::call(resolve("user32.dll","EndDialog").value,{window,id==1?1U:0U});
            call.return_to(s,1);co_return std::optional<std::uint32_t>{};
        });
    }

    // ── PageCallback(hwnd, uMsg, PROPSHEETPAGEW*)：PSPCB_ADDREF 0／RELEASE 1／CREATE 2 ──
    if(family=="internal-aclui" && name=="PageCallback"){
        const auto message=static_cast<std::uint32_t>(arg(1));
        if(message!=1 && message!=2)return finish(1);
        const auto id=arg(2)?memory.load(GuestAddress{arg(2)+8U+5U*unit},bits):0;
        if(!aclui_->pages.contains(id))return finish(message==2?1:0);
        return nested_continuation(state,memory,"AcluiCallback",[this,service,id](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned u=x86_?4U:8U;const auto b=static_cast<std::uint8_t>(u*8);
            const auto message=static_cast<std::uint32_t>(call(1));
            const auto found=aclui_->pages.find(id);if(found==aclui_->pages.end()){call.return_to(s,message==2?1:0);co_return std::optional<std::uint32_t>{};}
            const auto info=found->second.info;const auto type=found->second.type;
            const auto method=[&](unsigned index){return m.load(GuestAddress{m.load(GuestAddress{info},b)+index*u},b);};
            (void)co_await service_callback::call(method(9),{info,call(0),message,type}); // PropertySheetPageCallback
            if(message==1){
                (void)co_await service_callback::call(method(2),{info}); // Release
                if(const auto again=aclui_->pages.find(id);again!=aclui_->pages.end()){
                    const auto blocks=again->second.blocks;aclui_->pages.erase(again);
                    for(const auto block:blocks)if(block)(void)free_heap(m,block,s);
                }
            }
            call.return_to(s,message==2?1:0);co_return std::optional<std::uint32_t>{};
        });
    }

    // ── Page(psi, kind｜type<<8) 與 CreateSecurityPage(psi)：建立一個屬性頁 ──
    if((family=="internal-aclui" && name=="Page") || name=="CreateSecurityPage"){
        if(!arg(0)){last_error_=87;return finish(0);}
        return nested_continuation(state,memory,"AcluiCreatePage",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned u=x86_?4U:8U;const auto b=static_cast<std::uint8_t>(u*8);
            const auto info=call(0);const auto code=std::string_view(service.symbol)=="Page"?static_cast<std::uint32_t>(call(1)):0U;
            const auto finish_page=[&](std::uint64_t value,std::uint32_t error){last_error_=error;call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto kind=static_cast<Kind>(std::min<std::uint32_t>(code&0xffU,4U));
            const auto api=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
            const auto method=[&](unsigned index){return m.load(GuestAddress{m.load(GuestAddress{info},b)+index*u},b);};
            GuestScratch scratch(*this,m,s);
            const auto object_info=scratch.allocate(5U*u+16U),slots=scratch.allocate(4U*u),guid=scratch.allocate(16),text=scratch.allocate(512),map=scratch.allocate(8);
            if(!object_info || !slots || !guid || !text || !map)co_return finish_page(0,8);
            m.fill(GuestAddress{object_info},0,5U*u+16U);m.fill(GuestAddress{guid},0,16);
            AcluiPage page;page.info=info;page.kind=kind;
            page.type=(code>>8)&0xffU;
            if(!(code>>8))page.type=kind==basic?0U:kind==permissions?1U:kind==audit?2U:kind==owner?3U:4U;
            // GetObjectInformation(SI_OBJECT_INFO*)
            if(co_await service_callback::call(method(3),{info,object_info})&0x80000000U)co_return finish_page(0,13);
            std::u16string custom_title;bool unreadable=false;
            try{
                page.flags=static_cast<std::uint32_t>(m.load(GuestAddress{object_info},32));page.instance=m.load(GuestAddress{object_info+u},b);
                if(const auto p=m.load(GuestAddress{object_info+3U*u},b))page.object=read_utf16_truncated(m,GuestAddress{p},1024);
                if(const auto p=m.load(GuestAddress{object_info+4U*u},b);p && (page.flags&si_page_title))custom_title=read_utf16_truncated(m,GuestAddress{p},256);
                m.read(GuestAddress{object_info+5U*u},std::span<std::uint8_t>(page.object_type));
            }catch(const MemoryFault&){unreadable=true;}
            if(unreadable)co_return finish_page(0,998);
            if(page.flags&si_object_guid)m.write(GuestAddress{guid},std::span<const std::uint8_t>(page.object_type));
            const bool container=(page.flags&si_container)!=0;
            page.inherit_flags=container?3U:0U; // OBJECT_INHERIT｜CONTAINER_INHERIT；MapGeneric 可再調整
            const auto string_at=[&](std::uint64_t pointer)->service_callback::Task<std::u16string>{
                if(!pointer)co_return std::u16string{};
                if(pointer<=0xffffU){ // MAKEINTRESOURCE：自 hInstance 的字串表載入
                    m.store(GuestAddress{text},16,0);
                    const auto count=co_await service_callback::call(api("user32.dll","LoadStringW"),{page.instance,pointer,text,255});
                    co_return count?read_utf16_truncated(m,GuestAddress{text},255):std::u16string{};
                }
                try{co_return read_utf16_truncated(m,GuestAddress{pointer},256);}catch(const MemoryFault&){}
                co_return std::u16string{};
            };
            // GetAccessRights(pguidObjectType, dwFlags, SI_ACCESS**, ULONG*, ULONG*)
            if(kind!=owner){
                const std::uint32_t request=kind==basic?0U:kind==audit?(si_advanced|si_edit_audits):si_advanced;
                m.fill(GuestAddress{slots},0,4U*u);
                if(co_await service_callback::call(method(6),{info,guid,request,slots,slots+u,slots+2U*u})&0x80000000U)co_return finish_page(0,13);
                const auto array=m.load(GuestAddress{slots},b);const auto count=std::min<std::uint64_t>(m.load(GuestAddress{slots+u},32),1024);
                page.default_right=static_cast<std::size_t>(m.load(GuestAddress{slots+2U*u},32));
                for(std::uint64_t i=0;array && i<count;++i){
                    const auto at=array+i*4U*u;AccessRight right;std::uint64_t label=0;
                    try{
                        right.mask=static_cast<std::uint32_t>(m.load(GuestAddress{at+u},32));label=m.load(GuestAddress{at+2U*u},b);
                        right.flags=static_cast<std::uint32_t>(m.load(GuestAddress{at+3U*u},32));
                    }catch(const MemoryFault&){break;}
                    right.name=co_await string_at(label);
                    // MapGeneric(pguid, UCHAR* aceFlags, ACCESS_MASK*)
                    m.store(GuestAddress{map},32,container?3U:0U);m.store(GuestAddress{map+4},32,right.mask);
                    (void)co_await service_callback::call(method(7),{info,guid,map,map+4});
                    right.mapped=static_cast<std::uint32_t>(m.load(GuestAddress{map+4},32));
                    // 提供者可調整 ACE 旗標（UCHAR）；第一次對應的結果作為新增明確 ACE 的繼承旗標（不採用 INHERIT_ONLY）。
                    if(container && page.rights.empty())page.inherit_flags=static_cast<std::uint8_t>(m.load(GuestAddress{map},8)&7U);
                    page.rights.push_back(std::move(right));
                }
                if(page.default_right>=page.rights.size())page.default_right=0;
            }
            // GetInheritTypes(SI_INHERIT_TYPE**, ULONG*)：僅容器的進階項目頁需要「套用到」。
            if(container && (kind==permissions || kind==audit)){
                m.fill(GuestAddress{slots},0,2U*u);
                if(!(co_await service_callback::call(method(8),{info,slots,slots+u})&0x80000000U)){
                    const auto array=m.load(GuestAddress{slots},b);const auto count=std::min<std::uint64_t>(m.load(GuestAddress{slots+u},32),256);
                    for(std::uint64_t i=0;array && i<count;++i){
                        const auto at=array+i*3U*u;InheritType type;std::uint64_t label=0;
                        try{type.flags=static_cast<std::uint32_t>(m.load(GuestAddress{at+u},32));label=m.load(GuestAddress{at+2U*u},b);}catch(const MemoryFault&){break;}
                        type.name=co_await string_at(label);page.inherit.push_back(std::move(type));
                    }
                }
                page.has_apply=!page.inherit.empty();
            }
            // 頁面上的權限列：基本頁取一般權限、進階頁取特定權限（沒有時改用一般權限）、有效權限頁取兩者。
            const auto usable=[&](const AccessRight& r){return !(r.flags&access_property) && (container || !(r.flags&access_container)) && r.mapped;};
            const auto collect=[&](std::uint32_t want,std::size_t limit){
                page.rows.clear();
                for(std::size_t i=0;i<page.rights.size() && page.rows.size()<limit;++i)if(usable(page.rights[i]) && (page.rights[i].flags&want))page.rows.push_back(i);};
            if(kind==basic)collect(access_general,basic_rows);
            else if(kind==permissions || kind==audit){collect(access_specific,ace_rows);if(page.rows.empty())collect(access_general,ace_rows);}
            else if(kind==effective)collect(access_specific|access_general,effective_rows);
            // 範本、標題與 PROPSHEETPAGEW（V1：PSP_DLGINDIRECT｜PSP_USETITLE｜PSP_USECALLBACK）配置在程序堆積，PSPCB_RELEASE 時釋放。
            const auto title=page_title(page,custom_title);
            std::vector<std::uint64_t> blocks;bool failed=false;
            const auto heap=[&](const Bytes& bytes)->std::uint64_t{
                const auto at=allocate_heap(m,bytes.size());if(!at){failed=true;return 0;}blocks.push_back(at);m.write(GuestAddress{at},bytes);return at;};
            Bytes title_bytes;for(const auto c:title){title_bytes.push_back(static_cast<std::uint8_t>(c));title_bytes.push_back(static_cast<std::uint8_t>(c>>8));}
            title_bytes.push_back(0);title_bytes.push_back(0);
            const auto resource=heap(page_template(page,title)),title_at=heap(title_bytes);
            const unsigned page_size=x86_?40U:72U;const auto page_at=heap(Bytes(page_size,0));
            if(failed || aclui_->pages.size()>=1024){for(const auto block:blocks)(void)free_heap(m,block,s);co_return finish_page(0,8);}
            const auto id=aclui_->next++;
            m.store(GuestAddress{page_at},32,page_size);m.store(GuestAddress{page_at+4},32,0x89U);
            m.store(GuestAddress{page_at+8U+u},b,resource);m.store(GuestAddress{page_at+8U+3U*u},b,title_at);
            m.store(GuestAddress{page_at+8U+4U*u},b,resolve("internal-aclui","PageProc").value);
            m.store(GuestAddress{page_at+8U+5U*u},b,id);
            m.store(GuestAddress{page_at+8U+6U*u},b,resolve("internal-aclui","PageCallback").value);
            page.blocks=blocks;aclui_->pages.emplace(id,std::move(page));
            (void)co_await service_callback::call(method(1),{info}); // AddRef：PSPCB_RELEASE 時 Release
            auto handle=co_await service_callback::call_value(api("comctl32.dll","CreatePropertySheetPageW"),{page_at});if(x86_)handle&=UINT32_MAX;
            if(!handle){
                // 建立失敗時 comctl32 不送 PSPCB_RELEASE。
                (void)co_await service_callback::call(method(2),{info});
                if(const auto again=aclui_->pages.find(id);again!=aclui_->pages.end()){
                    const auto owned=again->second.blocks;aclui_->pages.erase(again);for(const auto block:owned)(void)free_heap(m,block,s);
                }
                co_return finish_page(0,8);
            }
            co_return finish_page(handle,0);
        });
    }

    // ── Sheet(owner, psi, kinds) 與 EditSecurity(owner, psi)／EditSecurityAdvanced(owner, psi, SI_PAGE_TYPE)：以 PropertySheetW 顯示 ──
    if((family=="internal-aclui" && name=="Sheet") || name=="EditSecurity" || name=="EditSecurityAdvanced"){
        const bool advanced=name=="EditSecurityAdvanced";
        if(!arg(1)){if(advanced)return finish(e_invalidarg);if(name=="EditSecurity")last_error_=87;return finish(name=="Sheet"?UINT64_MAX:0);}
        if(advanced && static_cast<std::uint32_t>(arg(2))>6)return finish(e_invalidarg);
        return nested_continuation(state,memory,"AcluiSheet",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned u=x86_?4U:8U;const auto b=static_cast<std::uint8_t>(u*8);
            const std::string_view symbol=service.symbol;const auto window=call(0),info=call(1);
            // 頁面清單：(kind, SI_PAGE_TYPE)
            std::vector<std::pair<Kind,std::uint32_t>> kinds;
            if(symbol=="EditSecurity")kinds.emplace_back(basic,0U);
            else if(symbol=="EditSecurityAdvanced"){
                const auto type=static_cast<std::uint32_t>(call(2));
                constexpr std::array<Kind,7> map{basic,permissions,audit,owner,effective,owner,basic};
                kinds.emplace_back(map[type],type);
            }else{
                const auto mask=static_cast<std::uint32_t>(call(2));
                for(const Kind k:{basic,permissions,audit,owner,effective})if(mask&(1U<<k))kinds.emplace_back(k,static_cast<std::uint32_t>(k==basic?0U:k));
            }
            const auto fail=[&](){
                if(symbol=="EditSecurityAdvanced")call.return_to(s,e_fail);else if(symbol=="EditSecurity"){last_error_=8;call.return_to(s,0);}else call.return_to(s,x86_?UINT32_MAX:UINT64_MAX);
                return std::optional<std::uint32_t>{};};
            GuestScratch scratch(*this,m,s);const auto object_info=scratch.allocate(5U*u+16U);if(!object_info)co_return fail();
            m.fill(GuestAddress{object_info},0,5U*u+16U);
            const auto method=[&](unsigned index){return m.load(GuestAddress{m.load(GuestAddress{info},b)+index*u},b);};
            if(co_await service_callback::call(method(3),{info,object_info})&0x80000000U)co_return fail();
            std::u16string object;
            try{if(const auto p=m.load(GuestAddress{object_info+3U*u},b))object=read_utf16_truncated(m,GuestAddress{p},1024);}catch(const MemoryFault&){}
            std::vector<std::uint64_t> handles;
            for(const auto& [kind,type]:kinds){
                auto handle=co_await service_callback::call_value(resolve("internal-aclui","Page").value,{info,static_cast<std::uint64_t>(kind)|(static_cast<std::uint64_t>(type)<<8)});
                if(x86_)handle&=UINT32_MAX;if(handle)handles.push_back(handle);
            }
            if(handles.empty())co_return fail();
            const bool simple=kinds.size()==1 && kinds.front().first==basic;
            const auto caption=scratch.text((simple?u"「"+object+u"」的權限":u"「"+object+u"」的進階安全性設定"));
            const unsigned header_size=x86_?40U:72U;const auto header=scratch.allocate(header_size),list=scratch.allocate(handles.size()*u);
            if(!header || !list || !caption){
                for(const auto handle:handles)(void)co_await service_callback::call(resolve("comctl32.dll","DestroyPropertySheetPage").value,{handle});
                co_return fail();
            }
            m.fill(GuestAddress{header},0,header_size);
            for(std::size_t i=0;i<handles.size();++i)m.store(GuestAddress{list+i*u},b,handles[i]);
            m.store(GuestAddress{header},32,header_size);m.store(GuestAddress{header+4},32,0x2000000U); // PSH_NOCONTEXTHELP
            m.store(GuestAddress{header+8},b,window);m.store(GuestAddress{header+8+3*u},b,caption);
            m.store(GuestAddress{header+8+4*u},32,handles.size());m.store(GuestAddress{header+8+6*u},b,list);
            const auto result=static_cast<std::int32_t>(co_await service_callback::call(resolve("comctl32.dll","PropertySheetW").value,{header}));
            if(result<0){
                // 屬性表在接手頁面前失敗（例如擁有者視窗無效）時不會銷毀頁面；已由屬性表銷毀的代碼不會重用，DestroyPropertySheetPage 只回 FALSE。
                const auto failure=last_error_;
                for(const auto handle:handles)(void)co_await service_callback::call(resolve("comctl32.dll","DestroyPropertySheetPage").value,{handle});
                last_error_=failure?failure:8;
            }
            if(symbol=="EditSecurityAdvanced")call.return_to(s,result<0?e_fail:0U);
            else if(symbol=="EditSecurity")call.return_to(s,result<0?0U:1U);
            else call.return_to(s,static_cast<std::uint64_t>(static_cast<std::int64_t>(result))&(x86_?UINT32_MAX:UINT64_MAX));
            co_return std::optional<std::uint32_t>{};
        });
    }

    // ── PageProc(hwnd, message, wParam, lParam)：各頁的對話方塊程序 ──
    if(family=="internal-aclui" && name=="PageProc"){
        const auto window=arg(0);const auto message=static_cast<std::uint32_t>(arg(1));
        if(message==2){for(auto& [id,page]:aclui_->pages)if(page.window==window)page.window=0;return finish(0);}
        if(message!=0x110){
            const auto found=std::find_if(aclui_->pages.begin(),aclui_->pages.end(),[&](const auto& item){return item.second.window==window;});
            if(found==aclui_->pages.end())return finish(0);
            if(message==0x111){
                const auto control=static_cast<unsigned>(arg(2)&0xffffU),code=static_cast<unsigned>((arg(2)>>16)&0xffffU);
                const bool selection=(control==list_id || control==type_id || control==apply_id) && code==1; // LBN／CBN_SELCHANGE
                const bool click=code==0 && control!=list_id && control!=type_id && control!=apply_id &&
                    ((control>=add_id && control<=select_id) || (control>=row_base && control<row_base+effective_rows) || (control>=deny_base && control<deny_base+basic_rows));
                if(!selection && !click)return finish(0);
            }else if(message==0x4e){
                if(!arg(3))return finish(0);
                const auto code=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)+2U*unit},32));
                if(code!=0xffffff36U && code!=0xffffff38U)return finish(0); // PSN_APPLY／PSN_SETACTIVE
            }else return finish(0);
        }
        return nested_continuation(state,memory,"AcluiPageProc",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned u=x86_?4U:8U;const auto b=static_cast<std::uint8_t>(u*8);
            const auto window=call(0);const auto message=static_cast<std::uint32_t>(call(1));const auto wparam=call(2),lparam=call(3);
            const auto done=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            auto& st=*aclui_;std::uint64_t id=0;
            if(message==0x110){if(lparam)id=m.load(GuestAddress{lparam+8U+5U*u},b);}
            else for(const auto& [key,item]:st.pages)if(item.window==window){id=key;break;}
            const auto page=[&]()->AcluiPage*{const auto f=st.pages.find(id);return f==st.pages.end()?nullptr:&f->second;};
            if(!page())co_return done(message==0x110?1:0);
            const auto info=page()->info;const auto kind=page()->kind;
            const auto api=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
            const auto method=[&](unsigned index){return m.load(GuestAddress{m.load(GuestAddress{info},b)+index*u},b);};
            GuestScratch scratch(*this,m,s);
            const auto text=scratch.allocate(2048),name=scratch.allocate(1024),domain=scratch.allocate(1024),sizes=scratch.allocate(16),sid_at=scratch.allocate(80),
                slot=scratch.allocate(u),guid=scratch.allocate(16),map=scratch.allocate(8);
            if(!text || !name || !domain || !sizes || !sid_at || !slot || !guid || !map)co_return done(0);
            m.fill(GuestAddress{guid},0,16);
            if(page()->flags&si_object_guid)m.write(GuestAddress{guid},std::span<const std::uint8_t>(page()->object_type));
            const auto put_text=[&](std::u16string_view value){
                const auto n=std::min<std::size_t>(value.size(),1023);
                for(std::size_t i=0;i<n;++i)m.store(GuestAddress{text+2*i},16,value[i]);m.store(GuestAddress{text+2*n},16,0);return text;};
            const auto send=[&](unsigned control,std::uint32_t msg,std::uint64_t w,std::uint64_t l){
                return service_callback::call_value(api("user32.dll","SendDlgItemMessageW"),{window,control,msg,w,l});};
            const auto set_text=[&](unsigned control,std::u16string_view value){
                return service_callback::call(api("user32.dll","SetDlgItemTextW"),{window,control,put_text(value)});};
            const auto check=[&](unsigned control,bool on){return service_callback::call(api("user32.dll","CheckDlgButton"),{window,control,on?1U:0U});};
            const auto enable=[&](unsigned control,bool on)->service_callback::Task<std::uint32_t>{
                auto item=co_await service_callback::call_value(api("user32.dll","GetDlgItem"),{window,control});if(x86_)item&=UINT32_MAX;
                if(item)(void)co_await service_callback::call(api("user32.dll","EnableWindow"),{item,on?1U:0U});
                co_return 0;};
            const auto notice=[&](std::u16string_view body,std::uint32_t style)->service_callback::Task<std::uint32_t>{
                const auto caption=scratch.text(u"存取控制設定");
                co_return co_await service_callback::call(api("user32.dll","MessageBoxW"),{window,put_text(body),caption,style});};
            const auto changed=[&]()->service_callback::Task<std::uint32_t>{
                if(auto* p=page())p->dirty=true;
                auto parent=co_await service_callback::call_value(api("user32.dll","GetParent"),{window});if(x86_)parent&=UINT32_MAX;
                if(parent)(void)co_await service_callback::call(api("user32.dll","SendMessageW"),{parent,0x468,window,0}); // PSM_CHANGED
                co_return 0;};
            // SID → 「網域\名稱」（LookupAccountSidW；找不到時為 S-1-… 字串），依頁面快取。
            const auto display=[&](Bytes sid)->service_callback::Task<std::u16string>{
                if(auto* p=page())if(const auto f=p->names.find(sid);f!=p->names.end())co_return f->second;
                std::u16string result=sid_text(sid);
                if(!sid.empty() && sid.size()<=80){
                    m.write(GuestAddress{sid_at},std::span<const std::uint8_t>(sid));
                    m.store(GuestAddress{sizes},32,512);m.store(GuestAddress{sizes+4},32,512);m.store(GuestAddress{name},16,0);m.store(GuestAddress{domain},16,0);
                    if(co_await service_callback::call(api("advapi32.dll","LookupAccountSidW"),{0,sid_at,name,sizes,domain,sizes+4,sizes+8})){
                        const auto account=read_utf16_truncated(m,GuestAddress{name},511),scope=read_utf16_truncated(m,GuestAddress{domain},511);
                        if(!account.empty())result=scope.empty()?account:scope+u"\\"+account;
                    }
                }
                if(auto* p=page())p->names.emplace(sid,result);
                co_return result;};
            // 選取使用者或群組：輸入名稱 → S-1-… 或 LookupAccountNameW。
            const auto pick=[&]()->service_callback::Task<std::optional<Bytes>>{
                const auto thread=threads_.current;st.entered.erase(thread);
                const auto templ=name_template();const auto templ_at=scratch.allocate(templ.size());if(!templ_at)co_return std::nullopt;
                m.write(GuestAddress{templ_at},std::span<const std::uint8_t>(templ));
                auto result=co_await service_callback::call_value(api("user32.dll","DialogBoxIndirectParamW"),{0,templ_at,window,resolve("internal-aclui","NameProc").value,0});
                if(x86_)result&=UINT32_MAX;
                const auto entry=st.entered.find(thread);if(result!=1 || entry==st.entered.end())co_return std::nullopt;
                auto typed=entry->second;st.entered.erase(entry);
                while(!typed.empty() && typed.back()==u' ')typed.pop_back();
                while(!typed.empty() && typed.front()==u' ')typed.erase(typed.begin());
                if(typed.empty())co_return std::nullopt;
                if(auto parsed=parse_sid_text(typed))co_return parsed;
                m.store(GuestAddress{sizes},32,68);m.store(GuestAddress{sizes+4},32,512);
                if(co_await service_callback::call(api("advapi32.dll","LookupAccountNameW"),{0,scratch.text(typed),sid_at,sizes,domain,sizes+4,sizes+8})){
                    try{co_return security::read_sid(m,sid_at);}catch(...){}
                }
                (void)co_await notice(u"找不到名為「"+typed+u"」的物件。請確認名稱後再試一次。",0x30);
                co_return std::nullopt;};
            // GetSecurity → 頁面的描述元狀態；defaults 對應「預設值」（fDefault＝TRUE）。
            const auto load=[&](bool defaults)->service_callback::Task<bool>{
                const std::uint32_t wanted=kind==owner?1U:kind==audit?8U:kind==effective?5U:4U;
                m.store(GuestAddress{slot},b,0);
                const auto hr=co_await service_callback::call(method(4),{info,wanted,slot,defaults?1U:0U});
                const auto descriptor=(hr&0x80000000U)?0:m.load(GuestAddress{slot},b);
                std::optional<security::SecurityDescriptor> parsed;
                if(descriptor){try{parsed=security::read_descriptor(m,descriptor,x86_,true);}catch(...){parsed.reset();}}
                if(descriptor)(void)co_await service_callback::call(api("kernel32.dll","LocalFree"),{descriptor});
                if(!parsed){
                    if(auto* p=page())p->failed=true;
                    (void)co_await notice(u"無法讀取這個物件的安全性資訊（"+hresult_text(hr&0x80000000U?hr:e_fail)+u"）。",0x10);
                    co_return false;
                }
                std::vector<AclEntry> entries;std::vector<Bytes> keep;
                const bool sacl=kind==audit;const auto present=(parsed->control&(sacl?16U:4U))!=0;
                for(auto& raw:security::acl_entries(parsed->data[sacl?2U:3U])){
                    if(raw.size()<8)continue;
                    if(sacl && security::ace_base_kind(raw[0])!=2){keep.push_back(std::move(raw));continue;} // 完整性標籤等保留
                    entries.push_back({std::move(raw),0});
                }
                // MapGeneric：只有含 GENERIC_* 位元的遮罩需要對應。
                for(auto& e:entries){
                    e.mapped=le32(e.raw,4);if(!(e.mapped&0xf0000000U))continue;
                    m.store(GuestAddress{map},32,e.raw[1]);m.store(GuestAddress{map+4},32,e.mapped);
                    (void)co_await service_callback::call(method(7),{info,guid,map,map+4});
                    e.mapped=static_cast<std::uint32_t>(m.load(GuestAddress{map+4},32));
                }
                auto* p=page();if(!p)co_return false;
                p->failed=false;p->acl=std::move(entries);p->preserved=std::move(keep);p->control=parsed->control;
                p->null_acl=kind!=owner && kind!=audit && present && parsed->data[3].empty();
                if(!present && kind!=owner)p->null_acl=kind!=audit;
                p->protect=p->loaded_protect=(parsed->control&(sacl?0x2000U:0x1000U))!=0;
                if(kind==owner || kind==effective){p->owner=p->original_owner=parsed->data[0];}
                if(kind==owner){
                    p->candidates.clear();
                    const auto& user=runtime_.token_objects.at(1).user.sid;
                    const std::array<const Bytes*,3> choices{&p->original_owner,&user,&administrators()};
                    for(const Bytes* candidate:choices)
                        if(!candidate->empty() && std::find(p->candidates.begin(),p->candidates.end(),*candidate)==p->candidates.end())p->candidates.push_back(*candidate);
                }
                if((kind==basic || kind==permissions) && p->null_acl){
                    // NULL DACL＝所有人完整存取：以 Everyone 的允許項目呈現，編輯後寫回為明確 ACL（不會寫成拒絕所有人的空 ACL）。
                    std::uint32_t all=0;for(const auto& r:p->rights)all|=r.mapped;if(!all)all=0x1f01ffU;
                    p->acl.push_back({make_ace(0,default_inherit(*p),all,everyone()),all});p->null_acl=false;
                }
                if(kind==basic)rebuild_principals(*p);
                if(kind==permissions || kind==audit){
                    if(p->selected>=static_cast<std::ptrdiff_t>(p->acl.size()))p->selected=p->acl.empty()?-1:0;
                    if(p->selected<0 && !p->acl.empty())p->selected=0;
                }
                co_return true;};
            // 依目前狀態重繪頁面控制項。
            const auto refresh=[&]()->service_callback::Task<bool>{
                auto* p=page();if(!p)co_return false;
                const bool ro=readonly(*p);const auto snapshot=*p;
                if(kind==basic){
                    (void)co_await send(list_id,0x184,0,0); // LB_RESETCONTENT
                    for(const auto& sid:snapshot.principals){const auto label=co_await display(sid);(void)co_await send(list_id,0x180,0,put_text(label));}
                    if(snapshot.selected>=0)(void)co_await send(list_id,0x186,static_cast<std::uint64_t>(snapshot.selected),0);
                    const bool chosen=snapshot.selected>=0;Masks masks;std::u16string who;
                    if(chosen){const auto& sid=snapshot.principals[static_cast<std::size_t>(snapshot.selected)];masks=masks_of(snapshot,sid);who=co_await display(sid);}
                    const auto allowed=masks.allow|masks.allow_other,denied=masks.deny|masks.deny_other;
                    const bool special=chosen && ((allowed&~covered_rights(snapshot,allowed)) || (denied&~covered_rights(snapshot,denied)));
                    (void)co_await set_text(caption_id,chosen?u"「"+who+u"」的權限"+(special?u"（另有特殊權限，請按「進階」）":u""):std::u16string(u"權限"));
                    const bool no_deny=(snapshot.flags&si_disable_deny_ace)!=0;
                    for(std::size_t i=0;i<snapshot.rows.size();++i){
                        const auto mask=snapshot.rights[snapshot.rows[i]].mapped;const auto k=static_cast<unsigned>(i);
                        (void)co_await check(row_base+k,chosen && (allowed&mask)==mask);
                        (void)co_await enable(row_base+k,chosen && !ro && !((masks.allow_other&mask)==mask && (masks.allow&mask)!=mask));
                        if(no_deny)continue;
                        (void)co_await check(deny_base+k,chosen && (denied&mask)==mask);
                        (void)co_await enable(deny_base+k,chosen && !ro && !((masks.deny_other&mask)==mask && (masks.deny&mask)!=mask));
                    }
                    (void)co_await enable(add_id,!ro);(void)co_await enable(remove_id,!ro && chosen);
                    co_return true;
                }
                if(kind==permissions || kind==audit){
                    (void)co_await send(list_id,0x184,0,0);
                    for(const auto& e:snapshot.acl){
                        std::u16string type_text;
                        if(kind==audit){const auto f=e.raw[1]&0xc0U;type_text=f==0xc0U?u"全部":f==0x40U?u"成功":f==0x80U?u"失敗":u"無";}
                        else type_text=base_kind(e)==0?u"允許":base_kind(e)==1?u"拒絕":u"其他";
                        std::u16string access=u"特殊";
                        for(const auto& r:snapshot.rights)if(r.mapped && r.mapped==e.mapped){access=r.name;break;}
                        std::u16string scope;
                        for(const auto& t:snapshot.inherit)if((t.flags&0x0fU)==(e.raw[1]&0x0fU)){scope=u"　"+t.name;break;}
                        const auto who=co_await display(ace_sid(e.raw));
                        (void)co_await send(list_id,0x180,0,put_text(type_text+u"　"+who+u"　"+access+scope+(inherited(e)?u"　（繼承）":u"")));
                    }
                    const bool chosen=snapshot.selected>=0 && static_cast<std::size_t>(snapshot.selected)<snapshot.acl.size();
                    if(chosen)(void)co_await send(list_id,0x186,static_cast<std::uint64_t>(snapshot.selected),0);
                    const AclEntry* e=chosen?&snapshot.acl[static_cast<std::size_t>(snapshot.selected)]:nullptr;
                    const bool editable=e && !ro && !inherited(*e) && (kind==audit || e->raw[0]==0 || e->raw[0]==1 || e->raw[0]==5 || e->raw[0]==6);
                    (void)co_await send(type_id,0x14b,0,0); // CB_RESETCONTENT
                    static constexpr std::array<const char16_t*,3> audit_types{u"成功",u"失敗",u"全部"};
                    static constexpr std::array<const char16_t*,2> dacl_types{u"允許",u"拒絕"};
                    const auto options=kind==audit?std::span<const char16_t* const>(audit_types):
                        std::span<const char16_t* const>(dacl_types).first((snapshot.flags&si_disable_deny_ace)?1U:2U);
                    for(const auto* option:options)(void)co_await send(type_id,0x143,0,put_text(option));
                    std::int64_t type_index=-1;
                    if(e){
                        if(kind==audit){const auto f=e->raw[1]&0xc0U;type_index=f==0x40U?0:f==0x80U?1:f==0xc0U?2:-1;}
                        else if(base_kind(*e)<=1)type_index=base_kind(*e);
                    }
                    (void)co_await send(type_id,0x14e,static_cast<std::uint64_t>(type_index),0); // CB_SETCURSEL
                    (void)co_await enable(type_id,editable);
                    if(snapshot.has_apply){
                        (void)co_await send(apply_id,0x14b,0,0);
                        std::int64_t scope_index=-1;
                        for(std::size_t i=0;i<snapshot.inherit.size();++i){
                            (void)co_await send(apply_id,0x143,0,put_text(snapshot.inherit[i].name));
                            if(e && scope_index<0 && (snapshot.inherit[i].flags&0x0fU)==(e->raw[1]&0x0fU))scope_index=static_cast<std::int64_t>(i);
                        }
                        (void)co_await send(apply_id,0x14e,static_cast<std::uint64_t>(scope_index),0);
                        (void)co_await enable(apply_id,editable);
                    }
                    for(std::size_t i=0;i<snapshot.rows.size();++i){
                        const auto mask=snapshot.rights[snapshot.rows[i]].mapped;const auto k=static_cast<unsigned>(i);
                        (void)co_await check(row_base+k,e && (e->mapped&mask)==mask);(void)co_await enable(row_base+k,editable);
                    }
                    if(!(snapshot.flags&si_no_acl_protect)){(void)co_await check(protect_id,!snapshot.protect);(void)co_await enable(protect_id,!ro);}
                    if(snapshot.flags&(kind==permissions?si_reset_dacl_tree:si_reset_sacl_tree)){(void)co_await check(tree_id,snapshot.tree);(void)co_await enable(tree_id,!ro);}
                    (void)co_await enable(add_id,!ro);(void)co_await enable(remove_id,e && !ro && !inherited(*e));
                    if(resettable(snapshot))(void)co_await enable(reset_id,!ro);
                    co_return true;
                }
                if(kind==owner){
                    const auto current=co_await display(snapshot.original_owner);
                    (void)co_await set_text(caption_id,u"目前的擁有者："+(snapshot.original_owner.empty()?std::u16string(u"（無法顯示）"):current));
                    (void)co_await send(list_id,0x184,0,0);std::int64_t index=-1;
                    for(std::size_t i=0;i<snapshot.candidates.size();++i){
                        const auto label=co_await display(snapshot.candidates[i]);(void)co_await send(list_id,0x180,0,put_text(label));
                        if(snapshot.candidates[i]==snapshot.owner)index=static_cast<std::int64_t>(i);
                    }
                    (void)co_await send(list_id,0x186,static_cast<std::uint64_t>(index),0);(void)co_await enable(list_id,!ro);
                    if((snapshot.flags&si_container) && (snapshot.flags&si_owner_recurse)){(void)co_await check(recurse_id,snapshot.recurse);(void)co_await enable(recurse_id,!ro);}
                    if(resettable(snapshot))(void)co_await enable(reset_id,!ro);
                    co_return true;
                }
                // 有效權限
                std::uint32_t granted=0;
                if(!snapshot.subject.empty()){
                    std::vector<Bytes> groups,deny_only;
                    const auto& token=runtime_.token_objects.at(1);
                    if(snapshot.subject==token.user.sid){
                        for(const auto& g:token.groups){if(g.attributes&0x10U)deny_only.push_back(g.sid);else if(g.attributes&4U)groups.push_back(g.sid);}
                        if(std::find(groups.begin(),groups.end(),everyone())==groups.end())groups.push_back(everyone());
                    }else{
                        groups.push_back(everyone());
                        if(!well_known_group(snapshot.subject)){groups.push_back(authenticated_users());groups.push_back(builtin_users());}
                    }
                    granted=effective_access(snapshot,snapshot.subject,groups,deny_only);
                }
                for(std::size_t i=0;i<snapshot.rows.size();++i){
                    const auto mask=snapshot.rights[snapshot.rows[i]].mapped;
                    (void)co_await check(row_base+static_cast<unsigned>(i),!snapshot.subject.empty() && (granted&mask)==mask);
                }
                co_return true;};
            // PSN_APPLY：依頁面種類以 SetSecurity 寫回；失敗時顯示 HRESULT 並留在本頁。
            const auto apply=[&]()->service_callback::Task<bool>{
                auto* p=page();if(!p || !p->dirty || kind==effective)co_return true;
                security::SecurityDescriptor sd;std::uint32_t wanted=0;
                if(kind==owner){
                    if(p->owner.empty())co_return true;
                    sd.data[0]=p->owner;wanted=1U|(p->recurse?si_owner_recurse:0U);
                }else{
                    const bool sacl=kind==audit;std::vector<Bytes> raw;
                    auto entries=p->acl;if(!sacl)canonical(entries);
                    for(auto& e:entries)if(inherited(e) || le32(e.raw,4))raw.push_back(std::move(e.raw)); // 遮罩為 0 的明確項目不寫回
                    for(const auto& keep:p->preserved)raw.push_back(keep);
                    Bytes acl;try{acl=security::encode_acl(raw,security::acl_revision(raw));}catch(...){acl.clear();}
                    if(acl.empty()){(void)co_await notice(u"存取控制清單過大，無法儲存安全性設定。",0x10);co_return false;}
                    sd.data[sacl?2U:3U]=acl;
                    sd.control=static_cast<std::uint16_t>((sacl?16U:4U)|(p->protect?(sacl?0x2000U:0x1000U):0U)|(p->control&(sacl?0xa00U:0x500U)));
                    wanted=sacl?8U:4U;
                    if(p->protect!=p->loaded_protect)wanted|=p->protect?(sacl?0x40000000U:0x80000000U):(sacl?0x10000000U:0x20000000U);
                    if(p->tree)wanted|=sacl?si_reset_sacl_tree:si_reset_dacl_tree;
                }
                Bytes bytes;try{bytes=security::relative_descriptor(sd);}catch(...){bytes.clear();}
                const auto at=bytes.empty()?0:scratch.allocate(bytes.size());
                if(!at){(void)co_await notice(u"無法建立安全性描述元，安全性設定沒有儲存。",0x10);co_return false;}
                m.write(GuestAddress{at},std::span<const std::uint8_t>(bytes));
                const auto hr=co_await service_callback::call(method(5),{info,wanted,at});
                if(hr&0x80000000U){(void)co_await notice(u"無法儲存安全性設定（"+hresult_text(hr)+u"）。",0x10);co_return false;}
                if(auto* again=page()){again->dirty=false;again->tree=false;again->recurse=false;}
                (void)co_await load(false);(void)co_await refresh();
                co_return true;};
            const auto set_result=[&](std::int64_t value){
                return service_callback::call(api("user32.dll",x86_?"SetWindowLongW":"SetWindowLongPtrW"),{window,0,static_cast<std::uint64_t>(value)});}; // DWLP_MSGRESULT

            if(message==0x110){
                if(auto* p=page())p->window=window;
                (void)co_await service_callback::call(method(9),{info,window,0x401,page()?page()->type:0U}); // PSPCB_SI_INITDIALOG
                if(co_await load(false))(void)co_await refresh();
                else for(const unsigned control:{list_id,add_id,remove_id,reset_id,type_id,apply_id,protect_id,tree_id,recurse_id,select_id,advanced_id})(void)co_await enable(control,false);
                co_return done(1);
            }
            if(message==0x4e){
                const auto code=static_cast<std::uint32_t>(m.load(GuestAddress{lparam+2U*u},32));
                if(code==0xffffff38U){ // PSN_SETACTIVE：其他頁可能已套用變更，未修改時重新讀取。
                    if(auto* p=page();p && !p->dirty && (co_await load(false)))(void)co_await refresh();
                    (void)co_await set_result(0);co_return done(1);
                }
                const bool ok=co_await apply();
                (void)co_await set_result(ok?0:2);co_return done(1); // PSNRET_NOERROR／PSNRET_INVALID_NOCHANGEPAGE
            }
            // WM_COMMAND
            const auto control=static_cast<unsigned>(wparam&0xffffU);
            if(readonly(*page()) && control!=select_id && control!=advanced_id && control!=list_id){(void)co_await refresh();co_return done(1);}
            if(control==list_id){
                auto index=static_cast<std::int64_t>(static_cast<std::int32_t>(co_await send(list_id,0x188,0,0))); // LB_GETCURSEL
                auto* p=page();if(!p)co_return done(1);
                if(kind==owner){
                    if(index>=0 && static_cast<std::size_t>(index)<p->candidates.size() && !readonly(*p)){
                        p->owner=p->candidates[static_cast<std::size_t>(index)];
                        if(p->owner!=p->original_owner || p->recurse)(void)co_await changed();
                    }
                }else p->selected=index;
                (void)co_await refresh();co_return done(1);
            }
            if(control==add_id){
                const auto sid=co_await pick();
                if(sid){
                    auto* p=page();if(!p)co_return done(1);
                    std::uint32_t mask=0;
                    if(p->default_right<p->rights.size())mask=p->rights[p->default_right].mapped;
                    if(!mask && !p->rows.empty())mask=p->rights[p->rows.front()].mapped;
                    if(!mask)mask=0x00020000U; // READ_CONTROL
                    const std::uint8_t flags=default_inherit(*p);
                    if(kind==basic){
                        const auto found=std::find(p->principals.begin(),p->principals.end(),*sid);
                        if(found!=p->principals.end())p->selected=found-p->principals.begin();
                        else{
                            const auto masks=masks_of(*p,*sid);set_principal(*p,*sid,masks.allow|mask,clear_right(*p,masks.deny,mask,true));
                            p->principals.push_back(*sid);p->selected=static_cast<std::ptrdiff_t>(p->principals.size())-1;(void)co_await changed();
                        }
                    }else if(kind==permissions || kind==audit){
                        const auto type=static_cast<std::uint8_t>(kind==audit?2U:0U);
                        p->acl.push_back({make_ace(type,static_cast<std::uint8_t>(flags|(kind==audit?0x80U:0U)),mask,*sid),mask});
                        if(kind==permissions)canonical(p->acl);
                        if(auto* again=page()){
                            for(std::size_t i=0;i<again->acl.size();++i)if(!inherited(again->acl[i]) && ace_sid(again->acl[i].raw)==*sid && le32(again->acl[i].raw,4)==mask && again->acl[i].raw[0]==type)again->selected=static_cast<std::ptrdiff_t>(i);
                        }
                        (void)co_await changed();
                    }
                }
                (void)co_await refresh();co_return done(1);
            }
            if(control==remove_id){
                auto* p=page();if(!p)co_return done(1);
                if(kind==basic && p->selected>=0){
                    const auto sid=p->principals[static_cast<std::size_t>(p->selected)];bool remains=false;
                    std::erase_if(p->acl,[&](const AclEntry& e){
                        if(base_kind(e)>1 || ace_sid(e.raw)!=sid)return false;
                        if(inherited(e)){remains=true;return false;}
                        return true;});
                    rebuild_principals(*p);(void)co_await changed();
                    if(remains)(void)co_await notice(u"無法完全移除這個主體，因為它有從父項繼承的權限。若要移除，請在「進階」中停止繼承權限。",0x30);
                }else if((kind==permissions || kind==audit) && p->selected>=0 && static_cast<std::size_t>(p->selected)<p->acl.size()){
                    if(inherited(p->acl[static_cast<std::size_t>(p->selected)])){(void)co_await service_callback::call(api("user32.dll","MessageBeep"),{0});}
                    else{
                        p->acl.erase(p->acl.begin()+p->selected);
                        if(p->selected>=static_cast<std::ptrdiff_t>(p->acl.size()))p->selected=static_cast<std::ptrdiff_t>(p->acl.size())-1;
                        (void)co_await changed();
                    }
                }
                (void)co_await refresh();co_return done(1);
            }
            if(control==reset_id){
                if(co_await load(true))(void)co_await changed();
                (void)co_await refresh();co_return done(1);
            }
            if(control==advanced_id){
                // 「進階」：先套用本頁未儲存的變更，再以進階頁組成的內容表顯示，結束後重新讀取。
                if(page() && page()->dirty && !(co_await apply()))co_return done(1);
                const auto flags=page()?page()->flags:0U;
                std::uint32_t mask=(1U<<permissions)|(1U<<owner);
                if(flags&si_edit_audits)mask|=1U<<audit;
                if(flags&si_edit_effective)mask|=1U<<effective;
                auto parent=co_await service_callback::call_value(api("user32.dll","GetParent"),{window});if(x86_)parent&=UINT32_MAX;
                (void)co_await service_callback::call(resolve("internal-aclui","Sheet").value,{parent?parent:window,info,mask});
                if(auto* p=page();p && !p->dirty && (co_await load(false)))(void)co_await refresh();
                co_return done(1);
            }
            if(control==select_id){
                const auto sid=co_await pick();
                if(sid){
                    if(auto* p=page())p->subject=*sid;
                    const auto label=co_await display(*sid);(void)co_await set_text(name_edit_id,label);
                }
                (void)co_await refresh();co_return done(1);
            }
            if(control==protect_id){
                auto* p=page();if(!p)co_return done(1);
                if(!p->protect){
                    const auto answer=co_await notice(kind==audit?
                        u"停止繼承後，要如何處理目前從父項繼承的稽核項目？\n\n選「是」將它們複製為明確項目；選「否」移除它們。":
                        u"停止繼承後，要如何處理目前從父項繼承的權限？\n\n選「是」將它們複製為明確權限；選「否」移除它們。",0x33); // MB_YESNOCANCEL｜MB_ICONWARNING
                    p=page();
                    if(p && (answer==6 || answer==7)){
                        if(answer==6){for(auto& e:p->acl)e.raw[1]=static_cast<std::uint8_t>(e.raw[1]&~0x10U);if(kind==permissions)canonical(p->acl);}
                        else std::erase_if(p->acl,[](const AclEntry& e){return inherited(e);});
                        p->protect=true;if(p->selected>=static_cast<std::ptrdiff_t>(p->acl.size()))p->selected=static_cast<std::ptrdiff_t>(p->acl.size())-1;
                        (void)co_await changed();
                    }
                }else{p->protect=false;(void)co_await changed();}
                (void)co_await refresh();co_return done(1);
            }
            if(control==tree_id || control==recurse_id){
                if(auto* p=page()){if(control==tree_id)p->tree=!p->tree;else p->recurse=!p->recurse;}
                (void)co_await changed();(void)co_await refresh();co_return done(1);
            }
            if(control==type_id || control==apply_id){
                const auto index=static_cast<std::int32_t>(co_await send(control,0x147,0,0)); // CB_GETCURSEL
                auto* p=page();
                if(p && index>=0 && p->selected>=0 && static_cast<std::size_t>(p->selected)<p->acl.size()){
                    auto& e=p->acl[static_cast<std::size_t>(p->selected)];
                    if(!inherited(e)){
                        if(control==apply_id){
                            if(static_cast<std::size_t>(index)<p->inherit.size())
                                e.raw[1]=static_cast<std::uint8_t>((e.raw[1]&~0x0fU)|(p->inherit[static_cast<std::size_t>(index)].flags&0x0fU));
                        }else if(kind==audit){
                            constexpr std::array<std::uint8_t,3> audit_bits{0x40,0x80,0xc0};
                            if(index<3)e.raw[1]=static_cast<std::uint8_t>((e.raw[1]&~0xc0U)|audit_bits[static_cast<std::size_t>(index)]);
                        }else if(index<((p->flags&si_disable_deny_ace)?1:2) && (e.raw[0]==0 || e.raw[0]==1 || e.raw[0]==5 || e.raw[0]==6)){
                            const auto object=security::object_ace_type(e.raw[0]);
                            e.raw[0]=static_cast<std::uint8_t>((object?5U:0U)+static_cast<unsigned>(index));
                            const Bytes moved=e.raw;canonical(p->acl);
                            for(std::size_t i=0;i<p->acl.size();++i)if(p->acl[i].raw==moved){p->selected=static_cast<std::ptrdiff_t>(i);break;}
                        }
                        (void)co_await changed();
                    }
                }
                (void)co_await refresh();co_return done(1);
            }
            // 權限列的核取方塊
            const bool deny=control>=deny_base && control<deny_base+basic_rows;
            const auto row=static_cast<std::size_t>(control-(deny?deny_base:row_base));
            auto* p=page();
            if(p && row<p->rows.size()){
                const auto mask=p->rights[p->rows[row]].mapped;
                if(kind==basic && p->selected>=0 && !(deny && (p->flags&si_disable_deny_ace))){
                    const auto sid=p->principals[static_cast<std::size_t>(p->selected)];auto masks=masks_of(*p,sid);
                    if(deny){if((masks.deny&mask)==mask)masks.deny=clear_right(*p,masks.deny,mask);else{masks.deny|=mask;masks.allow=clear_right(*p,masks.allow,mask,true);}}
                    else{if((masks.allow&mask)==mask)masks.allow=clear_right(*p,masks.allow,mask);else{masks.allow|=mask;masks.deny=clear_right(*p,masks.deny,mask,true);}}
                    set_principal(*p,sid,masks.allow,masks.deny);(void)co_await changed();
                }else if((kind==permissions || kind==audit) && p->selected>=0 && static_cast<std::size_t>(p->selected)<p->acl.size()){
                    auto& e=p->acl[static_cast<std::size_t>(p->selected)];
                    if(!inherited(e)){
                        e.mapped=(e.mapped&mask)==mask?clear_right(*p,e.mapped,mask):(e.mapped|mask);put32(e.raw,4,e.mapped);(void)co_await changed();
                    }
                }
            }
            (void)co_await refresh();co_return done(1);
        });
    }
    return std::nullopt;
}
}
