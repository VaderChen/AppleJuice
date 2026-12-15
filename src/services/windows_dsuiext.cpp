// dsuiext.dll：目錄服務的介面擴充。DsBrowseForContainerA／W（瀏覽目錄容器的對話方塊）、DsGetIcon、DsGetFriendlyClassName。
// - 目錄物件一律經 activeds 的 ADsOpenObject 繫結（沿用沙箱登錄的 ADSI 提供者；有 DSBI_HASCREDENTIALS 時帶入帳密，
//   驗證旗標預設 ADS_SECURE_AUTHENTICATION｜ADS_USE_SIGNING｜ADS_USE_SEALING，DSBI_SIMPLEAUTHENTICATE／DSBI_DONTSIGNSEAL 拿掉對應位元）。
//   沒有 pszRoot 時讀 LDAP://RootDSE 的 defaultNamingContext（DSBI_ENTIREDIRECTORY 用 rootDomainNamingContext）；
//   繫結失敗時傳回 -1。子物件以 IADsContainer::get__NewEnum 的 IEnumVARIANT 在展開節點時才列舉。
// - 顯示規範（display specifier）不從目錄讀取：類別的易記名稱與圖示用內建對照表（常見 Active Directory 類別），
//   不在表中的類別以類別名稱顯示；treatAsLeaf 也以內建的葉節點類別清單判斷（DSBI_IGNORETREATASLEAF 時全部當容器）。
//   showInAdvancedViewOnly 為真的物件在沒有 DSBI_INCLUDEHIDDEN 時不顯示。
// - 回呼：BFFM_INITIALIZED、BFFM_SELCHANGED（lParam 為 UTF-16 ADsPath）、DSBM_QUERYINSERTW／A（DSBITEMW／A，可改顯示名稱、
//   隱藏、勾選與圖示）、DSBM_HELP、DSBM_CONTEXTMENU；回呼可送 BFFM_SETSELECTIONA／W、BFFM_ENABLEOK、BFFM_SETSTATUSTEXTA／W、
//   BFFM_SETOKTEXT、BFFM_SETEXPANDED 給對話方塊。DSBM_CHANGEIMAGESTATE 不送出（勾選框的狀態只在建立項目時套用）。
// - 傳回格式：DSBI_RETURN_FORMAT 依 ADS_FORMAT_*（WINDOWS／X500 系列的完整、無伺服器、DN、父項、伺服器、提供者、葉節點）
//   以字串規則轉換 ADsPath；pszPath 不足時截斷。介面文字為引擎介面語言。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_icon.hpp"
#include "x64arm/windows_runtime.hpp"
#include "ansi_codepage.hpp"
#include "dialog_template.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace x64arm {
namespace {
// 截到至多 n 個 UTF-16 單位，切點落在高代理字元之後時少保留一個
std::u16string truncate_units(std::u16string t,std::size_t n){
    if(t.size()>n){auto c=n;if(c && t[c-1]>=0xd800 && t[c-1]<=0xdbff)--c;t.resize(c);}
    return t;
}
using Bytes=std::vector<std::uint8_t>;
constexpr std::uint32_t e_invalidarg=0x80070057U;
constexpr std::uint32_t dsbi_nobuttons=1,dsbi_nolines=2,dsbi_nolinesatroot=4,dsbi_checkboxes=0x100,dsbi_noroot=0x10000,dsbi_includehidden=0x20000,
    dsbi_expandonopen=0x40000,dsbi_entiredirectory=0x90000,dsbi_return_format=0x100000,dsbi_hascredentials=0x200000,dsbi_ignoretreatasleaf=0x400000,
    dsbi_simpleauthenticate=0x800000,dsbi_returnobjectclass=0x1000000,dsbi_dontsignseal=0x2000000;
constexpr std::uint32_t dsbf_state=1,dsbf_iconlocation=2,dsbf_displayname=4,dsbs_checked=1,dsbs_hidden=2,dsbs_root=4;
constexpr std::uint32_t bffm_initialized=1,bffm_selchanged=2,dsbm_queryinsertw=100,dsbm_queryinserta=101,dsbm_help=103,dsbm_contextmenu=104;
constexpr std::uint32_t bffm_setstatustexta=0x464,bffm_enableok=0x465,bffm_setselectiona=0x466,bffm_setselectionw=0x467,bffm_setstatustextw=0x468,
    bffm_setoktext=0x469,bffm_setexpanded=0x46A;
constexpr std::uint32_t tree_id=100,status_id=101,title_id=102;
constexpr std::array<std::uint8_t,16> iid_iads{0xd0,0x56,0x82,0xfd,0x15,0xfd,0xce,0x11,0xab,0xc4,0x02,0x60,0x8c,0x9e,0x75,0x53};
constexpr std::array<std::uint8_t,16> iid_iads_container{0xd0,0x77,0x16,0x00,0x16,0xfd,0xce,0x11,0xab,0xc4,0x02,0x60,0x8c,0x9e,0x75,0x53};
constexpr std::array<std::uint8_t,16> iid_enum_variant{0x04,0x04,0x02,0x00,0x00,0x00,0x00,0x00,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};

// 常見目錄類別：易記名稱、圖示（SHSTOCKICONID）、展開時的圖示、是否為葉節點（treatAsLeaf）。
struct ClassInfo {std::u16string_view name,friendly;std::uint32_t icon,open_icon;bool leaf;};
constexpr ClassInfo class_table[]{
    {u"user",u"使用者",96,96,true},{u"inetOrgPerson",u"InetOrgPerson",96,96,true},{u"group",u"群組",96,96,true},
    {u"computer",u"電腦",94,94,true},{u"contact",u"連絡人",96,96,true},{u"printQueue",u"印表機",16,16,true},
    {u"volume",u"共用資料夾",51,51,true},{u"foreignSecurityPrincipal",u"外部安全性主體",96,96,true},
    {u"msDS-ManagedServiceAccount",u"受管理的服務帳戶",96,96,true},{u"msDS-GroupManagedServiceAccount",u"群組受管理的服務帳戶",96,96,true},
    {u"trustedDomain",u"信任的網域",13,13,true},{u"subnet",u"子網路",17,17,true},{u"connectionPoint",u"連線點",103,103,true},
    {u"organizationalUnit",u"組織單位",3,4,false},{u"container",u"容器",3,4,false},{u"builtinDomain",u"內建網域",3,4,false},
    {u"domainDNS",u"網域",13,13,false},{u"domain",u"網域",13,13,false},{u"lostAndFound",u"遺失與找到",3,4,false},
    {u"site",u"站台",17,17,false},{u"sitesContainer",u"站台",3,4,false},{u"subnetContainer",u"子網路",3,4,false},
    {u"serversContainer",u"伺服器",3,4,false},{u"server",u"伺服器",15,15,false},{u"nTDSDSA",u"NTDS 設定",106,106,false},
    {u"configuration",u"設定",3,4,false},{u"dMD",u"結構描述",3,4,false},{u"infrastructureUpdate",u"基礎結構",3,4,false},
};
bool same_text(std::u16string_view a,std::u16string_view b){
    if(a.size()!=b.size())return false;
    for(std::size_t i=0;i<a.size();++i)if(unicode_case_unit(a[i],false)!=unicode_case_unit(b[i],false))return false;
    return true;
}
const ClassInfo* class_info(std::u16string_view name){
    for(const auto& c:class_table)if(same_text(c.name,name))return &c;
    return nullptr;
}
// ADsPath 拆成提供者、伺服器與 DN（LDAP://server/DN 或 LDAP://DN）；DN 以未跳脫的逗號分隔 RDN。
struct PathParts {std::u16string provider,server,dn;};
PathParts split_path(std::u16string_view path){
    PathParts p;
    const auto scheme=path.find(u"://");
    if(scheme==std::u16string_view::npos){p.dn=std::u16string(path);return p;}
    p.provider=std::u16string(path.substr(0,scheme));
    auto rest=path.substr(scheme+3);
    if(const auto slash=rest.find(u'/');slash!=std::u16string_view::npos && rest.substr(0,slash).find(u'=')==std::u16string_view::npos){
        p.server=std::u16string(rest.substr(0,slash));rest.remove_prefix(slash+1);
    }
    p.dn=std::u16string(rest);return p;
}
std::size_t first_separator(std::u16string_view dn){
    for(std::size_t i=0;i<dn.size();++i){if(dn[i]==u'\\'){++i;continue;}if(dn[i]==u',')return i;}
    return std::u16string_view::npos;
}
std::u16string format_path(std::u16string_view path,std::uint32_t format){
    const auto p=split_path(path);
    const auto prefix=[&](bool server){return p.provider.empty()?std::u16string{}:p.provider+u"://"+(server && !p.server.empty()?p.server+u"/":u"");};
    const auto cut=first_separator(p.dn);
    switch(format){
    case 2:case 6:return prefix(false)+p.dn;
    case 3:case 7:return p.dn;
    case 4:case 8:return prefix(true)+(cut==std::u16string::npos?std::u16string{}:p.dn.substr(cut+1));
    case 9:return p.server;
    case 10:return p.provider;
    case 11:return cut==std::u16string::npos?p.dn:p.dn.substr(0,cut);
    default:return std::u16string(path);
    }
}
// RDN「CN=Users」顯示為「Users」。
std::u16string display_of(std::u16string_view name){
    const auto eq=name.find(u'=');
    std::u16string out(eq==std::u16string_view::npos?name:name.substr(eq+1));
    std::u16string clean;for(std::size_t i=0;i<out.size();++i){if(out[i]==u'\\' && i+1<out.size())++i;clean.push_back(out[i]);}
    return clean;
}
// 對話方塊：標題說明、樹狀檢視（依 DSBI_* 設定樣式）、狀態列、確定／取消。
Bytes browse_template(const std::u16string& caption,const std::u16string& title,std::uint32_t flags){
    DialogTemplate t;
    t.dword(0x80000000U|0x00C00000U|0x00080000U|0x80U|0x40U|0x800U);t.dword(0); // WS_POPUP｜WS_CAPTION｜WS_SYSMENU｜DS_MODALFRAME｜DS_SETFONT｜DS_CENTER
    t.word(0);t.word(0);t.word(0);t.word(260);t.word(216);t.word(0);t.word(0);t.text(caption);t.word(9);t.text(u"Segoe UI");
    t.item(0x80U,7,7,246,20,title_id,0x82,u"",title); // SS_NOPREFIX
    std::uint32_t style=0x00810000U|0x20U; // WS_BORDER｜WS_TABSTOP｜TVS_SHOWSELALWAYS
    if(!(flags&dsbi_nobuttons))style|=1U;
    if(!(flags&dsbi_nolines))style|=2U;
    if(!(flags&dsbi_nolinesatroot))style|=4U;
    if(flags&dsbi_checkboxes)style|=0x100U;
    t.item(style,7,30,246,150,tree_id,0,u"SysTreeView32",u"");
    t.item(0x80U,7,184,246,10,status_id,0x82,u"",u"");
    t.item(0x00010001U,146,196,52,14,1,0x80,u"",u"確定");
    t.item(0x00010000U,201,196,52,14,2,0x80,u"",u"取消");
    t.bytes[8]=static_cast<std::uint8_t>(t.count);t.bytes[9]=0;
    return t.bytes;
}
}

