// msdrm.dll：Active Directory Rights Management Services 用戶端（AD RMS SDK 1.0 的 DRM* API）。
// - 引擎內嵌一部本機 AD RMS 伺服器，沒有 MS-RMPR 網路協定：啟用、取得授權、取得範本、線上簽署都由本機伺服器直接完成。伺服器金鑰與
//   自簽的伺服器授權者憑證（SLC）存於 sandbox Windows 磁碟的 private_key_store（類型 0x10020，machine 範圍；無法寫入時改用使用者範圍），
//   第一次使用時產生。機器憑證、RAC、CLC、EUL、擁有者授權與範本存於同一類型的使用者範圍（依虛擬使用者 SID 隔離），不使用宿主鑰匙圈。
//   NOPERSIST 旗標的授權只留在本程序的記憶體。別的伺服器簽發的 IL：取得授權經回呼回報 E_DRM_NO_CONNECT，繫結時憑證鏈不受信任。
// - XrML 1.2 文件：BODY 以 RSA PKCS#1 v1.5（SHA-256）簽章（簽署 BODY 的 UTF-8 原文）。內容金鑰為 AES-128，IL 中以 RSA-OAEP 封裝給伺服器
//   金鑰，EUL 中封裝給 RAC 的公開金鑰，繫結時以儲存區中的 RAC 私密金鑰解開。文件類型名稱、簽章格式與 AES_CBC4K 的各 4 KiB 區塊 IV
//   （AES-ECB(金鑰, 區塊序號的 128 位元小端值)）為本實作自訂；AES 為 ECB、區塊大小 16。
// - 憑證鏈為依序串接的 XrML 文件（最不受信任者在前）：RAC／CLC／EUL／機器憑證後接 SLC，離線簽署的 IL 與擁有者授權後接 CLC 與 SLC。
// - 非同步 API（DRMActivate、DRMAcquireLicense、DRMAcquireAdvisories、DRMAcquireIssuanceLicenseTemplate、DRMGetSignedIssuanceLicense(Ex)）
//   在呼叫期間完成，以 DRM_STATUS_MSG（SDK 與 WPF 的編號）同步呼叫客體回呼一次（S_DRM_COMPLETED 或失敗的 HRESULT，pvParam 只有簽署
//   時為已簽署 IL 字串），之後回傳 S_OK；參數錯誤直接回傳。CANCEL 旗標沒有進行中的要求，回傳 S_OK。
// - 字串輸出以字元計（含 NUL），屬性與 DRMGetInfo 的緩衝區以位元組計；緩衝區為 NULL 時只回報長度，太小時回報長度並回傳
//   HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)（所有輸出都先填寫，最後才回報）。查無物件或屬性為 E_DRM_QUERY_REPORTS_NO_RESULTS。
// - DRMLoadLibrary／DRMGetProcAddress 以客體 LoadLibraryExW／GetProcAddress 載入；內建的 UDStdPlg 沒有可取得的程序。
//   DRMRegisterProtectedWindow 與 DRMRegisterContent 以視窗的顯示親和性（WDA_MONITOR）保護畫面。DRMAttest／DRMVerify 依文件回傳 E_NOTIMPL。
// - 服務位置：HKLM\SOFTWARE\Microsoft\MSDRM\ServiceLocation\{Activation,EnterprisePublishing,CloudPublishing} 的預設值優先，否則為本機
//   伺服器的 http://localhost/_wmcs/... 位址（自訂）。範本由 C:\ProgramData\Microsoft\DRM\Server\Templates\*.xml 提供（自訂位置）。
// - 限制：沒有撤銷清單伺服器（DRMAcquireAdvisories 直接完成，列舉撤銷清單為空）、不支援延遲啟用的 CAB 與非靜默的驗證對話框。
#include "x64arm/windows_services.hpp"
#include "x64arm/crypto.hpp"
#include "x64arm/private_key_store.hpp"
#include "x64arm/readonly_files.hpp"
#include "x64arm/security_descriptor.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_gui.hpp"
#include "x64arm/windows_runtime.hpp"
#include "legacy_rsa_generation.hpp"
#include "service_callback_task.hpp"
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <openssl/rsa.h>
#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
#include "msdrm_xrml.inc"
#include "msdrm_license.inc"
#include "msdrm_server.inc"

// ---- 物件 ----
struct Env {bool closed{};std::uint32_t handles{1};std::u16string manifest,machine;std::vector<std::shared_ptr<Doc>> revocations;};
struct Library {std::shared_ptr<Env> env;std::u16string name;std::uint64_t module{};std::uint32_t uses{1};bool builtin{};};
struct Session {
    bool storage{};std::uint64_t callback{};std::u16string provider;std::string email;bool mismatch{};
    std::shared_ptr<Session> client;std::shared_ptr<Env> env;std::u16string il_text;std::shared_ptr<Doc> il;
};
struct Principal {std::shared_ptr<Env> env;Holder rac;Identity identity;};
struct Bound {std::shared_ptr<Doc> doc;std::shared_ptr<Env> env;Bytes key;std::string algorithm;std::vector<std::u16string> rights;Identity principal;};
struct Crypto {Bytes key;std::string algorithm;bool encrypt{};};
enum class Kind {Env,Library,Session,License,User,Right,Query,Bound,Principal,Crypto};
struct Object {
    Kind kind{};std::uint32_t refs{1};
    std::shared_ptr<Env> env;std::shared_ptr<Library> library;std::shared_ptr<Session> session;
    std::shared_ptr<License> license;std::shared_ptr<User> user;std::shared_ptr<Right> right;
    std::shared_ptr<Doc> doc;xmlNodePtr node{};std::shared_ptr<Bound> bound;std::shared_ptr<Principal> principal;std::shared_ptr<Crypto> crypto;
};
inline Object make(Kind k){Object o;o.kind=k;return o;}
// 非同步 API 的完成通知：pvParam 為 NULL 或 NUL 結尾的 UTF-16 字串。
struct Delivery {std::uint64_t callback{},context{};std::uint32_t message{},status{s_completed};std::optional<std::u16string> param;};
inline Delivery delivery(std::uint64_t callback,std::uint64_t context,std::uint32_t message,std::uint32_t status=s_completed,std::optional<std::u16string> param={}){
    return {callback,context,message,status,std::move(param)};
}

// ---- 內容加解密 ----
inline Bytes aes(const Bytes& key,bool cbc,std::span<const std::uint8_t> iv,std::span<const std::uint8_t> data,bool encrypt){
    std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)> context(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);
    Bytes out(data.size()+16);int n=0,tail=0;
    need(context && key.size()==16 && data.size()<=static_cast<std::size_t>(INT_MAX-16) &&
         EVP_CipherInit_ex(context.get(),cbc?EVP_aes_128_cbc():EVP_aes_128_ecb(),nullptr,key.data(),iv.empty()?nullptr:iv.data(),encrypt?1:0)==1 &&
         EVP_CIPHER_CTX_set_padding(context.get(),0)==1 &&
         EVP_CipherUpdate(context.get(),out.data(),&n,data.data(),static_cast<int>(data.size()))==1 &&
         EVP_CipherFinal_ex(context.get(),out.data()+n,&tail)==1,e_fail);
    out.resize(static_cast<std::size_t>(n)+static_cast<std::size_t>(tail));
    return out;
}
// AES：ECB，位置不影響結果。AES_CBC4K：每 4096 位元組一個 CBC 區塊，IV 由區塊序號（iPosition 起算）導出；最後一塊可較短（16 的倍數）。
inline Bytes transform(const Crypto& c,std::uint32_t position,std::span<const std::uint8_t> input){
    need(input.size()%16==0,e_invalidarg);
    if(c.algorithm=="AES")return aes(c.key,false,{},input,c.encrypt);
    Bytes out;out.reserve(input.size());std::uint64_t block=position;
    for(std::size_t at=0;at<input.size();at+=4096,++block){
        const auto n=std::min<std::size_t>(4096,input.size()-at);
        std::array<std::uint8_t,16> counter{};for(unsigned i=0;i<8;++i)counter[i]=static_cast<std::uint8_t>(block>>(8*i));
        const auto iv=aes(c.key,false,{},counter,true);const auto part=aes(c.key,true,iv,input.subspan(at,n),c.encrypt);
        out.insert(out.end(),part.begin(),part.end());
    }
    return out;
}
inline std::optional<std::string> key_type(std::u16string_view type){
    if(same(type,u"AES"))return std::string("AES");
    if(same(type,u"AES_CBC4K"))return std::string("AES_CBC4K");
    return std::nullopt;
}

// ---- 授權查詢 ----
// 根節點另有 content-id-*、content-sku-*（WORK 的內容與 SKU），繫結的授權另有 enabling-principal-id-*。
inline std::vector<Value> license_attributes(const Doc& d,xmlNodePtr n,std::u16string_view query,const Bound* bound){
    const auto type=lower(narrow(query));
    if(n==d.body){
        const auto work=child(d.body,"WORK");std::vector<Value> out;
        if(type=="content-id-type" || type=="content-id-value"){
            if(const auto id=child(child(work,"OBJECT"),"ID"))out.push_back(type=="content-id-type"?text_value(attr(id,"type").value_or("")):text_value(raw(id)));
            return out;
        }
        if(type=="content-sku-type" || type=="content-sku-value"){
            if(const auto sku=child(child(work,"METADATA"),"SKU"))out.push_back(type=="content-sku-type"?text_value(attr(sku,"type").value_or("")):text_value(raw(sku)));
            return out;
        }
        if(bound && (type=="enabling-principal-id-type" || type=="enabling-principal-id-value")){
            out.push_back(text_value(type=="enabling-principal-id-type"?bound->principal.id_type:bound->principal.id));
            return out;
        }
    }
    return query_attributes(d,n,query);
}