struct DsNode {std::u16string path,name,cls,display;std::int64_t parent{-1};std::uint64_t item{};bool enumerated{},container{true},checked{};
    std::int32_t image{-1},open_image{-1};};
struct DsBrowse {
    std::uint64_t info{},callback{},data{},window{},user{},password{},images{};
    bool wide{};std::uint32_t flags{},auth{};
    std::vector<DsNode> nodes;std::int64_t selected{-1};
    std::map<std::uint64_t,std::int32_t> stock_images; // 圖示代碼（id｜open<<32）→ 影像清單索引
};
struct DsuiextState {std::map<std::uint64_t,DsBrowse> browses;std::map<std::uint64_t,std::uint64_t> windows;std::uint64_t next{1};};

std::span<const WindowsServiceDescriptor> dsuiext_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"dsuiext.dll","DsBrowseForContainerW",1},{"dsuiext.dll","DsBrowseForContainerA",1},
        {"dsuiext.dll","DsGetIcon",4},{"dsuiext.dll","DsGetFriendlyClassName",3},
        {"internal-dsuiext","BrowseProc",4,0,0,0x2},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_dsuiext(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!dsuiext_)dsuiext_=std::make_shared<DsuiextState>();
    for(const std::string_view kind:{"DsuiBrowse","DsuiProc"})
        if(service_callback::completed(this,threads_.current,kind,state))
            return nested_continuation(state,memory,kind,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{
                throw HostCallFault("dsuiext 續行不應重新開始");});

    // 依類別與狀態建立圖示（DsGetIcon 與樹狀檢視共用）。
    const auto make_icon=[this](std::uint32_t flags,std::u16string_view cls,std::int32_t cx,std::int32_t cy)->std::uint64_t{
        const auto info=class_info(cls);const auto icon_state=flags&0xfU;
        if(icon_state>2 || (flags&~0x3fU))return 0;
        std::uint32_t id=0;
        if(info)id=icon_state==1?info->open_icon:info->icon;
        else if(flags&0x10)id=(flags&0x20)?(icon_state==1?4U:3U):0U;
        else return 0;
        const auto width=static_cast<std::uint32_t>(std::clamp(cx>0?cx:16,1,256)),height=static_cast<std::uint32_t>(std::clamp(cy>0?cy:16,1,256));
        auto icon=native_stock_icon(id,std::max(width,height));if(!icon)return 0;
        if(icon->width!=width || icon->height!=height)resize_icon(*icon,width,height);
        if(icon_state==2){ // 停用：灰階並減半不透明度
            for(auto& pixel:icon->rgba){
                const auto r=pixel&255U,g=(pixel>>8)&255U,b=(pixel>>16)&255U,a=pixel>>24;const auto y=(r*30+g*59+b*11)/100;
                pixel=((a/2)<<24)|(y<<16)|(y<<8)|y;
            }
            icon->color_pixels.clear();icon->mask_pixels.clear();finish_icon(*icon);
        }
        return store_gui_icon(std::move(*icon));
    };

    if(name=="DsGetFriendlyClassName"){
        const auto cls=arg(0),buffer=arg(1);const auto count=static_cast<std::uint32_t>(arg(2));
        if(!cls || !buffer || !count)return finish(e_invalidarg);
        const auto text=read_utf16(memory,GuestAddress{cls},1024);
        const auto info=class_info(text);
        auto friendly=std::u16string(info?info->friendly:std::u16string_view(text));
        if(friendly.size()>=count)friendly.resize(count-1);
        memory.write(GuestAddress{buffer},utf16_bytes(friendly));
        return finish(0);
    }
    if(name=="DsGetIcon"){
        if(!arg(1))return finish(0);
        const auto cls=read_utf16(memory,GuestAddress{arg(1)},1024);
        return finish(make_icon(static_cast<std::uint32_t>(arg(0)),cls,std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(2))),
                                std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(3)))));
    }

    // ── BrowseProc：對話方塊程序 ──
    if(family=="internal-dsuiext"){
        const auto window=arg(0);const auto message=static_cast<std::uint32_t>(arg(1));
        const auto found=dsuiext_->windows.find(window);
        if(message==0x110){if(!dsuiext_->browses.contains(arg(3)))return finish(0);}
        else if(found==dsuiext_->windows.end() || !dsuiext_->browses.contains(found->second))return finish(0);
        const unsigned unit=x86_?4U:8U;
        bool handled=false;
        switch(message){
        case 0x110:case 0x53:case 0x7B:case bffm_setstatustexta:case bffm_enableok:case bffm_setselectiona:case bffm_setselectionw:
        case bffm_setstatustextw:case bffm_setoktext:case bffm_setexpanded:handled=true;break;
        case 0x111:handled=(arg(2)&0xffffU)==1 || (arg(2)&0xffffU)==2;break;
        case 0x4E:
            if(arg(3)){
                const auto code=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)+2U*unit},32));
                const auto from=memory.load(GuestAddress{arg(3)+unit},static_cast<std::uint8_t>(unit*8));
                handled=from==tree_id && (code==0xFFFFFE3DU || code==0xFFFFFE6EU || code==0xFFFFFE3AU || code==0xFFFFFE6BU);
            }
            break;
        default:break;
        }
        if(!handled)return finish(0);
        return nested_continuation(state,memory,"DsuiProc",[this,service,make_icon](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned u=x86_?4U:8U;const auto b=static_cast<std::uint8_t>(u*8);
            const auto mask=x86_?std::uint64_t{UINT32_MAX}:~std::uint64_t{0};
            const auto api=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
            const auto window=call(0);const auto message=static_cast<std::uint32_t>(call(1));const auto wparam=call(2),lparam=call(3);
            std::uint64_t id=message==0x110?lparam:0;
            if(message==0x110)dsuiext_->windows[window]=id;
            else if(const auto w=dsuiext_->windows.find(window);w!=dsuiext_->windows.end())id=w->second;
            const auto browse=[&]()->DsBrowse*{const auto f=dsuiext_->browses.find(id);return f==dsuiext_->browses.end()?nullptr:&f->second;};
            const auto reply=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            if(!browse())co_return reply(0);
            GuestScratch scratch(*this,m,s);
            const auto tree=(co_await service_callback::call_value(api("user32.dll","GetDlgItem"),{window,tree_id}))&mask;
            const auto send=[&](std::uint64_t target,std::uint32_t msg,std::uint64_t w,std::uint64_t l)->service_callback::Task<std::uint64_t>{
                co_return (co_await service_callback::call_value(api("user32.dll","SendMessageW"),{target,msg,w,l}))&mask;};
            const auto user_callback=[&](std::uint32_t msg,std::uint64_t l)->service_callback::Task<std::uint64_t>{
                const auto* br=browse();if(!br || !br->callback)co_return 0;
                const auto target=br->callback,data=br->data;
                co_return (co_await service_callback::call_value(target,{window,msg,l,data}))&mask;};
            // 呼叫客體 COM 方法：obj->vtbl[index](obj, args...)
            const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> args)->service_callback::Task<std::uint32_t>{
                const auto table=m.load(GuestAddress{object},b);args.insert(args.begin(),object);
                co_return co_await service_callback::call(m.load(GuestAddress{table+index*u},b),std::move(args));};
            const auto out=scratch.allocate(u),var=scratch.allocate(24),fetched=scratch.allocate(4),iid=scratch.allocate(16);
            if(!out || !var || !fetched || !iid)co_return reply(0);
            const auto take_bstr=[&](std::uint64_t object,unsigned index)->service_callback::Task<std::u16string>{
                m.store(GuestAddress{out},b,0);
                if(co_await com(object,index,{out})&0x80000000U)co_return std::u16string{};
                const auto text=m.load(GuestAddress{out},b);if(!text)co_return std::u16string{};
                const auto length=static_cast<std::uint32_t>(m.load(GuestAddress{text-4},32))/2U;
                auto value=read_utf16_counted(m,GuestAddress{text},std::min<std::uint32_t>(length,4096));
                (void)co_await service_callback::call(api("oleaut32.dll","SysFreeString"),{text});
                co_return value;};
            const auto open=[&](const std::u16string& path,const std::array<std::uint8_t,16>& want)->service_callback::Task<std::uint64_t>{
                const auto* br=browse();if(!br)co_return 0;
                const auto user=br->user,password=br->password;const auto auth=br->auth;
                m.write(GuestAddress{iid},std::span<const std::uint8_t>(want));m.store(GuestAddress{out},b,0);
                const auto text=scratch.text(path);if(!text)co_return 0;
                const auto hr=co_await service_callback::call(api("activeds.dll","ADsOpenObject"),{text,user,password,auth,iid,out});
                co_return hr&0x80000000U?0:m.load(GuestAddress{out},b);};
            // 影像清單索引（沒有原生圖示時傳回 -1）。
            const auto image_for=[&](std::u16string_view cls,bool opened)->service_callback::Task<std::int32_t>{
                auto* br=browse();if(!br || !br->images)co_return -1;
                const auto info=class_info(cls);const auto key=static_cast<std::uint64_t>(info?(opened?info->open_icon:info->icon):(opened?4U:3U))|(opened?1ULL<<32:0ULL);
                if(const auto f=br->stock_images.find(key);f!=br->stock_images.end())co_return f->second;
                const auto images=br->images;
                const auto icon=make_icon(0x30U|(opened?1U:0U),cls,16,16);if(!icon)co_return -1;
                const auto index=static_cast<std::int32_t>(static_cast<std::uint32_t>(co_await service_callback::call(api("comctl32.dll","ImageList_ReplaceIcon"),{images,UINT32_MAX,icon})));
                (void)co_await service_callback::call(api("user32.dll","DestroyIcon"),{icon});
                if(auto* again=browse())again->stock_images[key]=index;
                co_return index;};
            // 插入節點（先送 DSBM_QUERYINSERT）；傳回是否插入。
            const auto insert=[&](std::size_t index,std::uint64_t parent_item)->service_callback::Task<bool>{
                auto* br=browse();if(!br || index>=br->nodes.size())co_return false;
                const bool wide=br->wide;const bool root=br->nodes[index].parent<0;
                auto node=br->nodes[index];
                if(br->callback){
                    const auto size=wide?(x86_?676U:688U):(x86_?352U:368U);
                    const auto item=scratch.allocate(size);const auto path=scratch.text(node.path),cls=scratch.text(node.cls);
                    if(item && path && cls){
                        m.fill(GuestAddress{item},0,size);m.store(GuestAddress{item},32,size);
                        m.store(GuestAddress{item+u},b,path);m.store(GuestAddress{item+2U*u},b,cls);
                        const auto base=2U*u+u; // dwMask
                        m.store(GuestAddress{item+base},32,dsbf_displayname);m.store(GuestAddress{item+base+4},32,root?dsbs_root:0U);
                        m.store(GuestAddress{item+base+8},32,dsbs_root);
                        const auto name_at=item+base+12;
                        if(wide)m.write(GuestAddress{name_at},utf16_bytes(truncate_units(node.display,63)));
                        else {const auto t=utf16_to_ansi(node.display);const auto count=ansi_prefix_length(t,63); // 不切開雙位元組字元
                              Bytes raw(t.begin(),t.begin()+static_cast<std::ptrdiff_t>(count));raw.push_back(0);m.write(GuestAddress{name_at},raw);}
                        if(co_await user_callback(wide?dsbm_queryinsertw:dsbm_queryinserta,item)){
                            const auto changed=static_cast<std::uint32_t>(m.load(GuestAddress{item+base},32));
                            if(changed&dsbf_state){
                                const auto st=static_cast<std::uint32_t>(m.load(GuestAddress{item+base+4},32)),st_mask=static_cast<std::uint32_t>(m.load(GuestAddress{item+base+8},32));
                                if(st&st_mask&dsbs_hidden)co_return false;
                                if(st_mask&dsbs_checked)node.checked=(st&dsbs_checked)!=0;
                            }
                            if(changed&dsbf_displayname){
                                if(wide)node.display=read_utf16_truncated(m,GuestAddress{name_at},63);
                                else {Bytes raw(64);m.read(GuestAddress{name_at},raw);node.display=ansi_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(raw.data()),
                                    static_cast<std::size_t>(std::find(raw.begin(),raw.end(),std::uint8_t{0})-raw.begin())));}
                            }
                            if(changed&dsbf_iconlocation){
                                const auto location_at=name_at+(wide?128U:64U);const auto resource_at=location_at+(wide?520U:260U);
                                const auto resource=static_cast<std::uint32_t>(m.load(GuestAddress{resource_at},32));
                                const auto location=wide?read_utf16_truncated(m,GuestAddress{location_at},259):[&]{Bytes raw(260);m.read(GuestAddress{location_at},raw);
                                    return ansi_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(raw.data()),static_cast<std::size_t>(std::find(raw.begin(),raw.end(),std::uint8_t{0})-raw.begin())));}();
                                const auto* again=browse();
                                if(again && again->images && !location.empty()){
                                    const auto images=again->images;const auto small=scratch.allocate(u);const auto file=scratch.text(location);
                                    if(small && file){
                                        m.store(GuestAddress{small},b,0);
                                        (void)co_await service_callback::call(api("shell32.dll","ExtractIconExW"),{file,resource,0,small,1});
                                        if(const auto icon=m.load(GuestAddress{small},b)){
                                            const auto image=static_cast<std::int32_t>(static_cast<std::uint32_t>(co_await service_callback::call(api("comctl32.dll","ImageList_ReplaceIcon"),{images,UINT32_MAX,icon})));
                                            (void)co_await service_callback::call(api("user32.dll","DestroyIcon"),{icon});
                                            if(image>=0){node.image=image;node.open_image=image;}
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                if(node.image<0){node.image=co_await image_for(node.cls,false);node.open_image=co_await image_for(node.cls,true);}
                // TVINSERTSTRUCTW：hParent、hInsertAfter（TVI_LAST）、TVITEMW
                const auto tvi=scratch.allocate(2U*u+(x86_?40U:56U));const auto text=scratch.text(node.display);if(!tvi || !text)co_return false;
                m.fill(GuestAddress{tvi},0,2U*u+(x86_?40U:56U));
                m.store(GuestAddress{tvi},b,parent_item?parent_item:(x86_?0xFFFF0000ULL:0xFFFFFFFFFFFF0000ULL));
                m.store(GuestAddress{tvi+u},b,x86_?0xFFFF0002ULL:0xFFFFFFFFFFFF0002ULL);
                const auto entry=tvi+2U*u;
                std::uint32_t item_mask=0x1U|0x4U|0x40U; // TVIF_TEXT｜TVIF_PARAM｜TVIF_CHILDREN
                if(node.image>=0)item_mask|=0x2U|0x20U;
                if(node.checked)item_mask|=0x8U;
                m.store(GuestAddress{entry},32,item_mask);
                m.store(GuestAddress{entry+(x86_?8U:16U)},32,node.checked?0x2000U:0U);m.store(GuestAddress{entry+(x86_?12U:20U)},32,node.checked?0xF000U:0U);
                m.store(GuestAddress{entry+(x86_?16U:24U)},b,text);
                m.store(GuestAddress{entry+(x86_?24U:36U)},32,static_cast<std::uint32_t>(node.image));
                m.store(GuestAddress{entry+(x86_?28U:40U)},32,static_cast<std::uint32_t>(node.open_image>=0?node.open_image:node.image));
                m.store(GuestAddress{entry+(x86_?32U:44U)},32,node.container?1U:0U);
                m.store(GuestAddress{entry+(x86_?36U:48U)},b,index+1);
                const auto handle=co_await send(tree,0x1132,0,tvi);
                auto* after=browse();if(!after || index>=after->nodes.size() || !handle)co_return false;
                node.item=handle;after->nodes[index]=std::move(node);
                co_return true;};
            // 列舉節點的子物件（只做一次）。
            const auto enumerate=[&](std::size_t index)->service_callback::Task<bool>{
                auto* br=browse();if(!br || index>=br->nodes.size() || br->nodes[index].enumerated)co_return true;
                br->nodes[index].enumerated=true;const auto path=br->nodes[index].path;const auto flags=br->flags;
                const auto container=co_await open(path,iid_iads_container);if(!container)co_return false;
                m.store(GuestAddress{out},b,0);
                std::uint64_t enumerator=0;
                if(!(co_await com(container,8,{out})&0x80000000U))if(const auto unknown=m.load(GuestAddress{out},b)){
                    m.write(GuestAddress{iid},std::span<const std::uint8_t>(iid_enum_variant));m.store(GuestAddress{out},b,0);
                    if(!(co_await com(unknown,0,{iid,out})&0x80000000U))enumerator=m.load(GuestAddress{out},b);
                    (void)co_await com(unknown,2,{});
                }
                (void)co_await com(container,2,{});
                if(!enumerator)co_return false;
                const auto hidden_name=scratch.text(u"showInAdvancedViewOnly");
                const auto bstr=hidden_name?(co_await service_callback::call_value(api("oleaut32.dll","SysAllocString"),{hidden_name}))&mask:0;
                const auto value=scratch.allocate(24);
                std::vector<DsNode> children;
                for(unsigned guard=0;guard<4096;++guard){
                    m.fill(GuestAddress{var},0,24);m.store(GuestAddress{fetched},32,0);
                    const auto hr=co_await com(enumerator,3,{1,var,fetched});
                    if(hr!=0 || !m.load(GuestAddress{fetched},32))break;
                    const auto vt=static_cast<std::uint16_t>(m.load(GuestAddress{var},16));
                    if(vt==9 || vt==13){
                        if(const auto dispatch=m.load(GuestAddress{var+8},b)){
                            m.write(GuestAddress{iid},std::span<const std::uint8_t>(iid_iads));m.store(GuestAddress{out},b,0);
                            if(!(co_await com(dispatch,0,{iid,out})&0x80000000U))if(const auto object=m.load(GuestAddress{out},b)){
                                DsNode child;child.parent=static_cast<std::int64_t>(index);
                                child.name=co_await take_bstr(object,7);child.cls=co_await take_bstr(object,8);child.path=co_await take_bstr(object,10);
                                bool hidden=false;
                                if(bstr && !(flags&dsbi_includehidden)){
                                    if(value){
                                        m.fill(GuestAddress{value},0,24);
                                        if(!(co_await com(object,15,{bstr,value})&0x80000000U)){
                                            const auto kind=static_cast<std::uint16_t>(m.load(GuestAddress{value},16));
                                            hidden=kind==11 && m.load(GuestAddress{value+8},16)!=0; // VT_BOOL
                                            (void)co_await service_callback::call(api("oleaut32.dll","VariantClear"),{value});
                                        }
                                    }
                                }
                                const auto info=class_info(child.cls);
                                child.container=(flags&dsbi_ignoretreatasleaf) || !info || !info->leaf;
                                child.display=display_of(child.name);
                                if(!hidden && !child.path.empty() && child.container)children.push_back(std::move(child));
                                (void)co_await com(object,2,{});
                            }
                        }
                    }
                    (void)co_await service_callback::call(api("oleaut32.dll","VariantClear"),{var});
                }
                if(bstr)(void)co_await service_callback::call(api("oleaut32.dll","SysFreeString"),{bstr});
                (void)co_await com(enumerator,2,{});
                auto* after=browse();if(!after || index>=after->nodes.size())co_return false;
                const auto parent_item=after->nodes[index].item;
                std::size_t inserted=0;
                for(auto& child:children){
                    auto* now=browse();if(!now || now->nodes.size()>=65536)break;
                    now->nodes.push_back(std::move(child));
                    if(co_await insert(now->nodes.size()-1,parent_item))++inserted; // 未插入（隱藏）的節點保留但沒有項目代碼
                }
                if(!inserted && parent_item){ // 沒有子容器：拿掉展開按鈕
                    const auto tvi=scratch.allocate(x86_?40U:56U);
                    if(tvi){m.fill(GuestAddress{tvi},0,x86_?40U:56U);m.store(GuestAddress{tvi},32,0x10U|0x40U);m.store(GuestAddress{tvi+u},b,parent_item);
                        (void)co_await send(tree,0x113F,0,tvi);}
                }
                co_return true;};
            const auto node_of_item=[&](std::uint64_t item)->std::int64_t{
                const auto* br=browse();if(!br || !item)return -1;
                for(std::size_t i=0;i<br->nodes.size();++i)if(br->nodes[i].item==item)return static_cast<std::int64_t>(i);
                return -1;};
            const auto selection_changed=[&](std::int64_t index)->service_callback::Task<bool>{
                auto* br=browse();if(!br || index<0 || static_cast<std::size_t>(index)>=br->nodes.size())co_return false;
                br->selected=index;const auto path=br->nodes[static_cast<std::size_t>(index)].path;
                const auto text=scratch.text(path);if(text)(void)co_await user_callback(bffm_selchanged,text);
                co_return true;};
            // 依路徑尋找並選取（必要時逐層展開）；DN 相同或以「,祖先 DN」結尾者為祖先。
            const auto select_path=[&](const std::u16string& target)->service_callback::Task<bool>{
                const auto target_dn=split_path(target).dn;
                std::int64_t current=-1;
                for(unsigned depth=0;depth<64;++depth){
                    const auto* br=browse();if(!br)co_return false;
                    std::int64_t next=-1;
                    for(std::size_t i=0;i<br->nodes.size();++i){
                        const auto& n=br->nodes[i];if(n.parent!=current || !n.item)continue;
                        const auto dn=split_path(n.path).dn;
                        if(same_text(dn,target_dn)){
                            // 先複製項目代碼：TVM_SELECTITEM 觸發的 BFFM_SELCHANGED 回呼可能展開其他節點，使 nodes 重新配置
                            const auto item=n.item;
                            (void)co_await send(tree,0x110B,9,item);(void)co_await send(tree,0x1114,0,item);co_return true;
                        }
                        if(target_dn.size()>dn.size()+1 && same_text(std::u16string_view(target_dn).substr(target_dn.size()-dn.size()),dn) &&
                           target_dn[target_dn.size()-dn.size()-1]==u','){next=static_cast<std::int64_t>(i);break;}
                    }
                    if(next<0){
                        // DSBI_NOROOT：根節點不在樹中，從根的子項繼續
                        if(current<0 && br->nodes.size() && !br->nodes[0].item){current=0;continue;}
                        co_return false;
                    }
                    if(!(co_await enumerate(static_cast<std::size_t>(next))))co_return false;
                    const auto* again=browse();if(!again)co_return false;
                    (void)co_await send(tree,0x1102,2,again->nodes[static_cast<std::size_t>(next)].item);
                    current=next;
                }
                co_return false;};

            switch(message){
            case 0x110:{ // WM_INITDIALOG
                auto* br=browse();br->window=window;const auto flags=br->flags;
                const auto images=(co_await service_callback::call_value(api("comctl32.dll","ImageList_Create"),{16,16,0x21,8,8}))&mask; // ILC_COLOR32｜ILC_MASK
                if(auto* again=browse())again->images=images;
                if(images)(void)co_await send(tree,0x1109,0,images);
                if(flags&dsbi_noroot){
                    if(auto* again=browse())again->nodes[0].item=0;
                    (void)co_await enumerate(0);
                }else if(co_await insert(0,0)){
                    const auto* again=browse();const auto root_item=again?again->nodes[0].item:0;
                    if(flags&dsbi_expandonopen){(void)co_await enumerate(0);(void)co_await send(tree,0x1102,2,root_item);}
                }
                // 先送 BFFM_INITIALIZED（回呼可在此用 BFFM_SETSELECTION 指定起始項目），沒有選取時才選根節點或第一個項目。
                (void)co_await user_callback(bffm_initialized,0);
                if(const auto* now=browse();now && now->selected<0){
                    const auto first=co_await send(tree,0x110A,0,0); // TVGN_ROOT
                    if(first)(void)co_await send(tree,0x110B,9,first);
                }
                co_return reply(1);
            }
            case 0x111:{ // WM_COMMAND：確定／取消
                const auto command=static_cast<std::uint32_t>(wparam&0xffffU);
                if(command==1){
                    const auto* br=browse();if(!br || br->selected<0)co_return reply(1);
                }
                (void)co_await service_callback::call(api("user32.dll","EndDialog"),{window,command});
                co_return reply(1);
            }
            case 0x4E:{ // WM_NOTIFY：TVN_SELCHANGED／TVN_ITEMEXPANDING（W 與 A）
                const auto code=static_cast<std::uint32_t>(m.load(GuestAddress{lparam+2U*u},32));
                const auto item=m.load(GuestAddress{lparam+(x86_?60U:96U)},b);
                const auto index=node_of_item(item);
                if(code==0xFFFFFE3DU || code==0xFFFFFE6EU){(void)co_await selection_changed(index);co_return reply(0);}
                if(index>=0 && (m.load(GuestAddress{lparam+(x86_?12U:24U)},32)&2U))(void)co_await enumerate(static_cast<std::size_t>(index)); // TVE_EXPAND
                co_return reply(0);
            }
            case 0x53: // WM_HELP
                co_return reply(co_await user_callback(dsbm_help,lparam)?1U:0U);
            case 0x7B: // WM_CONTEXTMENU
                co_return reply(co_await user_callback(dsbm_contextmenu,wparam)?1U:0U);
            case bffm_enableok:{
                const auto ok=(co_await service_callback::call_value(api("user32.dll","GetDlgItem"),{window,1}))&mask;
                if(ok)(void)co_await service_callback::call(api("user32.dll","EnableWindow"),{ok,lparam?1U:0U});
                co_return reply(0);
            }
            case bffm_setstatustexta:case bffm_setstatustextw:case bffm_setoktext:{
                if(!lparam)co_return reply(0);
                std::u16string text;
                if(message==bffm_setstatustexta)text=ansi_to_utf16_lossy(read_ansi(m,lparam,1024));else text=read_utf16_truncated(m,GuestAddress{lparam},1024);
                const auto at=scratch.text(text);
                if(at)(void)co_await service_callback::call(api("user32.dll","SetDlgItemTextW"),{window,message==bffm_setoktext?1U:status_id,at});
                co_return reply(0);
            }
            case bffm_setselectiona:case bffm_setselectionw:case bffm_setexpanded:{
                if(!wparam || !lparam)co_return reply(0);
                const auto target=message==bffm_setselectiona?ansi_to_utf16_lossy(read_ansi(m,lparam,4096)):read_utf16_truncated(m,GuestAddress{lparam},4096);
                const bool done=co_await select_path(target);
                if(done && message==bffm_setexpanded){
                    const auto selected=co_await send(tree,0x110A,9,0); // TVGN_CARET
                    if(const auto index=node_of_item(selected);index>=0){(void)co_await enumerate(static_cast<std::size_t>(index));(void)co_await send(tree,0x1102,2,selected);}
                }
                // 對話方塊程序的傳回值只表示已處理；SendMessage 的結果取自 DWLP_MSGRESULT。
                // 要在所有巢狀訊息結束後才設定（巢狀的 DefDlgProc 會先把它清為 0）。
                (void)co_await service_callback::call(api("user32.dll",x86_?"SetWindowLongW":"SetWindowLongPtrW"),{window,0,done?1U:0U});
                co_return reply(1);
            }
            default:co_return reply(0);
            }
        });
    }

    // ── DsBrowseForContainerW／A(pInfo) ──
    const auto info=arg(0);const bool wide=name=="DsBrowseForContainerW";
    if(!info)return finish(UINT32_MAX);
    return nested_continuation(state,memory,"DsuiBrowse",[this,service,wide](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned u=x86_?4U:8U;const auto b=static_cast<std::uint8_t>(u*8);
        const auto mask=x86_?std::uint64_t{UINT32_MAX}:~std::uint64_t{0};
        const auto api=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
        const auto reply=[&](std::uint32_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const auto info=call(0);
        // DSBROWSEINFO 位移：x64／x86
        const auto at=[&](unsigned x64,unsigned x86){return info+(x86_?x86:x64);};
        const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{info},32));
        const auto base_size=x86_?44U:80U,full_size=x86_?60U:112U;
        if(size<base_size)co_return reply(UINT32_MAX);
        const auto owner=m.load(GuestAddress{at(8,4)},b),caption_at=m.load(GuestAddress{at(16,8)},b),title_at=m.load(GuestAddress{at(24,12)},b);
        const auto root_at=m.load(GuestAddress{at(32,16)},b),path_at=m.load(GuestAddress{at(40,20)},b);
        const auto path_count=static_cast<std::uint32_t>(m.load(GuestAddress{at(48,24)},32)),flags=static_cast<std::uint32_t>(m.load(GuestAddress{at(52,28)},32));
        const auto callback=m.load(GuestAddress{at(56,32)},b),data=m.load(GuestAddress{at(64,36)},b);
        const auto format=static_cast<std::uint32_t>(m.load(GuestAddress{at(72,40)},32));
        const bool full=size>=full_size;
        const auto user=full && (flags&dsbi_hascredentials)?m.load(GuestAddress{at(80,44)},b):0;
        const auto password=full && (flags&dsbi_hascredentials)?m.load(GuestAddress{at(88,48)},b):0;
        const auto class_at=full?m.load(GuestAddress{at(96,52)},b):0;const auto class_count=full?static_cast<std::uint32_t>(m.load(GuestAddress{at(104,56)},32)):0U;
        if(!path_at || !path_count)co_return reply(UINT32_MAX);
        const auto read_text=[&](std::uint64_t p){
            if(!p)return std::u16string{};
            return wide?read_utf16_truncated(m,GuestAddress{p},1024):ansi_to_utf16_lossy(read_ansi(m,p,1024));};
        auto caption=read_text(caption_at);if(caption.empty())caption=u"瀏覽容器";
        const auto title=read_text(title_at);
        GuestScratch scratch(*this,m,s);
        const auto out=scratch.allocate(u),iid=scratch.allocate(16),value=scratch.allocate(24);
        if(!out || !iid || !value)co_return reply(UINT32_MAX);
        std::uint32_t auth=0x1U|0x40U|0x80U;
        if(flags&dsbi_simpleauthenticate)auth&=~0x1U;
        if(flags&dsbi_dontsignseal)auth&=~(0x40U|0x80U);
        const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> args)->service_callback::Task<std::uint32_t>{
            const auto table=m.load(GuestAddress{object},b);args.insert(args.begin(),object);
            co_return co_await service_callback::call(m.load(GuestAddress{table+index*u},b),std::move(args));};
        const auto open=[&](const std::u16string& path)->service_callback::Task<std::uint64_t>{
            m.write(GuestAddress{iid},std::span<const std::uint8_t>(iid_iads));m.store(GuestAddress{out},b,0);
            const auto text=scratch.text(path);if(!text)co_return 0;
            const auto hr=co_await service_callback::call(api("activeds.dll","ADsOpenObject"),{text,user,password,auth,iid,out});
            co_return hr&0x80000000U?0:m.load(GuestAddress{out},b);};
        const auto take_bstr=[&](std::uint64_t object,unsigned index)->service_callback::Task<std::u16string>{
            m.store(GuestAddress{out},b,0);
            if(co_await com(object,index,{out})&0x80000000U)co_return std::u16string{};
            const auto text=m.load(GuestAddress{out},b);if(!text)co_return std::u16string{};
            const auto length=static_cast<std::uint32_t>(m.load(GuestAddress{text-4},32))/2U;
            auto result=read_utf16_counted(m,GuestAddress{text},std::min<std::uint32_t>(length,4096));
            (void)co_await service_callback::call(api("oleaut32.dll","SysFreeString"),{text});
            co_return result;};
        // 根：pszRoot，否則 RootDSE 的命名內容
        std::u16string root=root_at?read_utf16_truncated(m,GuestAddress{root_at},4096):std::u16string{};
        if(root.empty()){
            const auto dse=co_await open(u"LDAP://RootDSE");
            if(dse){
                const auto attribute=scratch.text((flags&dsbi_entiredirectory)==dsbi_entiredirectory?u"rootDomainNamingContext":u"defaultNamingContext");
                const auto bstr=attribute?(co_await service_callback::call_value(api("oleaut32.dll","SysAllocString"),{attribute}))&mask:0;
                if(bstr){
                    m.fill(GuestAddress{value},0,24);
                    if(!(co_await com(dse,15,{bstr,value})&0x80000000U)){
                        if(m.load(GuestAddress{value},16)==8)if(const auto text=m.load(GuestAddress{value+8},b)){
                            const auto length=static_cast<std::uint32_t>(m.load(GuestAddress{text-4},32))/2U;
                            const auto dn=read_utf16_counted(m,GuestAddress{text},std::min<std::uint32_t>(length,4096));
                            if(!dn.empty())root=u"LDAP://"+dn;
                        }
                        (void)co_await service_callback::call(api("oleaut32.dll","VariantClear"),{value});
                    }
                    (void)co_await service_callback::call(api("oleaut32.dll","SysFreeString"),{bstr});
                }
                (void)co_await com(dse,2,{});
            }
        }
        if(root.empty())co_return reply(UINT32_MAX);
        const auto object=co_await open(root);
        if(!object)co_return reply(UINT32_MAX);
        DsNode node;node.name=co_await take_bstr(object,7);node.cls=co_await take_bstr(object,8);node.path=co_await take_bstr(object,10);
        (void)co_await com(object,2,{});
        if(node.path.empty())node.path=root;
        node.display=display_of(node.name);if(node.display.empty())node.display=node.path;
        const auto id=dsuiext_->next++;
        {
            DsBrowse browse;browse.info=info;browse.callback=callback;browse.data=data;browse.user=user;browse.password=password;
            browse.wide=wide;browse.flags=flags;browse.auth=auth;browse.nodes.push_back(std::move(node));
            dsuiext_->browses.emplace(id,std::move(browse));
        }
        const auto templ=browse_template(caption,title,flags);const auto templ_at=scratch.allocate(templ.size());
        std::int64_t result=-1;
        if(templ_at){
            m.write(GuestAddress{templ_at},std::span<const std::uint8_t>(templ));
            const auto value_returned=(co_await service_callback::call_value(api("user32.dll","DialogBoxIndirectParamW"),{0,templ_at,owner,resolve("internal-dsuiext","BrowseProc").value,id}))&mask;
            result=x86_?static_cast<std::int64_t>(static_cast<std::int32_t>(value_returned)):static_cast<std::int64_t>(value_returned);
        }
        const auto found=dsuiext_->browses.find(id);
        std::uint32_t answer=UINT32_MAX;
        std::uint64_t images=0;
        if(found!=dsuiext_->browses.end()){
            auto& br=found->second;images=br.images;
            if(result==1 && br.selected>=0 && static_cast<std::size_t>(br.selected)<br.nodes.size()){
                const auto& chosen=br.nodes[static_cast<std::size_t>(br.selected)];
                const auto text=truncate_units((flags&dsbi_return_format)?format_path(chosen.path,format):chosen.path,path_count-1);
                m.write(GuestAddress{path_at},utf16_bytes(text));
                if((flags&dsbi_returnobjectclass) && class_at && class_count)
                    m.write(GuestAddress{class_at},utf16_bytes(truncate_units(chosen.cls,class_count-1)));
                answer=1;
            }else if(result==2)answer=2;
            if(br.window)dsuiext_->windows.erase(br.window);
            dsuiext_->browses.erase(found);
        }
        if(images)(void)co_await service_callback::call(api("comctl32.dll","ImageList_Destroy"),{images});
        co_return reply(answer);
    });
}
}