// IL 的已簽署文件；伺服器為封裝內容金鑰的對象。沒有授權取得位置時加入本機伺服器的位址。
inline std::string build_il(Context& c,const Authority& a,const License& l,const Identity& issuer,const Bytes& signer,const Bytes& key,
                            std::string_view algorithm,bool sign_it,bool official){
    License copy=l;copy.official=official;
    if(!copy.points.contains(0))copy.points[0]=Point{{},u"http://localhost/_wmcs/licensing"};
    BodyParts parts{std::string(il_type),c.guid(),principal_xml("ISSUER",issuer),"",enabling_xml(seal(a.key,key),algorithm),c.now};
    const auto body=body_xml(copy,parts,grant_rights(copy));
    return sign_it?signed_document(body,signer):"<XrML version=\"1.2\">"+body+"</XrML>";
}
// 離線簽署：以 CLC 簽署 IL，並以 CLC 簽發擁有者授權（OWNER，發給 CLC 持有者最新的 RAC）。
inline std::string publish_offline(Context& c,const Authority& a,License& l,const Holder& clc,const Bytes& key,const std::string& algorithm,bool persist,
                                   const Holder* principal=nullptr){
    Identity issuer=identity_of(issued_principal(*clc.doc));issuer.key=holder_key(*clc.doc);
    std::optional<Holder> rac;if(principal)rac=*principal;else rac=newest(c,a,rac_prefix(clc.name));need(rac.has_value(),e_needs_group);
    if(!l.owner)l.owner=std::make_shared<User>(User{widen(clc.name),{},u"Windows"});
    const auto il=build_il(c,a,l,issuer,clc.der,key,algorithm,true,false)+clc.chain;
    Identity holder=identity_of(issued_principal(*rac->doc));holder.key=holder_key(*rac->doc);
    const std::vector<std::shared_ptr<Right>> rights{std::make_shared<Right>(Right{u"OWNER",{},{},{}})};
    const auto eul=issue_eul(c,l,issuer,clc.der,holder,rights,key,algorithm);
    const auto chain=eul+clc.chain;const auto doc=parse(widen(eul));
    c.store.write(eul_name(*doc),eul_record(chain,*doc),persist);
    l.owner_license=widen(chain);
    return il;
}
}

struct MsdrmState {
    std::map<std::uint32_t,Object> handles;std::uint32_t next{0x100};
    std::map<std::string,Bytes> temporary;std::optional<Authority> authority;
    std::set<std::uint32_t> options;std::uint32_t content{};std::set<std::uint64_t> covered,protected_windows;
};

namespace {
std::uint32_t add_handle(MsdrmState& s,Object o){
    need(s.handles.size()<65536,e_outofmemory);
    for(;;){
        const auto h=s.next++;if(!s.next)s.next=0x100;
        if(h && !s.handles.contains(h)){s.handles.emplace(h,std::move(o));return h;}
    }
}
}

std::span<const WindowsServiceDescriptor> msdrm_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"msdrm.dll","DRMCreateClientSession",5,0,0,0x2},{"msdrm.dll","DRMAcquireIssuanceLicenseTemplate",7,0,0,0xb},
        {"msdrm.dll","DRMActivate",6,0,0,0x7},{"msdrm.dll","DRMGetServiceLocation",6,0,0,0x7},
        {"msdrm.dll","DRMIsActivated",3,0,0,0x3},{"msdrm.dll","DRMCheckSecurity",2,0,0,0x3},
        {"msdrm.dll","DRMCloseSession",1,0,0,0x1},{"msdrm.dll","DRMCreateLicenseStorageSession",6,0,0,0xf},
        {"msdrm.dll","DRMDuplicateSession",2,0,0,0x1},{"msdrm.dll","DRMGetClientVersion",1},
        {"msdrm.dll","DRMGetEnvironmentInfo",5,0,0,0x1},{"msdrm.dll","DRMGetIntervalTime",2,0,0,0x1},
        {"msdrm.dll","DRMGetOwnerLicense",3,0,0,0x1},{"msdrm.dll","DRMGetProcAddress",3,0,0,0x1},
        {"msdrm.dll","DRMGetSecurityProvider",5,0,0,0x1},{"msdrm.dll","DRMInitEnvironment",7,0,0,0x3},
        {"msdrm.dll","DRMLoadLibrary",5,0,0,0x3},{"msdrm.dll","DRMRegisterContent",1,0,0,0x1},
        {"msdrm.dll","DRMRegisterRevocationList",2,0,0,0x1},{"msdrm.dll","DRMRepair",0},
        {"msdrm.dll","DRMSetIntervalTime",2,0,0,0x3},{"msdrm.dll","DRMSetGlobalOptions",3,0,0,0x5},
        {"msdrm.dll","DRMAddRightWithUser",3,0,0,0x7},{"msdrm.dll","DRMClearAllRights",1,0,0,0x1},
        {"msdrm.dll","DRMCreateIssuanceLicense",8,0,0,0x50},{"msdrm.dll","DRMCreateRight",7,0,0,0x8},
        {"msdrm.dll","DRMCreateUser",4},{"msdrm.dll","DRMGetApplicationSpecificData",6,0,0,0x3},
        {"msdrm.dll","DRMGetIssuanceLicenseInfo",10,0,0,0x9},{"msdrm.dll","DRMGetIssuanceLicenseTemplate",3,0,0,0x1},
        {"msdrm.dll","DRMGetMetaData",13,0,0,0x1},{"msdrm.dll","DRMGetNameAndDescription",7,0,0,0x3},
        {"msdrm.dll","DRMGetRevocationPoint",12,0,0,0x1},{"msdrm.dll","DRMGetRightExtendedInfo",6,0,0,0x3},
        {"msdrm.dll","DRMGetRightInfo",5,0,0,0x1},{"msdrm.dll","DRMGetSignedIssuanceLicense",10,0,0,0x17},
        {"msdrm.dll","DRMGetUsagePolicy",16,0,0,0x3},{"msdrm.dll","DRMGetUserInfo",7,0,0,0x1},
        {"msdrm.dll","DRMGetUserRights",4,0,0,0x7},{"msdrm.dll","DRMGetUsers",3,0,0,0x3},
        {"msdrm.dll","DRMSetApplicationSpecificData",4,0,0,0x3},{"msdrm.dll","DRMSetMetaData",7,0,0,0x1},
        {"msdrm.dll","DRMSetNameAndDescription",5,0,0,0x7},{"msdrm.dll","DRMSetRevocationPoint",8,0,0,0x3},
        {"msdrm.dll","DRMSetUsagePolicy",11,0,0,0x40f},{"msdrm.dll","DRMCloseEnvironmentHandle",1,0,0,0x1},
        {"msdrm.dll","DRMCloseHandle",1,0,0,0x1},{"msdrm.dll","DRMClosePubHandle",1,0,0,0x1},
        {"msdrm.dll","DRMCloseQueryHandle",1,0,0,0x1},{"msdrm.dll","DRMDuplicateEnvironmentHandle",2,0,0,0x1},
        {"msdrm.dll","DRMDuplicateHandle",2,0,0,0x1},{"msdrm.dll","DRMDuplicatePubHandle",2,0,0,0x1},
        {"msdrm.dll","DRMGetUnboundLicenseAttribute",6,0,0,0x5},{"msdrm.dll","DRMGetUnboundLicenseAttributeCount",3,0,0,0x1},
        {"msdrm.dll","DRMGetUnboundLicenseObject",4,0,0,0x5},{"msdrm.dll","DRMGetUnboundLicenseObjectCount",3,0,0,0x1},
        {"msdrm.dll","DRMParseUnboundLicense",2},{"msdrm.dll","DRMCreateBoundLicense",5,0,0,0x1},
        {"msdrm.dll","DRMCreateEnablingPrincipal",6,0,0,0x3},{"msdrm.dll","DRMGetBoundLicenseAttribute",6,0,0,0x5},
        {"msdrm.dll","DRMGetBoundLicenseAttributeCount",3,0,0,0x1},{"msdrm.dll","DRMGetBoundLicenseObject",4,0,0,0x5},
        {"msdrm.dll","DRMGetBoundLicenseObjectCount",3,0,0,0x1},{"msdrm.dll","DRMAcquireAdvisories",4,0,0,0x1},
        {"msdrm.dll","DRMAcquireLicense",7,0,0,0x3},{"msdrm.dll","DRMAddLicense",3,0,0,0x3},
        {"msdrm.dll","DRMConstructCertificateChain",4,0,0,0x1},{"msdrm.dll","DRMDeconstructCertificateChain",4,0,0,0x2},
        {"msdrm.dll","DRMDeleteLicense",2,0,0,0x1},{"msdrm.dll","DRMEnumerateLicense",6,0,0,0x7},
        {"msdrm.dll","DRMGetCertificateChainCount",2},{"msdrm.dll","DRMAttest",5,0,0,0x5},
        {"msdrm.dll","DRMCreateEnablingBitsDecryptor",5,0,0,0x5},{"msdrm.dll","DRMCreateEnablingBitsEncryptor",5,0,0,0x5},
        {"msdrm.dll","DRMDecrypt",6,0,0,0x7},{"msdrm.dll","DRMEncrypt",6,0,0,0x7},
        {"msdrm.dll","DRMVerify",8},{"msdrm.dll","DRMDecode",4},
        {"msdrm.dll","DRMEncode",5,0,0,0x2},{"msdrm.dll","DRMGetInfo",5,0,0,0x1},
        {"msdrm.dll","DRMGetTime",3,0,0,0x3},{"msdrm.dll","DRMIsWindowProtected",2},
        {"msdrm.dll","DRMRegisterProtectedWindow",2,0,0,0x1},{"msdrm.dll","DRMGetSignedIssuanceLicenseEx",11,0,0,0x197},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_msdrm(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view name=service.symbol;
    const auto done=[&](std::uint32_t hr){arg.return_to(state,hr);return std::optional<std::uint32_t>{};};
    static std::once_flag initialized;std::call_once(initialized,[]{xmlInitParser();});
    // 需要呼叫客體函式（回呼、LoadLibraryExW、GetProcAddress、FreeLibrary）的入口以協程執行；完成後重入時交回原協程的結果。
    const bool coroutine=name=="DRMActivate" || name=="DRMAcquireLicense" || name=="DRMAcquireAdvisories" || name=="DRMAcquireIssuanceLicenseTemplate" ||
        name=="DRMGetSignedIssuanceLicense" || name=="DRMGetSignedIssuanceLicenseEx" || name=="DRMLoadLibrary" || name=="DRMGetProcAddress" ||
        name=="DRMCloseHandle";
    if(coroutine && service_callback::completed(this,threads_.current,service.symbol,state))
        return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新建立");});
    if(!msdrm_)msdrm_=std::make_shared<MsdrmState>();
    auto& s=*msdrm_;
    const unsigned unit=x86_?4U:8U;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto pointer=[&](std::uint64_t p){return memory.load(GuestAddress{p},static_cast<std::uint8_t>(unit*8));};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){memory.store(GuestAddress{p},32,v);};
    const auto text=[&](std::uint64_t p)->std::optional<std::u16string>{if(!p)return std::nullopt;return read_utf16(memory,GuestAddress{p},1U<<20);};
    const auto required=[&](std::uint64_t p){auto t=text(p);need(t.has_value(),e_invalidarg);return std::move(*t);};
    const auto nonempty=[&](std::uint64_t p){auto t=required(p);need(!t.empty(),e_invalidarg);return t;};
    const auto writable=[&](std::uint64_t p,std::size_t n){need(p!=0,e_invalidarg);memory.check(GuestAddress{p},n,Access::Write);};
    bool short_buffer=false;
    // 字串輸出（字元數含 NUL）；optional 時長度指標可為 NULL（不輸出此欄位）。
    const auto put_text=[&](std::uint64_t length,std::uint64_t buffer,std::u16string_view value,bool optional=false){
        if(!length){need(optional,e_invalidarg);return;}
        need(value.size()<UINT32_MAX-1U,e_outofmemory);const auto n=static_cast<std::uint32_t>(value.size()+1);
        if(!buffer){store32(length,n);return;}
        const auto capacity=load32(length);store32(length,n);
        if(capacity<n){short_buffer=true;return;}
        memory.write(GuestAddress{buffer},utf16_bytes(value));
    };
    const auto put_bytes=[&](std::uint64_t length,std::uint64_t buffer,std::span<const std::uint8_t> value){
        need(length!=0,e_invalidarg);need(value.size()<=UINT32_MAX,e_outofmemory);const auto n=static_cast<std::uint32_t>(value.size());
        if(!buffer){store32(length,n);return;}
        const auto capacity=load32(length);store32(length,n);
        if(capacity<n){short_buffer=true;return;}
        if(n)memory.write(GuestAddress{buffer},value);
    };
    const auto finish=[&]{return done(short_buffer?e_insufficient:0U);};
    const auto read_time=[&](std::uint64_t p)->std::optional<std::int64_t>{
        if(!p)return std::nullopt;SystemTime t{};
        for(unsigned i=0;i<8;++i)t[i]=static_cast<std::uint16_t>(memory.load(GuestAddress{p+2U*i},16));
        const auto v=from_systemtime(t);need(v.has_value(),e_invalidarg);return v;
    };
    const auto write_time=[&](std::uint64_t p,std::optional<std::int64_t> v){
        if(!p)return;const auto t=v?to_systemtime(*v):SystemTime{};
        for(unsigned i=0;i<8;++i)memory.store(GuestAddress{p+2U*i},16,t[i]);
    };
    const auto find=[&](std::uint32_t h,std::initializer_list<Kind> kinds)->Object&{
        const auto f=s.handles.find(h);need(f!=s.handles.end(),e_invalid_handle);
        for(const auto k:kinds)if(f->second.kind==k)return f->second;
        fail(e_invalid_handle);
    };
    const auto out_handle=[&](std::uint64_t p,Object o){writable(p,4);store32(p,add_handle(s,std::move(o)));};
    const auto env_of=[&](std::uint32_t h)->std::shared_ptr<Env>{auto e=find(h,{Kind::Env}).env;need(!e->closed,e_env_not_loaded);return e;};
    const auto license_of_handle=[&](std::uint32_t h)->License&{return *find(h,{Kind::License}).license;};
    const auto now=[&]{return static_cast<std::int64_t>(runtime_.system_filetime()/10000000ULL)-INT64_C(11644473600);};
    // 伺服器環境：目前使用者的預設身分為小寫 name@domain（沒有網域時 name@localhost）。
    const auto context=[&]{
        initialize_tokens();
        const auto token=effective_token_id();
        const auto account=security::resolve_account(runtime_.token_objects.at(token).user.sid,runtime_.token_objects.at(1).user.sid);
        const std::string user=account && !account->name.empty()?std::string(account->name):std::string("user");
        const std::string domain=account && !account->domain.empty()?std::string(account->domain):std::string("localhost");
        Context c{Store{private_key_context(),&s.temporary},now(),lower(user+"@"+domain),token_user_sid_string(token),
            [this](unsigned bits){
                std::uint32_t error=0;
                auto der=legacy_crypto::generate_rsa(runtime_,bits,[this](std::span<std::uint8_t> b){return random_bytes(b);},&error);
                if(!der)fail(e_fail);
                return std::move(*der);
            },
            [this](std::span<std::uint8_t> b){if(!random_bytes(b))fail(e_fail);}};
        return c;
    };
    const auto authority_of=[&](Context& c)->const Authority&{if(!s.authority)s.authority=authority(c);return *s.authority;};
    // 回呼客體一次，回傳 S_OK。
    const auto deliver=[&](Delivery d)->std::optional<std::uint32_t>{
        return nested_continuation(state,memory,service.symbol,[this,service,d](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(gs,m,service);std::uint32_t hr=0;
            try{
                GuestScratch scratch(*this,m,gs);std::uint64_t param=0;
                if(d.param){param=scratch.text(*d.param);need(param!=0,e_outofmemory);}
                (void)co_await service_callback::call(d.callback,{d.message,d.status,param,d.context});
            }catch(const Failure& f){hr=f.code;}catch(const MemoryFault&){hr=e_invalidarg;}catch(const std::bad_alloc&){hr=e_outofmemory;}
            call.return_to(gs,hr);co_return std::nullopt;});
    };
    const auto rac_from=[&](Context& c,const Authority& a,std::u16string_view chain)->Holder{
        const auto docs=parse_chain(chain);need(body_is(*docs[0],rac_type),e_principal_failure);
        const auto status=verify_chain(docs,a,c.now,true);need(status==0,status==e_bind_validity?e_bind_validity:e_principal_failure);
        const auto key=holder_key(*docs[0]);need(key.has_value(),e_principal_failure);
        auto h=holder_by_key(c,"rac:",*key);need(h.has_value(),e_principal_failure);
        return std::move(*h);
    };
    // 內容金鑰的選擇（DRMGetSignedIssuanceLicense(Ex)）。
    const auto choose_key=[&](std::uint32_t flags,std::uint64_t data,std::uint32_t size,std::uint64_t type_text,const License& l)->std::pair<Bytes,std::string>{
        const auto type=text(type_text);std::string algorithm="AES";
        if(type && !type->empty()){const auto t=key_type(*type);need(t.has_value(),e_invalid_algorithm);algorithm=*t;}
        if(flags&sign_reuse_key){
            need(!(flags&sign_auto_key) && !data && !size && l.reuse_key.has_value(),e_invalidarg);
            return {*l.reuse_key,l.reuse_type.empty()?algorithm:l.reuse_type};
        }
        if(flags&sign_auto_key){Bytes k(16);if(!random_bytes(k))fail(e_fail);return {k,algorithm};}
        need(data!=0,e_invalidarg);need(size==16,e_invalid_keylength);
        Bytes k(16);memory.read(GuestAddress{data},k);return {k,algorithm};
    };
    try{
        // ==== 環境、程式庫與一般資訊 ====
        if(name=="DRMInitEnvironment"){
            need(u32(0)==0 && u32(1)<=1,e_invalidarg);(void)nonempty(arg(2));
            writable(arg(5),4);writable(arg(6),4);
            auto env=std::make_shared<Env>();env->manifest=text(arg(3)).value_or(u"");env->machine=text(arg(4)).value_or(u"");
            Object e=make(Kind::Env);e.env=env;Object l=make(Kind::Library);l.library=std::make_shared<Library>(Library{env,u"UDStdPlg",0,1,true});
            const auto he=add_handle(s,std::move(e));
            try{store32(arg(6),add_handle(s,std::move(l)));}catch(...){s.handles.erase(he);throw;}
            store32(arg(5),he);return done(0);
        }
        if(name=="DRMLoadLibrary"){
            const auto env=env_of(u32(0));need(u32(1)<=1,e_invalidarg);const auto library=nonempty(arg(2));need(arg(3)==0,e_invalidarg);writable(arg(4),4);
            for(auto& [h,o]:s.handles)if(o.kind==Kind::Library && o.library->env==env && same(o.library->name,library)){++o.refs;++o.library->uses;store32(arg(4),h);return done(0);}
            if(same(library,u"UDStdPlg")){Object o=make(Kind::Library);o.library=std::make_shared<Library>(Library{env,u"UDStdPlg",0,1,true});store32(arg(4),add_handle(s,std::move(o)));return done(0);}
            const auto output=arg(4);
            return nested_continuation(state,memory,service.symbol,[this,service,library,env,output](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);std::uint32_t hr=0;
                try{
                    GuestScratch scratch(*this,m,gs);const auto path=scratch.text(library);need(path!=0,e_outofmemory);
                    const auto module=co_await service_callback::call_value(resolve("kernel32.dll","LoadLibraryExW").value,{path,0,0});
                    need(module!=0,e_library_fail);
                    std::uint32_t failure=env->closed?e_env_not_loaded:0U,handle=0;
                    if(!failure){
                        try{
                            Object o=make(Kind::Library);o.library=std::make_shared<Library>(Library{env,library,module,1,false});
                            handle=add_handle(*msdrm_,std::move(o));m.store(GuestAddress{output},32,handle);
                        }catch(const Failure& f){failure=f.code;}catch(const MemoryFault&){failure=e_invalidarg;}catch(const std::bad_alloc&){failure=e_outofmemory;}
                        if(failure && handle)msdrm_->handles.erase(handle);
                    }
                    if(failure){(void)co_await service_callback::call(resolve("kernel32.dll","FreeLibrary").value,{module});fail(failure);}
                }catch(const Failure& f){hr=f.code;}catch(const MemoryFault&){hr=e_invalidarg;}catch(const std::bad_alloc&){hr=e_outofmemory;}
                call.return_to(gs,hr);co_return std::nullopt;});
        }
        if(name=="DRMGetProcAddress"){
            const auto& o=find(u32(0),{Kind::Library});need(!o.library->env->closed,e_env_not_loaded);
            const auto proc=nonempty(arg(1));writable(arg(2),unit);need(!o.library->builtin,e_library_fail);
            std::string ascii;for(const char16_t c:proc){need(c<0x80,e_invalidarg);ascii.push_back(static_cast<char>(c));}
            const auto module=o.library->module,output=arg(2);const auto bits=static_cast<std::uint8_t>(unit*8);
            return nested_continuation(state,memory,service.symbol,[this,service,ascii,module,output,bits](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);std::uint32_t hr=0;
                try{
                    GuestScratch scratch(*this,m,gs);const auto p=scratch.allocate(ascii.size()+1);need(p!=0,e_outofmemory);
                    m.write(GuestAddress{p},std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(ascii.data()),ascii.size()));
                    const auto address=co_await service_callback::call_value(resolve("kernel32.dll","GetProcAddress").value,{module,p});
                    need(address!=0,e_library_fail);m.store(GuestAddress{output},bits,address);
                }catch(const Failure& f){hr=f.code;}catch(const MemoryFault&){hr=e_invalidarg;}catch(const std::bad_alloc&){hr=e_outofmemory;}
                call.return_to(gs,hr);co_return std::nullopt;});
        }
        if(name=="DRMCloseHandle"){
            const auto f=s.handles.find(u32(0));need(f!=s.handles.end(),e_invalid_handle);
            const auto kind=f->second.kind;
            need(kind==Kind::Library || kind==Kind::Query || kind==Kind::Bound || kind==Kind::Principal || kind==Kind::Crypto,e_invalid_handle);
            if(kind!=Kind::Library){s.handles.erase(f);return done(0);}
            const auto library=f->second.library;if(--f->second.refs==0)s.handles.erase(f);
            const auto result=library->env->closed?e_env_not_loaded:0U;
            if(--library->uses || !library->module)return done(result);
            const auto module=library->module;
            return nested_continuation(state,memory,service.symbol,[this,service,module,result](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);
                (void)co_await service_callback::call(resolve("kernel32.dll","FreeLibrary").value,{module});
                call.return_to(gs,result);co_return std::nullopt;});
        }
        if(name=="DRMCloseEnvironmentHandle"){
            const auto f=s.handles.find(u32(0));need(f!=s.handles.end() && f->second.kind==Kind::Env,e_invalid_handle);
            const auto env=f->second.env;s.handles.erase(f);if(env->handles && --env->handles==0)env->closed=true;
            return done(0);
        }
        if(name=="DRMDuplicateEnvironmentHandle"){
            const auto env=env_of(u32(0));writable(arg(1),4);Object o=make(Kind::Env);o.env=env;store32(arg(1),add_handle(s,std::move(o)));++env->handles;
            return done(0);
        }
        if(name=="DRMDuplicateHandle" || name=="DRMDuplicatePubHandle" || name=="DRMDuplicateSession"){
            const auto& o=name=="DRMDuplicateHandle"?find(u32(0),{Kind::Library,Kind::Query,Kind::Bound,Kind::Principal,Kind::Crypto}):
                name=="DRMDuplicatePubHandle"?find(u32(0),{Kind::License,Kind::User,Kind::Right}):find(u32(0),{Kind::Session});
            if(o.kind==Kind::Library)need(!o.library->env->closed,e_env_not_loaded);
            Object copy=o;copy.refs=1;writable(arg(1),4);store32(arg(1),add_handle(s,copy));if(copy.kind==Kind::Library)++copy.library->uses;
            return done(0);
        }
        if(name=="DRMClosePubHandle" || name=="DRMCloseQueryHandle" || name=="DRMCloseSession"){
            const auto f=s.handles.find(u32(0));need(f!=s.handles.end(),e_invalid_handle);const auto k=f->second.kind;
            need(name=="DRMClosePubHandle"?(k==Kind::License || k==Kind::User || k==Kind::Right):name=="DRMCloseQueryHandle"?k==Kind::Query:k==Kind::Session,e_invalid_handle);
            s.handles.erase(f);return done(0);
        }
        if(name=="DRMCheckSecurity"){(void)env_of(u32(0));need(u32(1)>=1 && u32(1)<=10,e_invalidarg);return done(0);}
        if(name=="DRMRegisterRevocationList"){
            const auto env=env_of(u32(0));const auto list=parse_chain(nonempty(arg(1)));
            need(env->revocations.size()+list.size()<=256,e_outofmemory);env->revocations.insert(env->revocations.end(),list.begin(),list.end());
            return done(0);
        }
        if(name=="DRMGetEnvironmentInfo"){
            const auto env=env_of(u32(0));const auto query=lower(narrow(nonempty(arg(1))));Value v;
            if(query=="api-version" || query=="secrep-version")v=text_value("1.0");
            else if(query=="manifest-xrml"){need(!env->manifest.empty(),e_no_results);v=text_value(narrow(env->manifest));}
            else if(query=="machine-certificate-xrml"){
                std::u16string machine=env->machine;
                if(machine.empty()){auto c=context();const auto& a=authority_of(c);const auto m=machine_certificate(c,a);need(m.has_value(),e_no_results);machine=widen(m->chain);}
                v=text_value(narrow(machine));
            }else fail(e_bad_query);
            if(arg(2)){writable(arg(2),4);store32(arg(2),v.encoding);}
            put_bytes(arg(3),arg(4),v.data);return finish();
        }
        if(name=="DRMGetSecurityProvider"){
            need(arg(1) && arg(3) && (arg(2)==0)==(arg(4)==0),e_invalidarg);
            put_text(arg(1),arg(2),u"filename");put_text(arg(3),arg(4),u"C:\\Windows\\System32\\msdrm.dll");return finish();
        }
        if(name=="DRMGetTime"){
            (void)env_of(u32(0));writable(arg(2),16);
            if(u32(1)==0){
                const auto ft=runtime_.system_filetime();auto t=to_systemtime(now());t[7]=static_cast<std::uint16_t>(ft/10000ULL%1000ULL);
                for(unsigned i=0;i<8;++i)memory.store(GuestAddress{arg(2)+2U*i},16,t[i]);
            }else if(u32(1)==1)(void)nested_service(state,memory,"kernel32.dll","GetLocalTime",{arg(2)});
            else fail(e_invalidarg);
            return done(0);
        }
        if(name=="DRMGetClientVersion"){
            const auto p=arg(0);writable(p,1556);need(load32(p)==1,e_invalid_version);
            const std::array<std::uint32_t,4> version{6,1,7601,24546};for(unsigned i=0;i<4;++i)store32(p+4+4U*i,version[i]);
            memory.write(GuestAddress{p+20},utf16_bytes(u"Production"));return done(0);
        }
        if(name=="DRMRepair"){
            auto c=context();const auto& a=authority_of(c);
            const bool machine=machine_certificate(c,a).has_value();
            if(!machine)(void)c.store.erase("machine");
            bool rac=false;
            for(const auto& [n,raw]:c.store.list("rac:")){
                bool good=machine;if(good)try{good=usable(holder_of(raw),a,c.now);}catch(const Failure&){good=false;}
                if(good)rac=true;else (void)c.store.erase(n);
            }
            for(const auto& [n,raw]:c.store.list("clc:")){
                bool good=machine && rac;if(good)try{good=usable(holder_of(raw),a,c.now);}catch(const Failure&){good=false;}
                if(!good)(void)c.store.erase(n);
            }
            return done(0);
        }
        if(name=="DRMRegisterContent"){
            std::vector<std::uint64_t> changed;
            if(u32(0)){
                if(s.content++==0)for(auto& [h,w]:gui_.windows)if(!(w.style&0x40000000U) && !w.display_affinity){w.display_affinity=1;s.covered.insert(h);changed.push_back(h);}
            }else if(s.content && --s.content==0){
                for(const auto h:s.covered){
                    const auto w=gui_.windows.find(h);
                    if(w!=gui_.windows.end() && w->second.display_affinity==1 && !s.protected_windows.contains(h)){w->second.display_affinity=0;changed.push_back(h);}
                }
                s.covered.clear();
            }
            for(const auto h:changed)present_gui(h);
            return done(0);
        }
        if(name=="DRMSetGlobalOptions"){
            need(u32(0)<=1,e_invalidarg);need(!s.options.contains(u32(0)),e_global_option_set);s.options.insert(u32(0));return done(0);
        }
        if(name=="DRMRegisterProtectedWindow"){
            (void)env_of(u32(0));const auto w=gui_.windows.find(arg(1));
            if(w==gui_.windows.end()){need(!shared_gui_window(arg(1),false).has_value(),e_window_registration_failed);fail(e_invalid_window);}
            need((w->second.style&0x10000000U)!=0,e_window_registration_failed);
            w->second.display_affinity=1;s.protected_windows.insert(arg(1));present_gui(arg(1));return done(0);
        }
        if(name=="DRMIsWindowProtected"){
            writable(arg(1),4);std::uint32_t affinity=0;
            if(const auto w=gui_.windows.find(arg(0));w!=gui_.windows.end())affinity=w->second.display_affinity;
            else if(const auto shared=shared_gui_window(arg(0),false))affinity=shared->display_affinity;
            else fail(e_invalid_window);
            store32(arg(1),affinity?1U:0U);return done(0);
        }
        if(name=="DRMAttest" || name=="DRMVerify")return done(e_notimpl);
        if(name=="DRMEncode"){
            need(same(nonempty(arg(0)),u"base64"),e_invalidarg);const auto n=u32(1);need(n==0 || arg(2),e_invalidarg);need(n<=0x40000000U,e_outofmemory);
            Bytes data(n);if(n)memory.read(GuestAddress{arg(2)},data);put_text(arg(3),arg(4),widen(base64(data)));return finish();
        }
        if(name=="DRMDecode"){
            need(same(nonempty(arg(0)),u"base64"),e_invalidarg);const auto bytes=unbase64(narrow(required(arg(1))));need(bytes.has_value(),e_invalidarg);
            put_bytes(arg(2),arg(3),*bytes);return finish();
        }
        if(name=="DRMConstructCertificateChain"){
            const auto count=u32(0);need(count>0 && count<=256 && arg(1),e_invalidarg);std::u16string chain;
            for(std::uint32_t i=0;i<count;++i){const auto cert=nonempty(pointer(arg(1)+std::uint64_t{unit}*i));(void)split_chain(cert);chain+=cert;}
            put_text(arg(2),arg(3),chain);return finish();
        }
        if(name=="DRMDeconstructCertificateChain"){
            const auto parts=split_chain(nonempty(arg(0)));need(u32(1)<parts.size(),e_no_more_data);put_text(arg(2),arg(3),parts[u32(1)]);return finish();
        }
        if(name=="DRMGetCertificateChainCount"){
            const auto parts=split_chain(nonempty(arg(0)));writable(arg(1),4);store32(arg(1),static_cast<std::uint32_t>(parts.size()));return done(0);
        }

        // ==== 工作階段、啟用與服務位置 ====
        if(name=="DRMCreateClientSession"){
            need(arg(0)!=0 && u32(1)<=1,e_invalidarg);const auto provider=nonempty(arg(2));
            need(same(provider,u"WindowsAuthProvider") || same(provider,u"PassportAuthProvider"),e_invalidarg);writable(arg(4),4);
            auto c=context();auto session=std::make_shared<Session>();session->callback=arg(0);session->provider=provider;
            const auto id=text(arg(3));
            if(id && !id->empty()){session->email=lower(narrow(*id));session->mismatch=same(provider,u"WindowsAuthProvider") && session->email!=c.email;}
            else session->email=c.email;
            Object o=make(Kind::Session);o.session=session;store32(arg(4),add_handle(s,std::move(o)));return done(0);
        }
        if(name=="DRMCreateLicenseStorageSession"){
            const auto env=env_of(u32(0));const auto& l=find(u32(1),{Kind::Library});need(l.library->env==env,e_incompatible);
            const auto client=find(u32(2),{Kind::Session}).session;need(!client->storage,e_invalid_handle);need(u32(3)==0,e_invalidarg);
            const auto il=nonempty(arg(4));const auto docs=parse_chain(il);need(body_is(*docs[0],il_type),e_invalid_license);writable(arg(5),4);
            auto session=std::make_shared<Session>(*client);session->storage=true;session->client=client;session->env=env;session->il_text=il;session->il=docs[0];
            Object o=make(Kind::Session);o.session=session;store32(arg(5),add_handle(s,std::move(o)));return done(0);
        }
        if(name=="DRMActivate"){
            const auto session=find(u32(0),{Kind::Session}).session;need(!session->storage,e_invalid_handle);const auto f=u32(1);
            need(!(f&~activate_all),e_invalidarg);if(f&activate_cancel)return done(0);
            const bool machine=(f&activate_machine)!=0,group=(f&activate_group)!=0;need(machine!=group,e_invalidarg);
            if(machine)need((f&activate_silent)!=0,e_invalidarg);
            if(arg(3))need(load32(arg(3))==0,e_invalid_version);
            auto c=context();const auto& a=authority_of(c);auto d=delivery(session->callback,arg(4),machine?msg_activate_machine:msg_activate_group);
            if(machine){if(machine_certificate(c,a))d.status=s_already_activated;else (void)machine_activation(c,a);}
            else{
                need(machine_certificate(c,a).has_value(),e_needs_machine);need(!session->mismatch,e_id_mismatch);
                (void)issue_rac(c,a,session->email,session->provider,(f&activate_temporary)!=0);
            }
            return deliver(d);
        }
        if(name=="DRMIsActivated"){
            const auto session=find(u32(0),{Kind::Session}).session;need(!session->storage && arg(2)==0,e_invalidarg);
            auto c=context();const auto& a=authority_of(c);
            if(u32(1)==activate_machine){need(machine_certificate(c,a).has_value(),e_needs_machine);return done(0);}
            need(u32(1)==activate_group,e_invalidarg);need(!session->mismatch,e_id_mismatch);
            need(newest(c,a,rac_prefix(session->email)).has_value(),e_needs_group);return done(0);
        }
        if(name=="DRMGetServiceLocation"){
            if(u32(0))(void)find(u32(0),{Kind::Session});
            const auto base=u32(1)&~service_silent,location=u32(2);
            need(base==service_activation || base==service_certification || base==service_publishing || base==service_clientlicensor,e_invalidarg);
            need(location==location_internet || location==location_enterprise,e_invalidarg);
            const bool certification=base==service_activation || base==service_certification;const auto il=text(arg(3));
            if(location==location_internet && certification && !il)fail(e_use_default);
            std::u16string url;
            if(il && !il->empty()){const auto l=license_of(*parse_chain(*il).front());if(const auto p=l.points.find(certification?0U:1U);p!=l.points.end())url=p->second.url;}
            if(url.empty()){
                const std::u16string key=std::u16string(u"SOFTWARE\\Microsoft\\MSDRM\\ServiceLocation\\")+
                    (certification?u"Activation":location==location_internet?u"CloudPublishing":u"EnterprisePublishing");
                GuestScratch scratch(*this,memory,state);const auto subkey=scratch.text(key),buffer=scratch.allocate(4096),size=scratch.allocate(4);
                if(subkey && buffer && size){
                    store32(size,4096);const auto root=x86_?std::uint64_t{0x80000002U}:UINT64_C(0xffffffff80000002);
                    if(!static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegGetValueW",{root,subkey,0,2,0,buffer,size})))
                        try{url=read_utf16(memory,GuestAddress{buffer},2047);}catch(const std::invalid_argument&){url.clear();}
                }
            }
            if(url.empty())url=certification?u"http://localhost/_wmcs/certification":u"http://localhost/_wmcs/licensing";
            put_text(arg(4),arg(5),url);return finish();
        }

        // ==== 授權取得與儲存 ====
        if(name=="DRMAcquireLicense"){
            const auto session=find(u32(0),{Kind::Session}).session;const auto f=u32(1);
            need(!(f&~al_all) && !(f&al_nonsilent),e_invalidarg);if(f&al_cancel)return done(0);
            need(arg(3)==0,e_invalidarg);const auto credential=text(arg(2));(void)text(arg(4));const auto url=text(arg(5));
            if(!session->storage)need(url && !url->empty(),e_invalidarg);
            auto c=context();const auto& a=authority_of(c);const bool persist=!(f&al_nopersist);
            auto d=delivery(session->callback,arg(6),session->storage?msg_acquire_license:msg_acquire_clc);
            try{
                const auto rac=[&]{
                    if(credential && !credential->empty())return rac_from(c,a,*credential);
                    auto h=newest(c,a,rac_prefix(session->email));need(h.has_value(),e_needs_group);return std::move(*h);
                }();
                if(!session->storage)(void)issue_clc(c,a,rac,persist);
                else{
                    const auto docs=parse_chain(session->il_text);
                    if(verify_chain(docs,a,c.now,false))fail(e_no_connect);
                    need(!expired(*docs[0],c.now),e_bind_validity);
                    const auto [key,algorithm]=il_key(*docs[0],a);const auto l=license_of(*docs[0]);
                    Identity holder=identity_of(issued_principal(*rac.doc));holder.key=holder_key(*rac.doc);
                    const auto rights=rights_for(l,rac.name,holder.id_type=="Windows"?holder.id:std::string{});need(!rights.empty(),e_request_denied);
                    const auto eul=issue_eul(c,l,a.identity,a.der,holder,rights,key,algorithm);const auto doc=parse(widen(eul));
                    c.store.write(eul_name(*doc),eul_record(eul+a.slc,*doc),persist);
                }
            }catch(const Failure& x){d.status=x.code;}
            return deliver(d);
        }
        if(name=="DRMAcquireAdvisories"){
            const auto session=find(u32(0),{Kind::Session}).session;need(session->storage,e_invalid_handle);
            (void)parse_chain(nonempty(arg(1)));(void)text(arg(2));
            return deliver(delivery(session->callback,arg(3),msg_acquire_advisory));
        }
        if(name=="DRMAddLicense"){
            const auto session=find(u32(0),{Kind::Session}).session;need(session->storage,e_invalid_handle);need(u32(1)<=1,e_invalidarg);
            const auto chain=nonempty(arg(2));const auto docs=parse_chain(chain);need(body_is(*docs[0],eul_type),e_invalid_license);
            auto c=context();const auto& a=authority_of(c);const auto status=verify_chain(docs,a,c.now,false);need(status==0,status);
            c.store.write(eul_name(*docs[0]),eul_record(narrow(chain),*docs[0]),u32(1)==1);return done(0);
        }
        if(name=="DRMDeleteLicense"){
            const auto session=find(u32(0),{Kind::Session}).session;const auto id=lower(narrow(nonempty(arg(1))));
            auto c=context();bool found=c.store.erase("eul:"+id);
            if(!session->storage){
                for(const auto prefix:{"rac:","clc:"})for(const auto& [n,raw]:c.store.list(prefix)){
                    try{if(lower(license_id(*holder_of(raw).doc))==id && c.store.erase(n))found=true;}catch(const Failure&){}
                }
                if(c.store.erase("template:"+id))found=true;
                for(const auto& [n,raw]:c.store.list("eul:")){
                    try{const auto fields=unpack(raw);if(fields.size()>=2 && lower(text_of(fields[1]))==id && c.store.erase(n))found=true;}catch(const Failure&){}
                }
            }
            need(found,e_record_not_found);return done(0);
        }
        if(name=="DRMEnumerateLicense"){
            const auto session=find(u32(0),{Kind::Session}).session;const auto f=u32(1),index=u32(2);
            const auto base=f&~(el_expired|el_issuer_name);need(std::popcount(base)==1,e_invalidarg);
            if(f&el_issuer_name)need(!(f&el_expired) && (base&(el_clc|el_group|el_specified_clc|el_specified_group)),e_invalidarg);
            const bool include_expired=(f&el_expired)!=0;
            auto c=context();std::vector<std::u16string> items;
            const auto certificates=[&](std::string_view prefix,bool lid,bool holder_text){
                for(const auto& [n,raw]:c.store.list(prefix)){
                    try{
                        const auto h=holder_of(raw);if(!include_expired && expired(*h.doc,c.now))continue;
                        items.push_back(widen((f&el_issuer_name)?issuer_name(*h.doc):lid?license_id(*h.doc):holder_text?holder_name(*h.doc):h.chain));
                    }catch(const Failure&){}
                }
            };
            if(base&(el_group|el_group_lid|el_group_name|el_specified_group|el_clc|el_clc_lid|el_specified_clc))need(!session->mismatch,e_id_mismatch);
            if(base==el_machine){
                const auto raw=c.store.read("machine");need(raw.has_value(),e_needs_machine);
                const auto h=holder_of(*raw);if(include_expired || !expired(*h.doc,c.now))items.push_back(widen(h.chain));
            }
            else if(base==el_group || base==el_group_lid || base==el_group_name)certificates("rac:",base==el_group_lid,base==el_group_name);
            else if(base==el_specified_group)certificates(rac_prefix(session->email),false,false);
            else if(base==el_clc || base==el_clc_lid)certificates("clc:",base==el_clc_lid,false);
            else if(base==el_specified_clc)certificates(clc_prefix(session->email),false,false);
            else if(base==el_eul || base==el_eul_lid){
                std::string wanted;
                if(session->storage)if(const auto id=child(child(child(session->il->body,"WORK"),"OBJECT"),"ID"))wanted=raw(id);
                for(const auto& [n,raw]:c.store.list("eul:")){
                    try{
                        const auto fields=unpack(raw);need(fields.size()>=2,e_fail);
                        if(session->storage && !same(text_of(fields[1]),wanted))continue;
                        const auto chain=text_of(fields[0]);const auto doc=parse_chain(widen(chain)).front();
                        if(!include_expired && expired(*doc,c.now))continue;
                        items.push_back(widen(base==el_eul_lid?license_id(*doc):chain));
                    }catch(const Failure&){}
                }
            }
            else if(base==el_template || base==el_template_lid){
                for(const auto& [n,raw]:c.store.list("template:")){
                    try{
                        const auto fields=unpack(raw);need(!fields.empty(),e_fail);const auto t=text_of(fields[0]);
                        items.push_back(widen(base==el_template_lid?license_id(*parse(widen(t))):t));
                    }catch(const Failure&){}
                }
            }
            else need(base==el_revocation || base==el_revocation_lid,e_invalidarg);
            need(index<items.size(),e_no_more_data);
            if(arg(3)){writable(arg(3),4);store32(arg(3),0);}
            put_text(arg(4),arg(5),items[index]);return finish();
        }
        if(name=="DRMAcquireIssuanceLicenseTemplate"){
            const auto session=find(u32(0),{Kind::Session}).session;need(!session->storage,e_invalid_handle);const auto f=u32(1);
            need(!(f&~7U),e_invalidarg);if(f&4U)return done(0);
            need(arg(2)==0,e_invalidarg);const auto count=u32(3);need(count<=1024 && (count==0)==(arg(4)==0),e_invalidarg);
            std::set<std::string> wanted;for(std::uint32_t i=0;i<count;++i)wanted.insert(lower(narrow(nonempty(pointer(arg(4)+std::uint64_t{unit}*i)))));
            (void)nonempty(arg(5));
            auto c=context();std::map<std::string,std::string> found;
            const auto xml_file=[](std::string_view n){return n.size()>4 && same(n.substr(n.size()-4),std::string_view(".xml"));};
            const auto listing=filesystem_.list(std::string(template_directory),xml_file);
            if(listing.error && !missing(listing.error))fail(0x80070000U|(listing.error&0xFFFFU));
            for(const auto& entry:listing.entries){
                if(!xml_file(entry.name) || entry.metadata.attributes&0x10U || entry.metadata.size>(1U<<20))continue;
                const auto file=filesystem_.open(std::string(template_directory)+"/"+entry.name);if(file.error || !file.bytes)continue;
                try{
                    const auto t=decode_text(*file.bytes);if(!t)continue;
                    const auto doc=parse_chain(*t).front();if(!template_body(*doc))continue;
                    const auto id=lower(license_id(*doc));if(id.empty() || (!wanted.empty() && !wanted.contains(id)))continue;
                    found[id]=narrow(*t);
                }catch(const Failure&){}catch(const std::invalid_argument&){}
            }
            for(const auto& [id,t]:found)c.store.write("template:"+id,pack({bytes_of(t)}),true);
            if((f&2U) && wanted.empty())
                for(const auto& [n,raw]:c.store.list("template:"))if(!found.contains(n.substr(9)))(void)c.store.erase(n);
            auto d=delivery(session->callback,arg(6),msg_acquire_template);
            if(!wanted.empty() && found.size()<wanted.size())d.status=e_record_not_found;
            return deliver(d);
        }

        // ==== 發行授權的編輯 ====
        if(name=="DRMCreateIssuanceLicense"){
            const auto referral_name=text(arg(2)),referral_url=text(arg(3));
            const auto from=read_time(arg(0)),until=read_time(arg(1));need(from.has_value()==until.has_value(),e_invalidarg);
            if(from)need(*from<=*until,e_invalid_timeinfo);
            writable(arg(7),4);auto l=std::make_shared<License>();
            const auto source=text(arg(5));
            if(u32(6)){
                need(source && !source->empty(),e_invalidarg);const auto bound=find(u32(6),{Kind::Bound}).bound;
                bool allowed=false;for(const auto& r:bound->rights)if(same(r,u"OWNER") || same(r,u"VIEWRIGHTSDATA") || same(r,u"EDITRIGHTSDATA"))allowed=true;
                need(allowed,e_right_not_granted);need(!bound->key.empty(),e_incompatible);
                const auto docs=parse_chain(*source);need(body_is(*docs[0],il_type),e_invalid_license);
                auto c=context();const auto& a=authority_of(c);const auto status=verify_chain(docs,a,c.now,false);need(status==0,status);
                *l=license_of(*docs[0]);const auto id=child(child(child(bound->doc->body,"WORK"),"OBJECT"),"ID");
                need(l->meta && same(l->meta->content_id,widen(raw(id))),e_incompatible);
                l->id.clear();l->reuse_key=bound->key;l->reuse_type=bound->algorithm;
            }else if(source && !source->empty()){
                const auto doc=parse_chain(*source).front();need(template_body(*doc),e_invalid_template);
                *l=license_of(*doc);l->id.clear();l->official=false;
                if(l->meta){l->meta->content_id.clear();l->meta->content_id_type.clear();}
            }
            if((referral_name && !referral_name->empty()) || (referral_url && !referral_url->empty())){
                Point p{referral_name.value_or(u""),referral_url.value_or(u"")};(void)xml_text(p.name);(void)xml_text(p.url);l->points[2]=std::move(p);
            }
            if(from){l->from=from;l->until=until;}
            if(u32(4))l->owner=find(u32(4),{Kind::User}).user;
            Object o=make(Kind::License);o.license=l;store32(arg(7),add_handle(s,std::move(o)));return done(0);
        }
        if(name=="DRMCreateUser"){
            const auto user_name=text(arg(0)),id=text(arg(1)),type=text(arg(2));
            const auto has=[](const std::optional<std::u16string>& v){return v && !v->empty();};
            std::u16string t=type?*type:u"";
            if(t.empty()){need(!has(id),e_invalidarg);t=u"Unspecified";}
            if(same(t,u"Windows") || same(t,u"Federation")){need(has(user_name) || has(id),e_invalidarg);t=same(t,u"Windows")?u"Windows":u"Federation";}
            else if(same(t,u"Passport")){need(has(user_name),e_invalidarg);t=u"Passport";}
            else if(same(t,u"Unspecified")){need(has(user_name) && !has(id),e_invalidarg);t=u"Unspecified";}
            else if(same(t,u"Internal")){need(!has(user_name) && has(id) && (same(*id,u"Anyone") || same(*id,u"Owner")),e_invalidarg);t=u"Internal";}
            else fail(e_invalidarg);
            User u{user_name.value_or(u""),id.value_or(u""),t};
            if(same(t,u"Internal"))u.id=same(u.id,u"Anyone")?u"Anyone":u"Owner";
            (void)xml_text(u.name);(void)xml_text(u.id);
            Object o=make(Kind::User);o.user=std::make_shared<User>(std::move(u));out_handle(arg(3),std::move(o));return done(0);
        }
        if(name=="DRMCreateRight"){
            const auto right=nonempty(arg(0));need(right_name(right),e_invalidarg);
            const auto from=read_time(arg(1)),until=read_time(arg(2));need(from.has_value()==until.has_value(),e_invalidarg);
            if(from)need(*from<=*until,e_invalid_timeinfo);
            const auto count=u32(3);need(count<=256,e_invalidarg);Right r{right,from,until,{}};
            if(count){
                need(arg(4) && arg(5),e_invalidarg);
                for(std::uint32_t i=0;i<count;++i){
                    const auto k=nonempty(pointer(arg(4)+std::uint64_t{unit}*i));const auto v=required(pointer(arg(5)+std::uint64_t{unit}*i));
                    for(const auto& [ek,ev]:r.extended)need(!same(ek,k),e_invalidarg);
                    (void)xml_text(k);(void)xml_text(v);r.extended.emplace_back(k,v);
                }
            }
            Object o=make(Kind::Right);o.right=std::make_shared<Right>(std::move(r));out_handle(arg(6),std::move(o));return done(0);
        }
        if(name=="DRMAddRightWithUser"){
            auto& l=license_of_handle(u32(0));const auto right=find(u32(1),{Kind::Right}).right;const auto user=find(u32(2),{Kind::User}).user;
            for(const auto& g:l.grants)if(same_user(*g.user,*user))for(const auto& r:g.rights)if(r==right)return done(0);
            need(l.grants.size()<4096,e_outofmemory);add_grant(l,user,right);return done(0);
        }
        if(name=="DRMClearAllRights"){license_of_handle(u32(0)).grants.clear();return done(0);}
        if(name=="DRMGetUsers"){
            const auto& l=license_of_handle(u32(0));need(u32(1)<l.grants.size(),e_no_more_data);
            Object o=make(Kind::User);o.user=l.grants[u32(1)].user;out_handle(arg(2),std::move(o));return done(0);
        }
        if(name=="DRMGetUserRights"){
            const auto& l=license_of_handle(u32(0));const auto user=find(u32(1),{Kind::User}).user;
            const Grant* grant=nullptr;for(const auto& g:l.grants)if(g.user==user || same_user(*g.user,*user)){grant=&g;break;}
            need(grant && u32(2)<grant->rights.size(),e_no_more_data);
            Object o=make(Kind::Right);o.right=grant->rights[u32(2)];out_handle(arg(3),std::move(o));return done(0);
        }
        if(name=="DRMGetUserInfo"){
            const auto& u=*find(u32(0),{Kind::User}).user;
            put_text(arg(1),arg(2),u.name,true);put_text(arg(3),arg(4),u.id,true);put_text(arg(5),arg(6),u.type,true);return finish();
        }
        if(name=="DRMGetRightInfo"){
            const auto& r=*find(u32(0),{Kind::Right}).right;
            put_text(arg(1),arg(2),r.name);write_time(arg(3),r.from);write_time(arg(4),r.until);return finish();
        }
        if(name=="DRMGetRightExtendedInfo"){
            const auto& r=*find(u32(0),{Kind::Right}).right;need(u32(1)<r.extended.size(),e_no_more_data);
            put_text(arg(2),arg(3),r.extended[u32(1)].first);put_text(arg(4),arg(5),r.extended[u32(1)].second);return finish();
        }
        if(name=="DRMGetApplicationSpecificData"){
            const auto& l=license_of_handle(u32(0));need(u32(1)<l.app_data.size(),e_no_more_data);
            put_text(arg(2),arg(3),l.app_data[u32(1)].first);put_text(arg(4),arg(5),l.app_data[u32(1)].second);return finish();
        }
        if(name=="DRMSetApplicationSpecificData"){
            auto& l=license_of_handle(u32(0));const auto key=nonempty(arg(2));(void)xml_text(key);
            const auto at=std::find_if(l.app_data.begin(),l.app_data.end(),[&](const auto& p){return same(p.first,key);});
            if(u32(1)){if(at!=l.app_data.end())l.app_data.erase(at);return done(0);}
            const auto value=required(arg(3));(void)xml_text(value);
            if(at!=l.app_data.end())at->second=value;else{need(l.app_data.size()<4096,e_outofmemory);l.app_data.emplace_back(key,value);}
            return done(0);
        }
        if(name=="DRMGetIssuanceLicenseInfo"){
            const auto& l=license_of_handle(u32(0));need(u32(3)<=2,e_invalidarg);
            write_time(arg(1),l.from);write_time(arg(2),l.until);
            Point p;if(const auto f=l.points.find(u32(3));f!=l.points.end())p=f->second;
            put_text(arg(4),arg(5),p.name,true);put_text(arg(6),arg(7),p.url,true);
            if(arg(9)){writable(arg(9),4);store32(arg(9),l.official?1U:0U);}
            if(arg(8)){
                writable(arg(8),4);std::uint32_t owner=0;
                if(l.owner && !short_buffer){Object o=make(Kind::User);o.user=l.owner;owner=add_handle(s,std::move(o));}
                store32(arg(8),owner);
            }
            return finish();
        }
        if(name=="DRMGetIssuanceLicenseTemplate"){
            const auto& l=license_of_handle(u32(0));need(l.meta.has_value(),e_metadata_not_set);need(!l.grants.empty(),e_right_not_set);
            auto c=context();License copy=l;copy.official=false;
            BodyParts parts{std::string(template_type),copy.id.empty()?c.guid():copy.id,"","","",c.now};
            put_text(arg(1),arg(2),widen("<XrML version=\"1.2\">"+body_xml(copy,parts,grant_rights(copy))+"</XrML>"));return finish();
        }
        if(name=="DRMGetMetaData"){
            const auto& l=license_of_handle(u32(0));need(arg(1) && arg(3),e_invalidarg);need(l.meta.has_value(),e_metadata_not_set);const auto& m=*l.meta;
            put_text(arg(1),arg(2),m.content_id);put_text(arg(3),arg(4),m.content_id_type);put_text(arg(5),arg(6),m.sku_id,true);
            put_text(arg(7),arg(8),m.sku_id_type,true);put_text(arg(9),arg(10),m.content_type,true);put_text(arg(11),arg(12),m.content_name,true);
            return finish();
        }
        if(name=="DRMSetMetaData"){
            auto& l=license_of_handle(u32(0));Meta m;
            m.content_id=nonempty(arg(1));need(m.content_id.size()<=40,e_invalidarg);m.content_id_type=nonempty(arg(2));
            m.sku_id=text(arg(3)).value_or(u"");need(m.sku_id.size()<=40,e_invalidarg);m.sku_id_type=text(arg(4)).value_or(u"");
            need(m.sku_id.empty() || !m.sku_id_type.empty(),e_invalidarg);
            m.content_type=text(arg(5)).value_or(u"");m.content_name=text(arg(6)).value_or(u"");
            for(const auto* v:{&m.content_id,&m.content_id_type,&m.sku_id,&m.sku_id_type,&m.content_type,&m.content_name})(void)xml_text(*v);
            l.meta=std::move(m);return done(0);
        }
        if(name=="DRMGetNameAndDescription"){
            const auto& l=license_of_handle(u32(0));need(u32(1)<l.names.size(),e_no_more_data);const auto& entry=l.names[u32(1)];
            if(arg(2)){writable(arg(2),4);store32(arg(2),entry.first);}
            put_text(arg(3),arg(4),entry.second.first);put_text(arg(5),arg(6),entry.second.second,true);return finish();
        }
        if(name=="DRMSetNameAndDescription"){
            auto& l=license_of_handle(u32(0));const auto lcid=u32(2);
            const auto at=std::find_if(l.names.begin(),l.names.end(),[&](const auto& p){return p.first==lcid;});
            if(u32(1)){if(at!=l.names.end())l.names.erase(at);return done(0);}
            const auto title=nonempty(arg(3));const auto description=text(arg(4)).value_or(u"");(void)xml_text(title);(void)xml_text(description);
            if(at!=l.names.end())at->second={title,description};else{need(l.names.size()<1024,e_outofmemory);l.names.push_back({lcid,{title,description}});}
            return done(0);
        }
        if(name=="DRMGetRevocationPoint"){
            const auto& l=license_of_handle(u32(0));need(l.revocation.has_value(),e_revocation_not_set);writable(arg(7),16);const auto& r=*l.revocation;
            put_text(arg(1),arg(2),r.id);put_text(arg(3),arg(4),r.id_type);put_text(arg(5),arg(6),r.url);
            for(unsigned i=0;i<8;++i)memory.store(GuestAddress{arg(7)+2U*i},16,r.frequency[i]);
            put_text(arg(8),arg(9),r.name,true);put_text(arg(10),arg(11),r.public_key,true);return finish();
        }
        if(name=="DRMSetRevocationPoint"){
            auto& l=license_of_handle(u32(0));if(u32(1)){l.revocation.reset();return done(0);}
            Revocation r;r.id=nonempty(arg(2));r.id_type=nonempty(arg(3));r.url=nonempty(arg(4));need(arg(5)!=0,e_invalidarg);
            for(unsigned i=0;i<8;++i)r.frequency[i]=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(5)+2U*i},16));
            r.name=text(arg(6)).value_or(u"");r.public_key=text(arg(7)).value_or(u"");
            for(const auto* v:{&r.id,&r.id_type,&r.url,&r.name,&r.public_key})(void)xml_text(*v);
            l.revocation=std::move(r);return done(0);
        }
        if(name=="DRMGetUsagePolicy"){
            const auto& l=license_of_handle(u32(0));need(u32(1)<l.policies.size(),e_no_more_data);const auto& p=l.policies[u32(1)];
            if(arg(2)){writable(arg(2),4);store32(arg(2),p.type);}
            if(arg(3)){writable(arg(3),4);store32(arg(3),p.exclusion?1U:0U);}
            put_text(arg(4),arg(5),p.name,true);put_text(arg(6),arg(7),p.min_version,true);put_text(arg(8),arg(9),p.max_version,true);
            put_text(arg(10),arg(11),p.public_key,true);put_text(arg(12),arg(13),p.digest_algorithm,true);
            if(arg(14))put_bytes(arg(14),arg(15),p.digest);
            return finish();
        }
        if(name=="DRMSetUsagePolicy"){
            auto& l=license_of_handle(u32(0));Policy p;p.type=u32(1);need(p.type<=3,e_invalidarg);p.exclusion=u32(3)!=0;const bool erase=u32(2)!=0;
            if(p.type==0){
                need(p.exclusion,e_invalidarg);p.name=nonempty(arg(4));p.min_version=nonempty(arg(5));p.max_version=nonempty(arg(6));
                const auto low=version_of(p.min_version),high=version_of(p.max_version);need(low && high && *low<=*high,e_invalidarg);
            }else if(p.type==1)p.public_key=nonempty(arg(7));
            else if(p.type==2){
                need(p.exclusion,e_invalidarg);p.digest_algorithm=nonempty(arg(8));const auto n=u32(10);need(arg(9) && n && n<=1024,e_invalidarg);
                p.digest.resize(n);memory.read(GuestAddress{arg(9)},p.digest);
            }else{
                p.min_version=nonempty(arg(5));p.max_version=text(arg(6)).value_or(u"");const auto low=version_of(p.min_version);need(low.has_value(),e_invalidarg);
                if(!p.max_version.empty()){const auto high=version_of(p.max_version);need(high && *high>*low,e_invalidarg);}
            }
            for(const auto* v:{&p.name,&p.min_version,&p.max_version,&p.public_key,&p.digest_algorithm})(void)xml_text(*v);
            const auto equal=[&](const Policy& q){return q.type==p.type && same(q.name,p.name) && same(q.min_version,p.min_version) && same(q.max_version,p.max_version) &&
                q.public_key==p.public_key && same(q.digest_algorithm,p.digest_algorithm) && q.digest==p.digest;};
            if(erase){std::erase_if(l.policies,equal);return done(0);}
            if(std::none_of(l.policies.begin(),l.policies.end(),equal)){need(l.policies.size()<256,e_outofmemory);l.policies.push_back(std::move(p));}
            return done(0);
        }
        if(name=="DRMGetIntervalTime"){const auto& l=license_of_handle(u32(0));writable(arg(1),4);store32(arg(1),l.interval);return done(0);}
        if(name=="DRMSetIntervalTime"){license_of_handle(u32(0)).interval=u32(1);return done(0);}
        if(name=="DRMGetOwnerLicense"){
            const auto& l=license_of_handle(u32(0));need(!l.owner_license.empty(),e_owner_license_not_found);put_text(arg(1),arg(2),l.owner_license);return finish();
        }

        // ==== 簽署 ====
        if(name=="DRMGetSignedIssuanceLicense"){
            const auto f=u32(2);need(!(f&~0x7FU),e_invalidarg);if(f&sign_cancel)return done(0);
            const auto mode=f&(sign_online|sign_offline|sign_server);need(std::popcount(mode)==1,e_invalidarg);need(arg(7)!=0,e_invalidarg);
            const auto license=find(u32(1),{Kind::License}).license;
            if(u32(0) || mode==sign_offline)(void)env_of(u32(0));
            if(f&sign_reuse_key)need(mode==sign_offline && !(f&~(sign_offline|sign_reuse_key|sign_owner_nopersist)),e_invalidarg);
            const auto [key,algorithm]=choose_key(f,arg(3),u32(4),arg(5),*license);
            need(license->meta && !license->meta->content_id.empty(),e_metadata_not_set);
            auto c=context();const auto& a=authority_of(c);std::string signed_il;
            if(mode==sign_online){
                const auto url=text(arg(8));need(url && !url->empty(),e_invalidarg);
                if(!license->owner)license->owner=std::make_shared<User>(User{widen(c.email),{},u"Windows"});
                signed_il=build_il(c,a,*license,a.identity,a.der,key,algorithm,true,true)+a.slc;
            }else if(mode==sign_server)signed_il=build_il(c,a,*license,a.identity,a.der,key,algorithm,false,false);
            else{
                const auto docs=parse_chain(nonempty(arg(6)));need(body_is(*docs[0],clc_type) && verify_chain(docs,a,c.now,true)==0,e_invalid_clc);
                const auto clc=holder_by_key(c,"clc:",holder_key(*docs[0]).value_or(PublicKey{}));need(clc.has_value(),e_invalid_clc);
                signed_il=publish_offline(c,a,*license,*clc,key,algorithm,!(f&sign_owner_nopersist));
            }
            return deliver(delivery(arg(7),arg(9),msg_sign,s_completed,widen(signed_il)));
        }
        if(name=="DRMGetSignedIssuanceLicenseEx"){
            const auto f=u32(2);need(!(f&~(sign_offline|sign_cancel|sign_auto_key|sign_owner_nopersist|sign_reuse_key)),e_invalidarg);
            if(f&sign_cancel)return done(0);
            need((f&sign_offline)!=0 && arg(6)==0 && arg(9)!=0,e_invalidarg);(void)env_of(u32(0));
            const auto license=find(u32(1),{Kind::License}).license;const auto principal=find(u32(7),{Kind::Principal}).principal;
            const auto bound=find(u32(8),{Kind::Bound}).bound;need(body_is(*bound->doc,clc_type),e_invalid_clc);
            bool issue=false;for(const auto& r:bound->rights)if(same(r,u"ISSUE") || same(r,u"OWNER"))issue=true;
            need(issue,e_right_not_granted);
            const auto [key,algorithm]=choose_key(f,arg(3),u32(4),arg(5),*license);
            need(license->meta && !license->meta->content_id.empty(),e_metadata_not_set);
            auto c=context();const auto& a=authority_of(c);
            const auto clc=holder_by_key(c,"clc:",holder_key(*bound->doc).value_or(PublicKey{}));need(clc.has_value(),e_invalid_clc);
            need(principal->rac.name==clc->name,e_principal_failure);
            const auto signed_il=publish_offline(c,a,*license,*clc,key,algorithm,!(f&sign_owner_nopersist),&principal->rac);
            return deliver(delivery(arg(9),arg(10),msg_sign,s_completed,widen(signed_il)));
        }

        // ==== 繫結與加解密 ====
        if(name=="DRMCreateEnablingPrincipal"){
            const auto env=env_of(u32(0));const auto& lib=find(u32(1),{Kind::Library});need(lib.library->env==env && lib.library->builtin,e_incompatible);
            need(same(nonempty(arg(2)),u"UDStdPlg Enabling Principal"),e_invalidarg);writable(arg(5),4);
            std::optional<std::u16string> id_type,id;
            if(arg(3)){id_type=text(pointer(arg(3)+unit));id=text(pointer(arg(3)+2U*unit));}
            auto c=context();const auto& a=authority_of(c);const auto credential=text(arg(4));
            const auto rac=[&]{
                if(credential && !credential->empty())return rac_from(c,a,*credential);
                auto h=newest(c,a,rac_prefix(c.email));need(h.has_value(),e_principal_failure);return std::move(*h);
            }();
            const auto identity=identity_of(issued_principal(*rac.doc));
            if(id_type && id && !id->empty())
                need(same(*id_type,widen(identity.id_type)) && (same(*id,widen(identity.id)) || same(*id,widen(identity.name))),e_principal_failure);
            Object o=make(Kind::Principal);o.principal=std::make_shared<Principal>(Principal{env,rac,identity});store32(arg(5),add_handle(s,std::move(o)));
            return done(0);
        }
        if(name=="DRMCreateBoundLicense"){
            const auto env=env_of(u32(0));need(arg(1)!=0,e_invalidarg);writable(arg(3),4);if(arg(4)){writable(arg(4),4);store32(arg(4),0);}
            const auto p=arg(1);const auto at=[&](unsigned x64,unsigned x86){return p+(x86_?x86:x64);};
            need(load32(at(0,0))<=1,e_invalid_version);const auto ep=load32(at(4,4));need(load32(at(8,8))==0,e_invalidarg);
            const auto requested=nonempty(pointer(at(16,12)));const auto group=text(pointer(at(24,16)));
            const auto id_type=text(pointer(at(40,24))),id=text(pointer(at(48,28)));
            need(load32(at(56,32))==0 && pointer(at(64,36))==0,e_invalidarg);const auto credential=text(pointer(at(72,40)));
            const auto flags=load32(at(80,44));need(!(flags&~1U),e_invalidarg);const bool ignore=(flags&1U)!=0;
            const auto docs=parse_chain(nonempty(arg(2)));const auto& lic=*docs[0];
            need(body_is(lic,eul_type) || body_is(lic,clc_type),e_invalid_license);
            auto c=context();const auto& a=authority_of(c);const auto status=verify_chain(docs,a,c.now,!ignore);need(status==0,status);
            const bool clc=body_is(lic,clc_type);const auto holder=holder_key(lic);need(holder.has_value(),e_invalid_license);
            std::optional<Holder> rac;
            if(ep)rac=find(ep,{Kind::Principal}).principal->rac;
            else if(credential && !credential->empty())rac=rac_from(c,a,*credential);
            else rac=clc?newest(c,a,rac_prefix(holder_name(lic))):holder_by_key(c,"rac:",*holder);
            need(rac.has_value() && (clc?rac->name==lower(holder_name(lic)):holder_key(*rac->doc)==holder),e_bind_principal);
            if(const auto object=child(child(lic.body,"WORK"),"OBJECT")){
                const auto node=child(object,"ID");
                need(id_type && id && same(*id_type,widen(attr(node,"type").value_or(""))) && same(*id,widen(raw(node))),e_bind_work_missing);
            }else if(id && !id->empty())need(same(*id,widen(license_id(lic))),e_bind_work_missing);
            xmlNodePtr rights_group=nullptr;
            for(const auto g:children(child(lic.body,"WORK"),"RIGHTSGROUP"))
                if(!group || group->empty() || same(widen(attr(g,"name").value_or("")),*group)){rights_group=g;break;}
            need(rights_group!=nullptr,e_bind_no_rights_group);
            const auto rights=split_rights(requested);
            for(const auto& r:rights){const auto st=right_status(lic,rights_group,r,c.now,ignore);need(st==0,st);}
            Bytes key;std::string algorithm;
            if(const auto sealed=sealed_of(lic)){
                const auto k=unseal(rac->der,sealed->blob);need(k && k->size()==16,e_bind_principal);key=*k;
                const auto t=key_type(widen(sealed->algorithm));need(t.has_value(),e_key_type_unsupported);algorithm=*t;
            }
            Identity principal=identity_of(issued_principal(*rac->doc));
            Object o=make(Kind::Bound);o.bound=std::make_shared<Bound>(Bound{docs[0],env,key,algorithm,rights,principal});o.doc=docs[0];o.node=docs[0]->body;
            store32(arg(3),add_handle(s,std::move(o)));return done(0);
        }
        if(name=="DRMCreateEnablingBitsDecryptor" || name=="DRMCreateEnablingBitsEncryptor"){
            const auto bound=find(u32(0),{Kind::Bound}).bound;need(u32(2)==0 && arg(3)==0,e_invalidarg);writable(arg(4),4);
            need(!bound->key.empty(),e_crypto_unsupported);const bool encrypt=name=="DRMCreateEnablingBitsEncryptor";
            const auto has=[&](std::u16string_view r){for(const auto& b:bound->rights)if(same(b,r) || same(b,u"OWNER"))return true;return false;};
            const auto right=text(arg(1));
            if(right && !right->empty())need(has(*right),e_right_not_granted);
            if(encrypt)need(has(u"EDIT"),e_encrypt_not_permitted);
            Object o=make(Kind::Crypto);o.crypto=std::make_shared<Crypto>(Crypto{bound->key,bound->algorithm,encrypt});store32(arg(4),add_handle(s,std::move(o)));
            return done(0);
        }
        if(name=="DRMEncrypt" || name=="DRMDecrypt"){
            const auto crypto=find(u32(0),{Kind::Crypto}).crypto;need(crypto->encrypt==(name=="DRMEncrypt"),e_invalid_handle);
            const auto n=u32(2);need(arg(4)!=0 && n%16==0 && (n==0 || arg(3)),e_invalidarg);
            if(!arg(5)){store32(arg(4),n);return done(0);}
            const auto capacity=load32(arg(4));store32(arg(4),n);if(capacity<n)return done(e_insufficient);
            Bytes input(n);if(n)memory.read(GuestAddress{arg(3)},input);
            const auto output=transform(*crypto,u32(1),input);if(!output.empty())memory.write(GuestAddress{arg(5)},output);
            return done(0);
        }
        if(name=="DRMGetInfo"){
            const auto crypto=find(u32(0),{Kind::Crypto}).crypto;const auto query=lower(narrow(nonempty(arg(1))));Value v;
            if(query=="block-size")v=uint_value(crypto->algorithm=="AES_CBC4K"?4096U:16U);
            else if(query=="symmetric-key-type")v=text_value(crypto->algorithm);
            else fail(e_bad_query);
            if(arg(2)){writable(arg(2),4);store32(arg(2),v.encoding);}
            put_bytes(arg(3),arg(4),v.data);return finish();
        }

        // ==== 授權查詢 ====
        if(name=="DRMParseUnboundLicense"){
            const auto doc=parse_chain(nonempty(arg(0))).front();Object o=make(Kind::Query);o.doc=doc;o.node=doc->body;out_handle(arg(1),std::move(o));return done(0);
        }
        if(name=="DRMGetUnboundLicenseObject" || name=="DRMGetBoundLicenseObject" || name=="DRMGetUnboundLicenseObjectCount" || name=="DRMGetBoundLicenseObjectCount"){
            const bool bound=name.find("Unbound")==std::string_view::npos;const auto& q=find(u32(0),{bound?Kind::Bound:Kind::Query});
            const auto objects=query_objects(*q.doc,q.node,nonempty(arg(1)));
            if(name.ends_with("Count")){writable(arg(2),4);store32(arg(2),static_cast<std::uint32_t>(objects.size()));return done(0);}
            need(u32(2)<objects.size(),e_no_results);Object o=q;o.refs=1;o.node=objects[u32(2)];out_handle(arg(3),std::move(o));return done(0);
        }
        if(name=="DRMGetUnboundLicenseAttribute" || name=="DRMGetBoundLicenseAttribute" || name=="DRMGetUnboundLicenseAttributeCount" || name=="DRMGetBoundLicenseAttributeCount"){
            const bool bound=name.find("Unbound")==std::string_view::npos;const auto& q=find(u32(0),{bound?Kind::Bound:Kind::Query});
            const auto values=license_attributes(*q.doc,q.node,nonempty(arg(1)),bound?q.bound.get():nullptr);
            if(name.ends_with("Count")){writable(arg(2),4);store32(arg(2),static_cast<std::uint32_t>(values.size()));return done(0);}
            need(u32(2)<values.size(),e_no_results);const auto& v=values[u32(2)];
            if(arg(3)){writable(arg(3),4);store32(arg(3),v.encoding);}
            put_bytes(arg(4),arg(5),v.data);return finish();
        }
        return done(e_notimpl);
    }
    catch(const Failure& f){return done(f.code);}
    catch(const MemoryFault&){return done(e_invalidarg);}
    catch(const std::invalid_argument&){return done(e_invalidarg);}
    catch(const std::bad_alloc&){return done(e_outofmemory);}
    catch(const std::length_error&){return done(e_outofmemory);}
}

}
