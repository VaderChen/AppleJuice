#include "ansi_codepage.hpp"
#include "sspi_identity_storage.hpp"
#include "x64arm/data_protection.hpp"
#include "sandbox_certificate_roots.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/http.hpp"
#include "x64arm/tls_openssl.hpp"
#include <algorithm>
#include <chrono>
#include <array>
#include <optional>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#include <openssl/evp.h>

namespace x64arm {
// 共用 TLS 政策的對應（WinHTTP 與 Schannel 都依賴這些結果）。
static_assert(tls_protocol_range(0)->minimum==0x0303 && tls_protocol_range(0)->maximum==0x0304);
static_assert(tls_protocol_range(0x880)->minimum==0x0301 && tls_protocol_range(0x880)->maximum==0x0303 && tls_protocol_range(0x880)->disabled==tls_protocol_tls11);
static_assert(!tls_protocol_range(0x20));
static_assert(tls_certificate_problem_ignored({10},winhttp_certificate_exceptions(0x2000)) && !tls_certificate_problem_ignored({10},winhttp_certificate_exceptions(0x100)));
static_assert(tls_certificate_problem_ignored({3},schannel_certificate_exceptions(0x1000)) && !tls_certificate_problem_ignored({3},schannel_certificate_exceptions(0x800)));
static_assert(tls_certificate_problem_ignored({3,false,false},schannel_certificate_exceptions(0x800)) && tls_certificate_problem_ignored({3,true},schannel_certificate_exceptions(0x400)));
static_assert(!tls_certificate_problem_ignored({23},winhttp_certificate_exceptions(0x3380)));  // 已撤銷永不放行
namespace {
constexpr std::uint32_t invalid=0x80090301,unsupported=0x80090302,internal=0x80090304,invalid_token=0x80090308;
struct SspiBadInput {};
constexpr std::uint32_t incomplete=0x80090318,small_buffer=0x80090321,continue_needed=0x90312,context_expired=0x90317;
constexpr std::uint64_t handle_cookie=0x534348414e4e454c;
struct Buffer {std::uint64_t descriptor{},pointer{};std::uint32_t size{},type{};};
std::vector<Buffer> buffers(GuestMemory& memory,std::uint64_t address) {
    if(!address)return {};
    if(memory.load(GuestAddress{address},32)!=0)throw HostCallFault("SecBufferDesc 版本不支援");
    const bool x86=memory.execution_mode()==ExecutionMode::X86;const std::uint8_t bits=x86?32:64;const unsigned size=x86?12U:16U;
    const auto count=memory.load(GuestAddress{address+4},32),array=memory.load(GuestAddress{address+8},bits);
    if(count>64)throw HostCallFault("SecBufferDesc 數量超過上限");
    memory.check(GuestAddress{array},static_cast<std::size_t>(count*size),Access::Write);std::vector<Buffer> result;
    for(std::uint64_t i=0;i<count;++i){const auto at=array+i*size;result.push_back({at,memory.load(GuestAddress{at+8},bits),static_cast<std::uint32_t>(memory.load(GuestAddress{at},32)),static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32))});}
    return result;
}
void store_buffer(GuestMemory& memory,const Buffer& buffer,std::uint32_t type,std::uint64_t pointer,std::size_t size) {
    memory.store(GuestAddress{buffer.descriptor},32,size);memory.store(GuestAddress{buffer.descriptor+4},32,type);memory.store(GuestAddress{buffer.descriptor+8},memory.execution_mode()==ExecutionMode::X86?32:64,pointer);
}
std::vector<std::uint8_t> read_buffer(const GuestMemory& memory,const Buffer& buffer) {
    if(buffer.size>WindowsServices::output_limit)throw HostCallFault("TLS 單次資料超過 16 MiB 上限");
    std::vector<std::uint8_t> bytes(buffer.size);memory.read(GuestAddress{buffer.pointer},bytes);return bytes;
}
std::uint64_t read_handle(const GuestMemory& memory,std::uint64_t pointer) {
    const bool x86=memory.execution_mode()==ExecutionMode::X86;const std::uint8_t bits=x86?32:64;
    if(!pointer || memory.load(GuestAddress{pointer+(x86?4:8)},bits)!=(x86?static_cast<std::uint32_t>(handle_cookie):handle_cookie))return 0;return memory.load(GuestAddress{pointer},bits);
}
void write_handle(GuestMemory& memory,std::uint64_t pointer,std::uint64_t handle) {
    const bool x86=memory.execution_mode()==ExecutionMode::X86;const std::uint8_t bits=x86?32:64;
    memory.check(GuestAddress{pointer},x86?8:16,Access::Write);memory.store(GuestAddress{pointer},bits,handle);memory.store(GuestAddress{pointer+(x86?4:8)},bits,handle_cookie);
}
std::size_t record_size(std::span<const std::uint8_t> bytes) {
    if(bytes.size()<5)return 5;return 5+(static_cast<std::size_t>(bytes[3])<<8)+bytes[4];
}
}
struct NativeTlsSession {
    SSL_CTX* context{};SSL* ssl{};TlsCredentials credentials;bool closing{};
    std::vector<std::uint8_t> application_data,keying_context;
    std::string keying_label;std::uint32_t keying_size{};
    std::map<std::string,std::shared_ptr<X509_CRL>> crls;
    std::chrono::steady_clock::time_point revocation_deadline{};
    explicit NativeTlsSession(const TlsCredentials& cred):credentials(cred) {}
    ~NativeTlsSession(){SSL_free(ssl);SSL_CTX_free(context);}
    std::vector<std::uint8_t> output() {
        auto* bio=SSL_get_wbio(ssl);const auto size=BIO_ctrl_pending(bio);
        if(size>WindowsServices::output_limit)throw HostCallFault("TLS 輸出超過上限");
        std::vector<std::uint8_t> bytes(size);if(size && BIO_read(bio,bytes.data(),static_cast<int>(size))!=static_cast<int>(size))throw HostCallFault("TLS BIO 輸出不完整");return bytes;
    }
};
TlsState::TlsState(const TlsState& other):digest(other.digest),credentials(other.credentials),buffers(other.buffers),next_handle(other.next_handle),function_tables(other.function_tables) {
    if(!other.sessions.empty())throw std::invalid_argument("作用中的 TLS 連線不能複製供兩後端差分執行");
}
TlsState& TlsState::operator=(const TlsState& other) {if(this!=&other){TlsState copy(other);*this=std::move(copy);}return *this;}
namespace {
STACK_OF(X509_CRL)* lookup_crls(const X509_STORE_CTX* store,const X509_NAME* issuer) {
    auto* ssl=static_cast<SSL*>(X509_STORE_CTX_get_ex_data(store,SSL_get_ex_data_X509_STORE_CTX_idx()));
    auto* session=ssl?static_cast<NativeTlsSession*>(SSL_get_app_data(ssl)):nullptr;
    auto* certificate=X509_STORE_CTX_get_current_cert(store);
    if(!session || !certificate)return nullptr;
    auto* result=X509_STORE_CTX_get1_crls(store,issuer);
    // get1_crls 查本機 store，不會再次呼叫此 lookup callback。
    if(result && sk_X509_CRL_num(result))return result;
    if(!result)result=sk_X509_CRL_new_null();
    if(!result || (session->credentials.flags&0xc000))return result;
    auto* points=static_cast<CRL_DIST_POINTS*>(X509_get_ext_d2i(certificate,NID_crl_distribution_points,nullptr,nullptr));
    if(!points)return result;
    if(session->revocation_deadline==std::chrono::steady_clock::time_point{})session->revocation_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for(int p=0;p<sk_DIST_POINT_num(points);++p) {
        const auto* point=sk_DIST_POINT_value(points,p);if(!point->distpoint || point->distpoint->type!=0)continue;
        const auto* names=point->distpoint->name.fullname;
        for(int n=0;n<sk_GENERAL_NAME_num(names);++n) {
            const auto* name=sk_GENERAL_NAME_value(names,n);if(name->type!=GEN_URI)continue;
            const auto* uri=name->d.uniformResourceIdentifier;const auto length=ASN1_STRING_length(uri);if(length<8 || length>4096)continue;
            const std::string url(reinterpret_cast<const char*>(ASN1_STRING_get0_data(uri)),static_cast<std::size_t>(length));
            if(!url.starts_with("http://") || url.find('\0')!=url.npos)continue;
            auto found=session->crls.find(url);
            if(found==session->crls.end()) {
                if(session->crls.size()>=8 || std::chrono::steady_clock::now()>=session->revocation_deadline)continue;
                // CRL 的真實性由發行者簽章驗證；下載走與 WinHTTP 相同的宿主 HTTP 傳輸（流量計數、取消、逾時一致），
                // 限時、限大小，失敗不放寬撤銷檢查。
                // 每份 CRL 最多 2 秒，整次交握的撤銷查詢合計 10 秒。
                const auto deadline=std::min(session->revocation_deadline,std::chrono::steady_clock::now()+std::chrono::seconds(2));
                const auto remaining=static_cast<std::int32_t>(std::max<std::int64_t>(1,std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count()));
                HttpInput input;input.url=url;input.method="GET";input.max_redirects=2;input.timeouts={remaining,remaining,remaining,remaining};
                const auto response=fetch_native_http(std::move(input),deadline);
                std::shared_ptr<X509_CRL> crl;
                if(!response.error && response.status==200 && !response.body.empty() && response.body.size()<=4U*1024U*1024U) {
                    const auto* bytes=response.body.data();
                    crl.reset(d2i_X509_CRL(nullptr,&bytes,static_cast<long>(response.body.size())),X509_CRL_free);
                }
                found=session->crls.emplace(url,std::move(crl)).first;ERR_clear_error();
            }
            auto* crl=found->second.get();
            if(crl && X509_NAME_cmp(X509_CRL_get_issuer(crl),issuer)==0 && X509_CRL_up_ref(crl)) {
                if(!sk_X509_CRL_push(result,crl))X509_CRL_free(crl);
            }
        }
    }
    CRL_DIST_POINTS_free(points);return result;
}
// 驗證回呼與 WinHTTP／WinINet 的宿主傳輸共用 tls_verify_with_exceptions（同一份 OpenSSL 與 tls_policy）。
int verify_peer(int valid,X509_STORE_CTX* store) {
    if(valid)return 1;
    auto* ssl=static_cast<SSL*>(X509_STORE_CTX_get_ex_data(store,SSL_get_ex_data_X509_STORE_CTX_idx()));
    auto* session=static_cast<NativeTlsSession*>(SSL_get_app_data(ssl));
    if(!session)return 0;
    return tls_verify_with_exceptions(valid,store,schannel_certificate_exceptions(session->credentials.flags));
}
std::uint32_t tls_error(SSL* ssl,int code) {
    const auto error=SSL_get_error(ssl,code);
    if(error==SSL_ERROR_WANT_READ || error==SSL_ERROR_WANT_WRITE)return continue_needed;
    if(error==SSL_ERROR_ZERO_RETURN)return context_expired;
    switch(SSL_get_verify_result(ssl)) {
    case X509_V_OK:return 0x80090326;
    case X509_V_ERR_HOSTNAME_MISMATCH:case X509_V_ERR_IP_ADDRESS_MISMATCH:return 0x80090322;
    case X509_V_ERR_CERT_HAS_EXPIRED:case X509_V_ERR_CERT_NOT_YET_VALID:return 0x80090328;
    case X509_V_ERR_CERT_REVOKED:return 0x80090350;
    case X509_V_ERR_UNABLE_TO_GET_CRL:case X509_V_ERR_CRL_HAS_EXPIRED:case X509_V_ERR_CRL_NOT_YET_VALID:return 0x80090353;
    default:return 0x80090325;
    }
}
constexpr const char* tls_cipher_base="HIGH:!aNULL:!eNULL:!MD5:!3DES";
// SCHANNEL_CRED.palgSupportedAlgs／SetCredentialsAttributes(SECPKG_ATTR_SUPPORTED_ALGS) 的演算法限制：依 ALG_ID 類別（ALG_CLASS_DATA_ENCRYPT 0x6000、
// HASH 0x8000、KEY_EXCHANGE 0xa000、SIGNATURE 0x2000）各自比對，清單沒有列出某一類時該類不限制。逐一比對 OpenSSL 目前啟用的套件：
// TLS 1.2 以下的套件名稱交給 cipher list、TLS 1.3 交給 ciphersuites（TLS 1.3 的金鑰交換一律是 (EC)DHE，簽章由 signature_algorithms 協商）。
// 沒有對應 ALG_ID 的演算法（例如 ChaCha20）只在該類不受限制時保留。
struct TlsAlgorithmLists {std::string legacy,modern;};
// 一個套件對應的 ALG_ID：加密（CALG_AES_128 0x660e／AES_256 0x6610）、雜湊（MAC，AEAD 套件以 PRF 雜湊為準）、金鑰交換（CALG_ECDHE 0xae06、
// DH_EPHEM 0xaa02、RSA_KEYX 0xa400）、簽章（CALG_RSA_SIGN 0x2400、ECDSA 0x2203）；沒有對應者為 0／空。TLS 1.3 套件不綁定金鑰交換與簽章，列出所有可協商者。
// 限制比對（tls_algorithm_lists）與查詢（tls_supported_algorithms）共用這份對應。
struct TlsCipherAlgorithms {std::uint32_t encryption{},hash{};std::vector<std::uint32_t> exchange,signature;bool modern{};};
TlsCipherAlgorithms tls_cipher_algorithms(const SSL_CIPHER* cipher) {
    TlsCipherAlgorithms out;
    const int encryption=SSL_CIPHER_get_cipher_nid(cipher),exchange=SSL_CIPHER_get_kx_nid(cipher),signer=SSL_CIPHER_get_auth_nid(cipher);
    if(encryption==NID_aes_128_gcm || encryption==NID_aes_128_cbc || encryption==NID_aes_128_ccm)out.encryption=0x660eU;
    else if(encryption==NID_aes_256_gcm || encryption==NID_aes_256_cbc || encryption==NID_aes_256_ccm)out.encryption=0x6610U;
    int mac=SSL_CIPHER_get_digest_nid(cipher);
    if(mac==NID_undef)if(const EVP_MD* md=SSL_CIPHER_get_handshake_digest(cipher))mac=EVP_MD_type(md);
    out.hash=mac==NID_sha1?0x8004U:mac==NID_sha256?0x800cU:mac==NID_sha384?0x800dU:mac==NID_sha512?0x800eU:0U;
    out.modern=exchange==NID_kx_any;
    if(out.modern)out.exchange={0xae06U,0xaa02U};else if(exchange==NID_kx_ecdhe)out.exchange={0xae06U};else if(exchange==NID_kx_dhe)out.exchange={0xaa02U};else if(exchange==NID_kx_rsa)out.exchange={0xa400U};
    if(signer==NID_auth_any)out.signature={0x2400U,0x2203U};else if(signer==NID_auth_rsa)out.signature={0x2400U};else if(signer==NID_auth_ecdsa)out.signature={0x2203U};
    return out;
}
// 限制清單是否允許某個 ALG_ID：清單沒有列出該類別時不限制；CALG_AES（0x6611）涵蓋 AES-128／256。
bool tls_algorithm_allowed(const std::vector<std::uint32_t>& algorithms,std::uint32_t id) {
    const auto kind=id&0xe000U;
    if(std::none_of(algorithms.begin(),algorithms.end(),[&](std::uint32_t item){return (item&0xe000U)==kind;}))return true;
    const auto has=[&](std::uint32_t value){return std::find(algorithms.begin(),algorithms.end(),value)!=algorithms.end();};
    return has(id) || (kind==0x6000U && (id==0x660eU || id==0x6610U) && has(0x6611U));
}
// dwMinimum／MaximumCipherStrength 的限制值：0 為預設範圍；-1（只用或允許 NULL 加密）沒有可協商的套件可對應，不限制。
std::uint32_t tls_strength_limit(std::uint32_t bits) noexcept {return bits==UINT32_MAX?0:bits;}
TlsAlgorithmLists tls_algorithm_lists(SSL_CTX* context,const TlsCredentials& credentials) {
    TlsAlgorithmLists lists;const auto& algorithms=credentials.algorithms;
    const auto minimum=tls_strength_limit(credentials.minimum_bits),maximum=tls_strength_limit(credentials.maximum_bits);
    const auto listed=[&](std::uint32_t kind){return std::any_of(algorithms.begin(),algorithms.end(),[&](std::uint32_t id){return (id&0xe000U)==kind;});};
    // 一類的 ALG_ID：沒有對應時只有在該類不受限制時保留；有多個（TLS 1.3 的金鑰交換與簽章）時任一允許即可。
    const auto permits=[&](std::uint32_t kind,const std::vector<std::uint32_t>& ids){
        if(ids.empty())return !listed(kind);
        return std::any_of(ids.begin(),ids.end(),[&](std::uint32_t id){return tls_algorithm_allowed(algorithms,id);});};
    auto* ciphers=SSL_CTX_get_ciphers(context);
    for(int i=0;ciphers && i<sk_SSL_CIPHER_num(ciphers);++i){
        const SSL_CIPHER* cipher=sk_SSL_CIPHER_value(ciphers,i);const auto ids=tls_cipher_algorithms(cipher);
        const bool ok=permits(0x6000U,ids.encryption?std::vector<std::uint32_t>{ids.encryption}:std::vector<std::uint32_t>{}) &&
            permits(0x8000U,ids.hash?std::vector<std::uint32_t>{ids.hash}:std::vector<std::uint32_t>{}) && permits(0xa000U,ids.exchange) && permits(0x2000U,ids.signature);
        const auto strength=static_cast<std::uint32_t>(SSL_CIPHER_get_bits(cipher,nullptr));
        if(!ok || strength<minimum || (maximum && strength>maximum))continue;
        auto& target=ids.modern?lists.modern:lists.legacy;if(!target.empty())target+=':';target+=SSL_CIPHER_get_name(cipher);
    }
    return lists;
}
// 套用演算法與加密強度限制；沒有任何可用套件或與通訊協定範圍衝突時傳回 false。
bool tls_unrestricted(const TlsCredentials& credentials) noexcept {
    return credentials.algorithms.empty() && !tls_strength_limit(credentials.minimum_bits) && !tls_strength_limit(credentials.maximum_bits);
}
bool apply_tls_algorithms(SSL_CTX* context,const TlsCredentials& credentials) {
    if(tls_unrestricted(credentials))return true;
    const auto lists=tls_algorithm_lists(context,credentials);
    if(lists.legacy.empty() && lists.modern.empty())return false;
    if(SSL_CTX_set_ciphersuites(context,lists.modern.c_str())!=1)return false; // 空白清單停用 TLS 1.3
    if(lists.legacy.empty()){
        const auto maximum=SSL_CTX_get_max_proto_version(context);
        return (!maximum || maximum>=TLS1_3_VERSION) && SSL_CTX_set_min_proto_version(context,TLS1_3_VERSION)==1;
    }
    if(SSL_CTX_set_cipher_list(context,lists.legacy.c_str())!=1)return false;
    if(lists.modern.empty()){
        // 只剩 TLS 1.2 以下的套件：上限降到 TLS 1.2；呼叫端原本的上限更低時維持原樣（不可放寬通訊協定範圍）。
        if(SSL_CTX_get_min_proto_version(context)>=TLS1_3_VERSION)return false;
        const auto maximum=SSL_CTX_get_max_proto_version(context);
        return (maximum && maximum<=TLS1_2_VERSION) || SSL_CTX_set_max_proto_version(context,TLS1_2_VERSION)==1;
    }
    return true;
}
// AcquireCredentialsHandle 與 SetCredentialsAttributes 共用：演算法限制在認證的通訊協定範圍內是否還有可用套件（否則 SEC_E_ALGORITHM_MISMATCH）。
bool tls_algorithms_usable(const TlsCredentials& credentials) {
    if(tls_unrestricted(credentials))return true;
    const auto range=tls_protocol_range(credentials.protocols);if(!range)return false;
    SSL_CTX* context=SSL_CTX_new(TLS_client_method());if(!context)return false;
    const bool usable=SSL_CTX_set_min_proto_version(context,range->minimum)==1 && SSL_CTX_set_max_proto_version(context,range->maximum)==1 &&
        SSL_CTX_set_cipher_list(context,tls_cipher_base)==1 && apply_tls_algorithms(context,credentials);
    SSL_CTX_free(context);return usable;
}
// QueryCredentialsAttributes(SECPKG_ATTR_SUPPORTED_ALGS)：在認證的通訊協定範圍與演算法限制下，實際可用套件涵蓋的 ALG_ID（依出現順序、不重複）。
std::vector<std::uint32_t> tls_supported_algorithms(const TlsCredentials& credentials) {
    std::vector<std::uint32_t> ids;
    const auto range=tls_protocol_range(credentials.protocols);if(!range)return ids;
    SSL_CTX* context=SSL_CTX_new(TLS_client_method());if(!context)return ids;
    if(SSL_CTX_set_min_proto_version(context,range->minimum)==1 && SSL_CTX_set_max_proto_version(context,range->maximum)==1 &&
       SSL_CTX_set_cipher_list(context,tls_cipher_base)==1 && apply_tls_algorithms(context,credentials)){
        const auto minimum=SSL_CTX_get_min_proto_version(context),maximum=SSL_CTX_get_max_proto_version(context);
        const auto keep=[&](std::uint32_t id){if(id && tls_algorithm_allowed(credentials.algorithms,id) && std::find(ids.begin(),ids.end(),id)==ids.end())ids.push_back(id);};
        auto* ciphers=SSL_CTX_get_ciphers(context);
        for(int i=0;ciphers && i<sk_SSL_CIPHER_num(ciphers);++i){
            const auto item=tls_cipher_algorithms(sk_SSL_CIPHER_value(ciphers,i));
            if(item.modern?(maximum && maximum<TLS1_3_VERSION):(minimum>=TLS1_3_VERSION))continue; // 範圍外的版本不會協商這個套件
            keep(item.encryption);keep(item.hash);for(const auto id:item.exchange)keep(id);for(const auto id:item.signature)keep(id);
        }
    }
    SSL_CTX_free(context);return ids;
}
bool initialize_tls(NativeTlsSession& session,std::string_view hostname,ReadOnlyFiles& files) {
    session.context=SSL_CTX_new(TLS_client_method());if(!session.context)return false;
    // 版本範圍與 WinHTTP 共用 tls_protocol_range；OpenSSL 另可逐版關閉範圍內未啟用的版本。
    const auto range=tls_protocol_range(session.credentials.protocols);
    if(!range || !SSL_CTX_set_min_proto_version(session.context,range->minimum) || !SSL_CTX_set_max_proto_version(session.context,range->maximum))return false;
    std::uint64_t disabled=0;
    if(range->disabled&tls_protocol_tls11)disabled|=SSL_OP_NO_TLSv1_1;if(range->disabled&tls_protocol_tls12)disabled|=SSL_OP_NO_TLSv1_2;
    SSL_CTX_set_options(session.context,disabled|SSL_OP_NO_COMPRESSION|SSL_OP_NO_RENEGOTIATION);
    if(!SSL_CTX_set_cipher_list(session.context,tls_cipher_base) || !apply_tls_algorithms(session.context,session.credentials))return false;
    const bool verify=!(session.credentials.flags&8);
    SSL_CTX_set_verify(session.context,verify?SSL_VERIFY_PEER:SSL_VERIFY_NONE,verify_peer);
    if(verify){const auto roots=sandbox_certificate_roots(files);if(roots.error || !add_certificate_root_pem(SSL_CTX_get_cert_store(session.context),roots.pem))return false;}
    if(verify && (session.credentials.flags&0x700))X509_STORE_set_lookup_crls(SSL_CTX_get_cert_store(session.context),lookup_crls);
    session.ssl=SSL_new(session.context);if(!session.ssl)return false;
    SSL_set_app_data(session.ssl,&session);SSL_set_connect_state(session.ssl);
    auto* input=BIO_new(BIO_s_mem());auto* output=BIO_new(BIO_s_mem());
    if(!input || !output){BIO_free(input);BIO_free(output);return false;}
    BIO_set_mem_eof_return(input,-1);BIO_set_mem_eof_return(output,-1);SSL_set_bio(session.ssl,input,output);
    if(!hostname.empty()) {
        const std::string host(hostname);auto* parameters=SSL_get0_param(session.ssl);
        if(!(session.credentials.flags&4)) {
            if(X509_VERIFY_PARAM_set1_ip_asc(parameters,host.c_str())!=1 && SSL_set1_host(session.ssl,host.c_str())!=1)return false;
        }
        if(SSL_set_tlsext_host_name(session.ssl,host.c_str())!=1)return false;
    }
    if(verify && (session.credentials.flags&0x700))X509_VERIFY_PARAM_set_flags(SSL_get0_param(session.ssl),X509_V_FLAG_CRL_CHECK|((session.credentials.flags&0x600)?X509_V_FLAG_CRL_CHECK_ALL:0));
    return true;
}
}
std::span<const WindowsServiceDescriptor> tls_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"secur32.dll","QuerySecurityPackageInfoA",2},{"secur32.dll","QuerySecurityPackageInfoW",2},
        {"secur32.dll","EnumerateSecurityPackagesA",2},{"secur32.dll","EnumerateSecurityPackagesW",2},
        {"secur32.dll","AcquireCredentialsHandleW",9},{"secur32.dll","AcquireCredentialsHandleA",9},
        {"secur32.dll","FreeCredentialsHandle",1},{"secur32.dll","InitializeSecurityContextA",12,0,0,0xb8},{"secur32.dll","InitializeSecurityContextW",12,0,0,0xb8},
        {"secur32.dll","AcceptSecurityContext",9,0,0,0x18},{"secur32.dll","CompleteAuthToken",2},{"secur32.dll","DeleteSecurityContext",1},{"secur32.dll","FreeContextBuffer",1},
        {"secur32.dll","QueryContextAttributesA",3,0,0,0x2},{"secur32.dll","QueryContextAttributesW",3,0,0,0x2},
        {"secur32.dll","QueryContextAttributesExA",4,0,0,0xa},{"secur32.dll","QueryContextAttributesExW",4,0,0,0xa},
        {"secur32.dll","SetContextAttributesA",4,0,0,0xa},{"secur32.dll","SetContextAttributesW",4,0,0,0xa},
        {"secur32.dll","EncryptMessage",4},{"secur32.dll","DecryptMessage",4},{"secur32.dll","ApplyControlToken",2},
        {"secur32.dll","MakeSignature",4,0,0,0xa},{"secur32.dll","VerifySignature",4,0,0,4},{"secur32.dll","ImpersonateSecurityContext",1},{"secur32.dll","RevertSecurityContext",1},
        {"secur32.dll","QuerySecurityContextToken",2},{"secur32.dll","ExportSecurityContext",4,0,0,2},{"secur32.dll","ImportSecurityContextA",4},{"secur32.dll","ImportSecurityContextW",4},
        {"secur32.dll","AddCredentialsA",8,0,0,8},{"secur32.dll","AddCredentialsW",8,0,0,8},{"secur32.dll","AddSecurityPackageA",2},{"secur32.dll","AddSecurityPackageW",2},
        {"secur32.dll","DeleteSecurityPackageA",1},{"secur32.dll","DeleteSecurityPackageW",1},
        {"secur32.dll","InitSecurityInterfaceW",0},{"secur32.dll","InitSecurityInterfaceA",0},
        {"secur32.dll","QueryCredentialsAttributesA",3,0,0,0x2},{"secur32.dll","QueryCredentialsAttributesW",3,0,0,0x2},
        {"secur32.dll","SetCredentialsAttributesA",4,0,0,0xa},{"secur32.dll","SetCredentialsAttributesW",4,0,0,0xa},
        {"secur32.dll","ChangeAccountPasswordA",8,0,0,0x60},{"secur32.dll","ChangeAccountPasswordW",8,0,0,0x60},
        {"sspicli.dll","QueryCredentialsAttributesExA",4,0,0,0xa},{"sspicli.dll","QueryCredentialsAttributesExW",4,0,0,0xa},
        {"ntdsapi.dll","DsMakePasswordCredentialsA",4},{"ntdsapi.dll","DsMakePasswordCredentialsW",4},
        {"ntdsapi.dll","DsFreePasswordCredentials",1},
        {"secur32.dll","SspiEncodeStringsAsAuthIdentity",4},{"secur32.dll","SspiEncodeAuthIdentityAsStrings",4},{"secur32.dll","SspiFreeAuthIdentity",1},
        {"secur32.dll","SspiZeroAuthIdentity",1},{"secur32.dll","SspiLocalFree",1},{"secur32.dll","SspiMarshalAuthIdentity",3},
        {"secur32.dll","SspiUnmarshalAuthIdentity",3,0,0,0x1},{"secur32.dll","SspiPrepareForCredWrite",7},
        {"secur32.dll","SspiPrepareForCredRead",4},{"secur32.dll","SspiCompareAuthIdentities",4},{"secur32.dll","SspiCopyAuthIdentity",2},
        {"secur32.dll","SspiEncryptAuthIdentity",1},{"secur32.dll","SspiEncryptAuthIdentityEx",2,0,0,0x1},
        {"secur32.dll","SspiDecryptAuthIdentity",1},{"secur32.dll","SspiDecryptAuthIdentityEx",2,0,0,0x1},
        {"secur32.dll","SspiIsAuthIdentityEncrypted",1},{"secur32.dll","SspiValidateAuthIdentity",1},
        {"secur32.dll","SspiExcludePackage",3},{"secur32.dll","SspiGetTargetHostName",2},
        {"secur32.dll","SaslEnumerateProfilesA",2},{"secur32.dll","SaslEnumerateProfilesW",2},
        {"secur32.dll","SaslGetProfilePackageA",2},{"secur32.dll","SaslGetProfilePackageW",2},
        {"secur32.dll","SaslIdentifyPackageA",2},{"secur32.dll","SaslIdentifyPackageW",2},
        {"secur32.dll","SaslInitializeSecurityContextA",12,0,0,0xb8},{"secur32.dll","SaslInitializeSecurityContextW",12,0,0,0xb8},
        {"secur32.dll","SaslAcceptSecurityContext",9,0,0,0x18},
        {"secur32.dll","SaslSetContextOption",4,0,0,0xa},{"secur32.dll","SaslGetContextOption",5,0,0,0xa}
    };return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_tls(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;std::uint32_t result=0;auto& tls=runtime_.tls;
    const auto text=[&](unsigned i){return symbol.back()=='W'?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(i)})):ansi_to_utf8(read_ansi(memory,arg(i)));};
    const auto expiry=[&](std::uint64_t pointer){if(pointer)memory.store(GuestAddress{pointer},64,INT64_MAX);};
    const auto package_name=[](std::string value){for(auto& c:value)if(c>='A' && c<='Z')c=static_cast<char>(c+32);return value=="schannel" || value=="microsoft unified security protocol provider";};
    if(symbol=="InitSecurityInterfaceW" || symbol=="InitSecurityInterfaceA"){
        // SecurityFunctionTable（SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION_4）：各槽指向本 DLL 既有的 SSPI 入口；
        // 尚未提供的函式指向未解析匯入陷阱（呼叫時可診斷），保留欄位依官方佈局為 0。程序內傳回同一份表。
        const bool wide=symbol.back()=='W';auto& table=tls.function_tables[wide?1:0];
        if(!table){
            const std::string suffix=wide?"W":"A";
            const std::vector<std::string> names{"EnumerateSecurityPackages"+suffix,"QueryCredentialsAttributes"+suffix,"AcquireCredentialsHandle"+suffix,
                "FreeCredentialsHandle","","InitializeSecurityContext"+suffix,"AcceptSecurityContext","CompleteAuthToken","DeleteSecurityContext",
                "ApplyControlToken","QueryContextAttributes"+suffix,"ImpersonateSecurityContext","RevertSecurityContext","MakeSignature",
                "VerifySignature","FreeContextBuffer","QuerySecurityPackageInfo"+suffix,"","","ExportSecurityContext","ImportSecurityContext"+suffix,
                "AddCredentials"+suffix,"","QuerySecurityContextToken","EncryptMessage","DecryptMessage","SetContextAttributes"+suffix,
                "SetCredentialsAttributes"+suffix,"ChangeAccountPassword"+suffix};
            const unsigned unit=x86_?4U:8U;std::vector<std::uint8_t> bytes(unit+names.size()*unit);bytes[0]=4;
            for(std::size_t i=0;i<names.size();++i){
                const auto target=names[i].empty()?0:bind_import("secur32.dll",names[i],true).value;
                for(unsigned b=0;b<unit;++b)bytes[unit+i*unit+b]=static_cast<std::uint8_t>(target>>(8*b));
            }
            table=runtime_allocate(memory,bytes);
        }
        arg.return_to(state,table);return std::nullopt;
    }
    if(symbol.starts_with("Sspi") || service.family=="ntdsapi.dll"){
        // SSPI 認證身分輔助函式：不透明身分為 SEC_WINNT_AUTH_IDENTITY_W（UNICODE，結構與字串在同一 LocalAlloc 區塊），可直接交給 AcquireCredentialsHandle；
        // 輸入另接受 SEC_WINNT_AUTH_IDENTITY_EXW（Version 0x200）與 ANSI 旗標。序列化為 SEC_WINNT_AUTH_IDENTITY_EX2（Version 0x201，長度以位元組計），
        // 密碼放在型別 SEC_WINNT_AUTH_DATA_TYPE_PASSWORD 的 SEC_WINNT_AUTH_PACKED_CREDENTIALS。所有輸出以 LocalAlloc 配置，SspiFreeAuthIdentity／SspiLocalFree 以 LocalFree 釋放。
        constexpr std::uint32_t ok=0,no_memory=0x80090300,bad_parameter=0x8009035d;
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        constexpr std::array<std::uint8_t,16> password_type{0x2f,0xc3,0xbf,0x28,0xf6,0x10,0x38,0x47,0x98,0xd1,0x1a,0xc0,0x61,0xdf,0x71,0x6a};
        using sspi::Identity;
        const auto local_alloc=[&](std::size_t size)->std::uint64_t{if(size>0x100000)return 0;return nested_service(state,memory,"kernel32.dll","LocalAlloc",{0x40,static_cast<std::uint32_t>(std::max<std::size_t>(size,1))});};
        const auto local_free=[&](std::uint64_t pointer){if(pointer)(void)nested_service(state,memory,"kernel32.dll","LocalFree",{pointer});};
        // 加密範圍：SEC_WINNT_AUTH_IDENTITY_FLAGS_PROCESS_ENCRYPTED 0x10、SYSTEM_PROTECTED 0x20、USER_PROTECTED 0x40、SYSTEM_ENCRYPTED 0x80（只會有一個）。
        // 只加密密碼欄位（就地、長度不變，見 sspi_identity_cipher）；使用者與網域維持明文。
        const auto scope_of=[](std::uint32_t flags){return flags&0xf0U;};
        const auto field_text=[](const std::vector<std::uint8_t>& bytes,bool wide){
            if(!wide)return ansi_to_utf16_lossy(std::string(bytes.begin(),bytes.end()));
            std::u16string text(bytes.size()/2,u'\0');for(std::size_t i=0;i<text.size();++i)text[i]=static_cast<char16_t>(bytes[i*2]|(bytes[i*2+1]<<8));return text;};
        const auto layout_of=[&](std::uint64_t at)->std::optional<sspi::IdentityLayout>{
            try{auto layout=sspi::identity_layout(memory,at);const auto scope=scope_of(layout.flags);if(scope&(scope-1))return std::nullopt;return layout;}
            catch(const std::invalid_argument&){return std::nullopt;}};
        // 明文欄位：加密的密碼先解密（DataProtectionError 交給外層）。不認得的結構為 nullopt。
        const auto read_identity=[&](std::uint64_t at)->std::optional<Identity>{
            if(!at)return std::nullopt;const auto layout=layout_of(at);if(!layout)return std::nullopt;
            Identity identity;const bool wide=layout->width()==2;
            for(unsigned i=0;i<3;++i){
                auto bytes=sspi::identity_field(memory,*layout,i);if(!bytes)continue;
                if(i==2 && scope_of(layout->flags))sspi_identity_cipher(*bytes,scope_of(layout->flags),2,false);
                (i==0?identity.user:i==1?identity.domain:identity.password)=field_text(*bytes,wide);std::fill(bytes->begin(),bytes->end(),std::uint8_t{0});
            }
            return identity;
        };
        // 原樣複製（保留字元寬度、加密狀態與 PackageList）。
        const auto read_raw=[&](const sspi::IdentityLayout& layout){
            sspi::RawIdentity raw;raw.flags=layout.flags;for(unsigned i=0;i<3;++i)raw.fields[i]=sspi::identity_field(memory,layout,i);raw.packages=sspi::identity_packages(memory,layout);return raw;};
        const auto wipe=[](sspi::RawIdentity& raw){if(raw.fields[2])std::fill(raw.fields[2]->begin(),raw.fields[2]->end(),std::uint8_t{0});};
        const auto store_identity=[&](const Identity& identity){
            return sspi::store_identity(memory,identity,local_alloc,local_free);
        };
        const auto store_text=[&](const std::u16string& text)->std::uint64_t{const auto block=local_alloc((text.size()+1)*2);if(block)memory.write(GuestAddress{block},utf16_bytes(text));return block;};
        const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
        if (service.family=="ntdsapi.dll") {
            try {
                const auto size=[&](std::uint64_t p){return nested_service(state,memory,"kernel32.dll","LocalSize",{p});};
                return finish(sspi::directory_identity_service(arg,memory,symbol,local_alloc,local_free,size));
            } catch (const std::bad_alloc&) {return finish(8);}
              catch (const std::invalid_argument&) {return finish(87);}
        }
        try{
            if(symbol=="SspiEncodeStringsAsAuthIdentity"){
                // (pszUserName, pszDomainName, pszPackedCredentialsString, ppAuthIdentity)
                if(!arg(3))return finish(bad_parameter);if(!arg(0) && !arg(1) && !arg(2))return finish(invalid_token);
                Identity identity;const auto text_at=[&](unsigned i)->std::optional<std::u16string>{if(!arg(i))return std::nullopt;return read_utf16(memory,GuestAddress{arg(i)},4096);};
                identity.user=text_at(0);identity.domain=text_at(1);identity.password=text_at(2);
                memory.check(GuestAddress{arg(3)},unit,Access::Write);const auto block=store_identity(identity);if(!block)return finish(no_memory);
                memory.store(GuestAddress{arg(3)},bits,block);return finish(ok);
            }
            if(symbol=="SspiEncodeAuthIdentityAsStrings"){
                // (pAuthIdentity, ppszUserName, ppszDomainName, ppszPackedCredentialsString)：沒有的欄位輸出 NULL。
                const auto identity=read_identity(arg(0));if(!identity)return finish(invalid_token);
                std::vector<std::uint64_t> made;
                for(unsigned i=0;i<3;++i){if(!arg(i+1))continue;memory.check(GuestAddress{arg(i+1)},unit,Access::Write);
                    const auto& part=i==0?identity->user:i==1?identity->domain:identity->password;std::uint64_t pointer=0;
                    if(part){pointer=store_text(*part);if(!pointer){for(const auto item:made)local_free(item);return finish(no_memory);}made.push_back(pointer);}
                    memory.store(GuestAddress{arg(i+1)},bits,pointer);}
                return finish(ok);
            }
            if(symbol=="SspiFreeAuthIdentity" || symbol=="SspiLocalFree"){local_free(arg(0));return finish(0);}
            if(symbol=="SspiZeroAuthIdentity"){
                // 清除字串與結構（之後仍可交給 SspiFreeAuthIdentity）。
                if(!arg(0))return finish(0);const bool extended=memory.load(GuestAddress{arg(0)},32)==0x200U && memory.load(GuestAddress{arg(0)+4},32)==(x86_?44U:72U);
                const unsigned base=extended?8U:0U,step=x86_?8U:16U;const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+(extended?(x86_?32U:52U):(x86_?24U:44U))},32));
                for(unsigned i=0;i<3;++i){const std::uint64_t pointer=memory.load(GuestAddress{arg(0)+base+i*step},bits);const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+base+i*step+unit},32));
                    if(pointer && length<=4096)memory.write(GuestAddress{pointer},std::vector<std::uint8_t>(static_cast<std::size_t>(length)*((flags&2U)?2U:1U)));}
                memory.write(GuestAddress{arg(0)},std::vector<std::uint8_t>(extended?(x86_?44U:72U):(x86_?28U:48U)));return finish(0);
            }
            if(symbol=="SspiMarshalAuthIdentity"){
                // (AuthIdentity, AuthIdentityLength, AuthIdentityByteArray)
                const auto identity=read_identity(arg(0));if(!identity)return finish(invalid_token);if(!arg(1) || !arg(2))return finish(bad_parameter);
                std::vector<std::uint8_t> bytes(48);
                const auto put16=[&](std::size_t at,std::uint32_t v){bytes[at]=static_cast<std::uint8_t>(v);bytes[at+1]=static_cast<std::uint8_t>(v>>8);};
                const auto put32=[&](std::size_t at,std::uint32_t v){put16(at,v&0xffffU);put16(at+2,v>>16);};
                const auto append=[&](const std::vector<std::uint8_t>& part)->std::uint32_t{const auto at=static_cast<std::uint32_t>(bytes.size());bytes.insert(bytes.end(),part.begin(),part.end());return at;};
                const auto text_bytes=[](const std::u16string& text){auto out=utf16_bytes(text);out.resize(text.size()*2);return out;};
                put32(0,0x201);put16(4,48);
                if(identity->user){const auto data=text_bytes(*identity->user);put32(12,append(data));put16(16,static_cast<std::uint32_t>(data.size()));}
                if(identity->domain){const auto data=text_bytes(*identity->domain);put32(20,append(data));put16(24,static_cast<std::uint32_t>(data.size()));}
                // 加密的身分維持加密：密碼以 UTF-16 重新加密成同一範圍（可跨程序交給同登入的 SspiUnmarshalAuthIdentity 還原），Flags 保留範圍位元。
                const auto scope=scope_of(layout_of(arg(0))->flags);
                if(identity->password){
                    // SEC_WINNT_AUTH_PACKED_CREDENTIALS：cbHeaderLength、cbStructureLength、AuthData{CredType, CredData{ByteArrayOffset, ByteArrayLength}}，偏移相對於本結構。
                    auto secret=text_bytes(*identity->password);if(scope)sspi_identity_cipher(secret,scope,2,true);std::vector<std::uint8_t> packed(28);
                    packed[0]=28;packed[2]=static_cast<std::uint8_t>((28+secret.size())&0xff);packed[3]=static_cast<std::uint8_t>((28+secret.size())>>8);
                    std::copy(password_type.begin(),password_type.end(),packed.begin()+4);packed[20]=28;packed[24]=static_cast<std::uint8_t>(secret.size());packed[25]=static_cast<std::uint8_t>(secret.size()>>8);
                    packed.insert(packed.end(),secret.begin(),secret.end());put32(28,append(packed));put16(32,static_cast<std::uint32_t>(packed.size()));
                }
                put32(36,2U|scope);put32(8,static_cast<std::uint32_t>(bytes.size()));
                memory.check(GuestAddress{arg(1)},4,Access::Write);memory.check(GuestAddress{arg(2)},unit,Access::Write);
                const auto block=local_alloc(bytes.size());if(!block)return finish(no_memory);memory.write(GuestAddress{block},bytes);
                memory.store(GuestAddress{arg(1)},32,bytes.size());memory.store(GuestAddress{arg(2)},bits,block);return finish(ok);
            }
            if(symbol=="SspiUnmarshalAuthIdentity"){
                // (AuthIdentityLength, AuthIdentityByteArray, ppAuthIdentity)
                const auto length=static_cast<std::uint32_t>(arg(0));if(!arg(1) || !arg(2) || length<48 || length>0x100000)return finish(bad_parameter);
                std::vector<std::uint8_t> bytes(length);memory.read(GuestAddress{arg(1)},bytes);
                const auto get16=[&](std::size_t at)->std::uint32_t{return bytes[at]|(std::uint32_t{bytes[at+1]}<<8);};const auto get32=[&](std::size_t at){return get16(at)|(get16(at+2)<<16);};
                if(get32(0)!=0x201 || get16(4)<48 || get32(8)>length)return finish(invalid_token);
                const auto slice=[&](std::uint32_t offset,std::uint32_t size)->std::optional<std::vector<std::uint8_t>>{if(!size)return std::nullopt;if(offset>length || size>length-offset)throw SspiBadInput{};return std::vector<std::uint8_t>(bytes.begin()+offset,bytes.begin()+offset+size);};
                const auto text_of=[](const std::vector<std::uint8_t>& data){std::u16string text;for(std::size_t i=0;i+1<data.size();i+=2)text.push_back(static_cast<char16_t>(data[i]|(data[i+1]<<8)));return text;};
                Identity identity;
                try{
                    if(const auto data=slice(get32(12),get16(16)))identity.user=text_of(*data);
                    if(const auto data=slice(get32(20),get16(24)))identity.domain=text_of(*data);
                    if(const auto packed=slice(get32(28),get16(32))){
                        if(packed->size()<28 || !std::equal(password_type.begin(),password_type.end(),packed->begin()+4))return finish(unsupported);
                        const std::uint32_t offset=std::uint32_t{(*packed)[20]}|(std::uint32_t{(*packed)[21]}<<8)|(std::uint32_t{(*packed)[22]}<<16)|(std::uint32_t{(*packed)[23]}<<24);
                        const std::uint32_t size=std::uint32_t{(*packed)[24]}|(std::uint32_t{(*packed)[25]}<<8);
                        if(offset>packed->size() || size>packed->size()-offset)return finish(invalid_token);
                        identity.password=text_of(std::vector<std::uint8_t>(packed->begin()+offset,packed->begin()+offset+size));
                    }
                }catch(const SspiBadInput&){return finish(invalid_token);}
                // Flags 的加密範圍（只允許一個）套回結構：密碼位元組仍是加密內容。
                const auto scope=get32(36)&0xf0U;if(scope&(scope-1))return finish(invalid_token);
                memory.check(GuestAddress{arg(2)},unit,Access::Write);const auto block=store_identity(identity);if(!block)return finish(no_memory);
                if(scope)memory.store(GuestAddress{block+(x86_?24U:44U)},32,2U|scope);
                memory.store(GuestAddress{arg(2)},bits,block);return finish(ok);
            }
            if(symbol=="SspiIsAuthIdentityEncrypted"){
                // BOOLEAN：結構可辨識且帶加密範圍旗標；NULL 或不可讀為 FALSE。
                try{const auto layout=layout_of(arg(0));return finish(arg(0) && layout && scope_of(layout->flags)?1U:0U);}catch(const MemoryFault&){return finish(0);}
            }
            if(symbol.starts_with("SspiEncryptAuthIdentity") || symbol.starts_with("SspiDecryptAuthIdentity")){
                // SspiEncryptAuthIdentity 等同 Ex 的 SEC_WINNT_AUTH_IDENTITY_ENCRYPT_SAME_PROCESS。Options：SAME_LOGON 1（SYSTEM 帳戶為 SYSTEM_PROTECTED、
                // 其他為 USER_PROTECTED）、SAME_PROCESS 2（PROCESS_ENCRYPTED）、FOR_SYSTEM 4（SYSTEM_ENCRYPTED）。就地處理密碼並更新 Flags；
                // 已是目標範圍時不變，其他範圍先解密再改加密。解密依結構記錄的範圍，未加密時不變。
                const bool ex=symbol.ends_with("Ex"),encrypt=symbol.starts_with("SspiEncrypt");
                const auto options=ex?static_cast<std::uint32_t>(arg(0)):2U;const auto at=arg(ex?1:0);
                if(!at || (ex && options!=1U && options!=2U && options!=4U))return finish(bad_parameter);
                const auto layout=layout_of(at);if(!layout)return finish(invalid_token);
                initialize_tokens();const bool system=token_user_sid_string(effective_token_id())=="S-1-5-18";
                const auto current=scope_of(layout->flags),wanted=options==1U?(system?0x20U:0x40U):options==2U?0x10U:0x80U;
                if((encrypt && current==wanted) || (!encrypt && !current))return finish(ok);
                if(auto bytes=sspi::identity_field(memory,*layout,2);bytes && !bytes->empty()){
                    memory.check(GuestAddress{layout->pointers[2]},bytes->size(),Access::Write);
                    if(current)sspi_identity_cipher(*bytes,current,2,false);
                    if(encrypt)sspi_identity_cipher(*bytes,wanted,2,true);
                    memory.write(GuestAddress{layout->pointers[2]},*bytes);std::fill(bytes->begin(),bytes->end(),std::uint8_t{0});
                }
                memory.store(GuestAddress{layout->flags_at},32,(layout->flags&~0xf0U)|(encrypt?wanted:0U));return finish(ok);
            }
            if(symbol=="SspiValidateAuthIdentity"){
                // 結構可辨識（版本、字元格式、欄位長度 4096 以內且有指標）、Flags 只含已定義位元且最多一個加密範圍、明文字串（含 PackageList）沒有內嵌 NUL。
                if(!arg(0))return finish(bad_parameter);const auto layout=layout_of(arg(0));if(!layout)return finish(invalid_token);
                if(layout->flags&~sspi::identity_known_flags)return finish(invalid_token);
                const auto has_nul=[&](const std::vector<std::uint8_t>& bytes){for(std::size_t i=0;i+layout->width()<=bytes.size();i+=layout->width())if(!bytes[i] && (layout->width()==1 || !bytes[i+1]))return true;return false;};
                for(unsigned i=0;i<3;++i){if(i==2 && scope_of(layout->flags))continue;auto bytes=sspi::identity_field(memory,*layout,i);const bool bad=bytes && has_nul(*bytes);
                    if(bytes)std::fill(bytes->begin(),bytes->end(),std::uint8_t{0});if(bad)return finish(invalid_token);}
                if(const auto packages=sspi::identity_packages(memory,*layout);packages && has_nul(*packages))return finish(invalid_token);
                return finish(ok);
            }
            if(symbol=="SspiCopyAuthIdentity"){
                // (AuthData, AuthDataCopy)：同一格式的獨立 LocalAlloc 副本（加密狀態與 PackageList 一併保留），以 SspiFreeAuthIdentity 釋放。
                if(!arg(0) || !arg(1))return finish(bad_parameter);const auto layout=layout_of(arg(0));if(!layout)return finish(invalid_token);
                memory.check(GuestAddress{arg(1)},unit,Access::Write);auto raw=read_raw(*layout);
                const auto block=sspi::store_raw_identity(memory,raw,local_alloc,local_free);wipe(raw);if(!block)return finish(no_memory);
                memory.store(GuestAddress{arg(1)},bits,block);return finish(ok);
            }
            if(symbol=="SspiCompareAuthIdentities"){
                // (AuthIdentity1, AuthIdentity2, SameSuppliedUser, SameSuppliedIdentity)：使用者與網域不分大小寫相同為同一使用者，密碼也相同為同一身分
                // （加密的密碼先解密）。兩者皆 NULL（預設認證）視為相同，只有一個 NULL 視為不同。輸出指標可為 NULL。
                std::optional<Identity> first,second;
                if(arg(0) && !(first=read_identity(arg(0))))return finish(invalid_token);
                if(arg(1) && !(second=read_identity(arg(1))))return finish(invalid_token);
                const auto fold=[](const std::optional<std::u16string>& text){auto out=text.value_or(u"");for(auto& c:out)c=unicode_case_unit(c,true);return out;};
                bool same_user=!first && !second,same_identity=same_user;
                if(first && second){same_user=fold(first->user)==fold(second->user) && fold(first->domain)==fold(second->domain);same_identity=same_user && first->password.value_or(u"")==second->password.value_or(u"");}
                for(auto& item:{std::ref(first),std::ref(second)})if(item.get() && item.get()->password)std::fill(item.get()->password->begin(),item.get()->password->end(),u'\0');
                if(arg(2)){memory.check(GuestAddress{arg(2)},1,Access::Write);memory.store(GuestAddress{arg(2)},8,same_user?1U:0U);}
                if(arg(3)){memory.check(GuestAddress{arg(3)},1,Access::Write);memory.store(GuestAddress{arg(3)},8,same_identity?1U:0U);}
                return finish(ok);
            }
            if(symbol=="SspiExcludePackage"){
                // (AuthIdentity, pszPackageName, ppNewAuthIdentity)：輸出 SEC_WINNT_AUTH_IDENTITY_EXW／EXA 副本，PackageList（逗號分隔）去掉同名項目後加上「!套件」。
                if(!arg(0) || !arg(1) || !arg(2))return finish(bad_parameter);const auto layout=layout_of(arg(0));if(!layout)return finish(invalid_token);
                const auto package=read_utf16(memory,GuestAddress{arg(1)},256);if(package.empty() || package.find_first_of(u",!")!=std::u16string::npos)return finish(bad_parameter);
                memory.check(GuestAddress{arg(2)},unit,Access::Write);auto raw=read_raw(*layout);const bool wide=layout->width()==2;
                const auto fold=[](std::u16string_view text){std::u16string out;for(auto c:text)if(c!=u' ' && c!=u'\t')out.push_back(unicode_case_unit(c,true));return out;};
                const auto list=raw.packages?field_text(*raw.packages,wide):std::u16string{};std::u16string merged;
                for(std::size_t begin=0;begin<=list.size();){
                    const auto end=std::min(list.find(u',',begin),list.size());const auto item=std::u16string_view(list).substr(begin,end-begin);begin=end+1;
                    const auto folded=fold(item);if(folded.empty() || (folded[0]==u'!'?folded.substr(1):folded)==fold(package))continue;
                    if(!merged.empty())merged+=u",";merged+=item;
                }
                if(!merged.empty())merged+=u",";merged+=u"!"+package;if(merged.size()>4096){wipe(raw);return finish(bad_parameter);}
                if(wide)raw.packages=sspi::identity_text_bytes(merged);else{const auto narrow=utf16_to_ansi(merged);raw.packages=std::vector<std::uint8_t>(narrow.begin(),narrow.end());}
                const auto block=sspi::store_raw_identity(memory,raw,local_alloc,local_free);wipe(raw);if(!block)return finish(no_memory);
                memory.store(GuestAddress{arg(2)},bits,block);return finish(ok);
            }
            if(symbol=="SspiGetTargetHostName"){
                // (pszTargetName, pszHostName)：SPN「服務類別/主機[:連接埠][/服務名稱]」取主機；沒有「/」時整個字串即主機。去掉連接埠，
                // IPv6 位址以「[ ]」包住時取括號內。結果以 LocalAlloc 配置（SspiLocalFree 釋放）。
                if(!arg(0) || !arg(1))return finish(bad_parameter);
                const auto target=read_utf16(memory,GuestAddress{arg(0)},1024);auto host=target;
                if(const auto slash=target.find(u'/');slash!=std::u16string::npos){host=target.substr(slash+1);if(const auto next=host.find(u'/');next!=std::u16string::npos)host.resize(next);}
                if(!host.empty() && host[0]==u'['){const auto close=host.find(u']');if(close==std::u16string::npos)return finish(bad_parameter);host=host.substr(1,close-1);}
                else if(const auto colon=host.find(u':');colon!=std::u16string::npos && host.find(u':',colon+1)==std::u16string::npos)host.resize(colon);
                if(host.empty())return finish(bad_parameter);
                memory.check(GuestAddress{arg(1)},unit,Access::Write);const auto block=store_text(host);if(!block)return finish(no_memory);
                memory.store(GuestAddress{arg(1)},bits,block);return finish(ok);
            }
            if(symbol=="SspiPrepareForCredRead"){
                // (AuthIdentity, pszTargetName, pCredmanCredentialType, ppszCredmanTargetName)：與 SspiPrepareForCredWrite 相同的對應——CRED_TYPE_DOMAIN_PASSWORD，
                // 目標名稱為 pszTargetName，沒有時用「網域\使用者」。結果以 LocalAlloc 配置（SspiLocalFree 釋放）。
                const auto layout=arg(0)?layout_of(arg(0)):std::optional<sspi::IdentityLayout>{};if(!layout)return finish(invalid_token);
                if(!arg(2) || !arg(3))return finish(bad_parameter);
                const auto user_bytes=sspi::identity_field(memory,*layout,0),domain_bytes=sspi::identity_field(memory,*layout,1);const bool wide=layout->width()==2;
                const auto domain=domain_bytes?field_text(*domain_bytes,wide):std::u16string{};
                const auto user=(domain.empty()?std::u16string{}:domain+u"\\")+(user_bytes?field_text(*user_bytes,wide):std::u16string{});
                const auto target=arg(1)?read_utf16(memory,GuestAddress{arg(1)},4096):user;if(target.empty())return finish(bad_parameter);
                memory.check(GuestAddress{arg(2)},4,Access::Write);memory.check(GuestAddress{arg(3)},unit,Access::Write);
                const auto block=store_text(target);if(!block)return finish(no_memory);
                memory.store(GuestAddress{arg(2)},32,2);memory.store(GuestAddress{arg(3)},bits,block);return finish(ok);
            }
            if(symbol=="SspiPrepareForCredWrite"){
                // (AuthIdentity, pszTargetName, pCredmanCredentialType, ppszCredmanTargetName, ppszCredmanUserName, ppCredentialBlob, pCredentialBlobSize)：
                // CRED_TYPE_DOMAIN_PASSWORD；使用者為「網域\使用者」；沒有目標名稱時用使用者名稱；blob 為密碼的 UTF-16（不含 NUL）。
                const auto identity=read_identity(arg(0));if(!identity)return finish(invalid_token);
                for(unsigned i=2;i<7;++i)if(!arg(i))return finish(bad_parameter);
                const auto user=(identity->domain && !identity->domain->empty()?*identity->domain+u"\\":std::u16string{})+identity->user.value_or(u"");
                const auto target=arg(1)?read_utf16(memory,GuestAddress{arg(1)},4096):user;
                auto secret=utf16_bytes(identity->password.value_or(u""));secret.resize(identity->password.value_or(u"").size()*2);
                for(unsigned i=2;i<7;++i)memory.check(GuestAddress{arg(i)},i==2 || i==6?4U:unit,Access::Write);
                const auto target_block=store_text(target),user_block=store_text(user),blob=local_alloc(secret.size());
                if(!target_block || !user_block || !blob){local_free(target_block);local_free(user_block);local_free(blob);return finish(no_memory);}
                if(!secret.empty())memory.write(GuestAddress{blob},secret);
                memory.store(GuestAddress{arg(2)},32,2);memory.store(GuestAddress{arg(3)},bits,target_block);memory.store(GuestAddress{arg(4)},bits,user_block);
                memory.store(GuestAddress{arg(5)},bits,blob);memory.store(GuestAddress{arg(6)},32,secret.size());return finish(ok);
            }
        }catch(const MemoryFault&){return finish(bad_parameter);}catch(const SspiBadInput&){return finish(bad_parameter);}
         catch(const std::invalid_argument&){return finish(bad_parameter);}
         catch(const DataProtectionError& error){return finish(error.code==50?unsupported:error.code==8?no_memory:symbol.starts_with("SspiEncrypt")?0x80090329U:0x80090330U);}
    }
    // SASL 設定檔只有 WDigest 的 DIGEST-MD5：設定檔查詢、套件辨識、SASL 握手與內容選項都由 Digest 處理。
    if(symbol.starts_with("Sasl"))return invoke_digest(state,memory,service);
    if(symbol=="MakeSignature" || symbol=="VerifySignature" || symbol=="ImpersonateSecurityContext" || symbol=="RevertSecurityContext" || symbol=="QuerySecurityContextToken" ||
       symbol=="ExportSecurityContext" || symbol.starts_with("ImportSecurityContext") || symbol.starts_with("AddCredentials") || symbol.starts_with("AddSecurityPackage") ||
       symbol.starts_with("DeleteSecurityPackage")){
        const auto finish=[&](std::uint32_t code){arg.return_to(state,code);return std::optional<std::uint32_t>{};};
        const unsigned unit=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(unit*8);
        try{
            if(symbol.starts_with("AddSecurityPackage")){
                // (pszPackageName, pOptions)：已內建的套件回 SEC_E_OK；沙盒不載入其他 SSP DLL（SEC_E_SECPKG_NOT_FOUND）。
                if(!arg(0))return finish(0x8009035d);auto package=text(0);for(auto& c:package)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
                return finish(package_name(package) || package=="wdigest" || package=="digest"?0U:0x80090305U);
            }
            // DeleteSecurityPackage 在 Windows 上即為不支援；AddCredentials 與安全內容的匯入沒有任何內建套件提供。
            if(symbol.starts_with("DeleteSecurityPackage") || symbol.starts_with("AddCredentials"))return finish(unsupported);
            if(symbol.starts_with("ImportSecurityContext")){
                // (pszPackage, pPackedContext, Token, phContext)
                if(!arg(1) || !arg(3))return finish(0x8009035d);memory.check(GuestAddress{arg(3)},2*unit,Access::Write);return finish(unsupported);
            }
            // 其餘第一個參數是 PCtxtHandle：必須是存活的 Schannel 或 Digest 安全內容。
            if(!arg(0))return finish(invalid);
            const bool digest=memory.load(GuestAddress{arg(0)+unit},width)==(x86_?static_cast<std::uint32_t>(sspi_digest::cookie):sspi_digest::cookie);
            if(!digest && !tls.sessions.contains(read_handle(memory,arg(0))))return finish(invalid);
            if(symbol=="QuerySecurityContextToken"){if(!arg(1))return finish(0x8009035d);memory.check(GuestAddress{arg(1)},unit,Access::Write);memory.store(GuestAddress{arg(1)},width,0);}
            if(symbol=="ExportSecurityContext"){if(!arg(2))return finish(0x8009035d);memory.check(GuestAddress{arg(2)},2*unit,Access::Write);if(arg(3)){memory.check(GuestAddress{arg(3)},unit,Access::Write);memory.store(GuestAddress{arg(3)},width,0);}}
            // 模擬用戶端需要伺服端內容對應到 Windows 帳戶；兩個內建套件都沒有帳戶對應（SEC_E_NO_IMPERSONATION）。
            if(symbol=="ImpersonateSecurityContext" || symbol=="RevertSecurityContext" || symbol=="QuerySecurityContextToken")return finish(0x8009030b);
            // Schannel 不提供 MakeSignature／VerifySignature 與內容匯出；Digest 的訊息簽章（qop=auth-int）尚未實作。
            return finish(unsupported);
        }catch(const MemoryFault&){return finish(invalid);}
    }
    if(symbol.starts_with("ChangeAccountPassword")){
        // (pszPackageName, pszDomainName, pszAccountName, pszOldPassword, pszNewPassword, bImpersonating, dwReserved, pOutput)：只有 Kerberos、
        // Negotiate 與 NTLM 支援。沙箱是工作群組電腦 X64ARM，沒有 KDC 與網域控制站：Kerberos 與其他網域為 SEC_E_NO_AUTHENTICATING_AUTHORITY。
        // 本機帳號（網域為空、"." 或電腦名稱）共用 NetUserChangePassword 的帳號規則：以宿主認證後端核對舊密碼（錯誤或帳號不存在為
        // SEC_E_LOGON_DENIED），虛擬帳號的認證屬於宿主帳號、不能由客體變更（E_ACCESSDENIED）。pOutput 須只有一個 SECBUFFER_CHANGE_PASS_RESPONSE（15），
        // 成功時其 pvBuffer 收 DOMAIN_PASSWORD_INFORMATION（與 NetUserModalsGet level 0 相同的原則；呼叫端未提供緩衝區時配置，以 FreeContextBuffer 釋放）。
        const bool wide=symbol.back()=='W';const unsigned unit=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(unit*8);
        const auto finish=[&](std::uint32_t status){arg.return_to(state,status);return std::optional<std::uint32_t>{};};
        const auto read=[&](unsigned i){return wide?read_utf16(memory,GuestAddress{arg(i)},1024):ansi_to_utf16_lossy(read_ansi(memory,arg(i),2048));};
        std::uint64_t copies=0;std::size_t copies_size=0; // A 版轉成 UTF-16 的帳號與密碼暫存，用完清除再釋放。
        const auto release=[&]{if(!copies)return;std::vector<std::uint8_t> wipe(copies_size);try{memory.write(GuestAddress{copies},wipe);}catch(const MemoryFault&){}
            (void)free_heap(memory,copies,state);copies=0;};
        try{
            if(!arg(0) || !arg(2) || !arg(3) || !arg(4) || !arg(7) || static_cast<std::uint32_t>(arg(6)))return finish(0x8009035d); // SEC_E_INVALID_PARAMETER
            auto package=read(0);for(auto& c:package)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
            if(package!=u"kerberos" && package!=u"negotiate" && package!=u"ntlm")return finish(0x80090305); // SEC_E_SECPKG_NOT_FOUND
            const auto output=arg(7);memory.check(GuestAddress{output},unit==4?12U:16U,Access::Read);
            if(memory.load(GuestAddress{output},32)!=0 || memory.load(GuestAddress{output+4},32)!=1)return finish(0x80090308); // SECBUFFER_VERSION、一個緩衝區
            const auto buffer=memory.load(GuestAddress{output+8},width);memory.check(GuestAddress{buffer},unit==4?12U:16U,Access::Write);
            if((memory.load(GuestAddress{buffer+4},32)&0x0fffffffU)!=15)return finish(0x80090308); // SECBUFFER_CHANGE_PASS_RESPONSE
            auto domain=arg(1)?read(1):std::u16string{};for(auto& c:domain)if(c>=u'a' && c<=u'z')c=static_cast<char16_t>(c-32);
            if(package==u"kerberos" || !(domain.empty() || domain==u"." || domain==u"X64ARM"))return finish(0x80090311); // SEC_E_NO_AUTHENTICATING_AUTHORITY
            std::array<std::uint64_t,3> strings{arg(2),arg(3),arg(4)};
            if(!wide){
                // 帳號與兩個密碼：每段的 ANSI 原文與 UTF-16 轉換結果用完即清除（含容量），直接寫進客體暫存，不經過其他中間緩衝區。
                std::array<std::u16string,3> parts;
                struct WipeParts {std::array<std::u16string,3>& items;~WipeParts(){for(auto& item:items)OPENSSL_cleanse(item.data(),item.capacity()*sizeof(char16_t));}} wipe_parts{parts};
                std::size_t total=0;
                for(unsigned i=0;i<3;++i){
                    std::string raw=read_ansi(memory,arg(i+2),2048);
                    parts[i]=ansi_to_utf16_lossy(raw);OPENSSL_cleanse(raw.data(),raw.capacity());total+=(parts[i].size()+1)*2;
                }
                copies=allocate_heap(memory,total);if(!copies)return finish(0x80090300);copies_size=total;
                std::uint64_t at=copies;
                for(unsigned i=0;i<3;++i){
                    memory.write(GuestAddress{at},std::span(reinterpret_cast<const std::uint8_t*>(parts[i].data()),parts[i].size()*2));
                    memory.store(GuestAddress{at+parts[i].size()*2},16,0);strings[i]=at;at+=(parts[i].size()+1)*2;
                }
            }
            const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"netapi32.dll","NetUserChangePassword",{0,strings[0],strings[1],strings[2]}));
            std::uint32_t outcome=status==0?0U:status==5?0x80070005U:0x8009030cU; // ERROR_ACCESS_DENIED；ERROR_INVALID_PASSWORD／NERR_UserNotFound
            if(!outcome){
                // DOMAIN_PASSWORD_INFORMATION：最短長度 0、歷程 0、無屬性、最長使用期限「永不」（0x8000000000000000）、最短使用期限 0。
                std::array<std::uint8_t,24> info{};info[15]=0x80;
                auto target=memory.load(GuestAddress{buffer+8},width); // SecBuffer{cbBuffer, BufferType, pvBuffer}
                if(target && memory.load(GuestAddress{buffer},32)>=info.size())memory.write(GuestAddress{target},info);
                else if(!target){target=allocate_heap(memory,info.size());if(!target)outcome=0x80090300;
                    else{memory.write(GuestAddress{target},info);tls.buffers.insert(target);memory.store(GuestAddress{buffer},32,info.size());memory.store(GuestAddress{buffer+8},width,target);}}
                else outcome=small_buffer;
            }
            release();return finish(outcome);
        }catch(const MemoryFault&){release();return finish(0x8009035d);}
        catch(const HostCallFault&){release();return finish(0x8009035d);}
        catch(const std::invalid_argument&){release();return finish(0x8009035d);} // W 版名稱超過讀取上限
    }
    if(symbol=="CompleteAuthToken" || symbol.starts_with("QuerySecurityPackageInfo") || symbol.starts_with("EnumerateSecurityPackages"))return invoke_digest(state,memory,service);
    if(symbol.starts_with("AcquireCredentialsHandle")){
        try{auto package=text(1);for(auto& c:package)if(c>='A' && c<='Z')c=static_cast<char>(c+32);if(package=="wdigest" || package=="digest")return invoke_digest(state,memory,service);}catch(const MemoryFault&){arg.return_to(state,0x8009035d);return {};}
    }else if(symbol!="FreeContextBuffer"){
        const unsigned index=symbol.starts_with("InitializeSecurityContext") || symbol=="AcceptSecurityContext"?1U:0U;
        const auto digest_handle=[&](std::uint64_t at){try{return at && memory.load(GuestAddress{at+(x86_?4U:8U)},x86_?32:64)==(x86_?static_cast<std::uint32_t>(sspi_digest::cookie):sspi_digest::cookie);}catch(const MemoryFault&){return false;}};
        if(digest_handle(arg(index)) || ((symbol.starts_with("InitializeSecurityContext") || symbol=="AcceptSecurityContext") && digest_handle(arg(0))))return invoke_digest(state,memory,service);
    }
    if(!runtime_.network.external_io && symbol!="FreeContextBuffer")throw HostCallFault("compare 不建立無法重播的 TLS 狀態");
    if(symbol.starts_with("AcquireCredentialsHandle")) {
        const auto package=text(1);TlsCredentials credentials;
        if(!package_name(package))result=0x80090305;
        else if(arg(0) || static_cast<std::uint32_t>(arg(2))!=2 || arg(3) || arg(5) || arg(6))result=unsupported;
        else {
            if(arg(4)) {
                memory.check(GuestAddress{arg(4)},x86_?56:80,Access::Read);
                if(memory.load(GuestAddress{arg(4)},32)!=4 || memory.load(GuestAddress{arg(4)+4},32) || memory.load(GuestAddress{arg(4)+(x86_?12:16)},x86_?32:64) || memory.load(GuestAddress{arg(4)+(x86_?16:24)},32) || memory.load(GuestAddress{arg(4)+(x86_?52:76)},32))result=unsupported;
                // palgSupportedAlgs（cSupportedAlgs 個 ALG_ID）：與 SetCredentialsAttributes(SECPKG_ATTR_SUPPORTED_ALGS) 相同的演算法限制。
                if(const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+(x86_?24:40)},32));count && !result){
                    const auto list=memory.load(GuestAddress{arg(4)+(x86_?28:48)},x86_?32:64);
                    if(count>256 || !list)result=0x8009035d;
                    else{memory.check(GuestAddress{list},count*4,Access::Read);for(std::uint32_t i=0;i<count;++i)credentials.algorithms.push_back(static_cast<std::uint32_t>(memory.load(GuestAddress{list+i*4},32)));}
                }
                credentials.protocols=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+(x86_?32:56)},32));credentials.minimum_bits=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+(x86_?36:60)},32));credentials.maximum_bits=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+(x86_?40:64)},32));credentials.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+(x86_?48:72)},32));
                if((credentials.protocols&~0x2a80U) || (credentials.flags&~0x405ffeU) || ((credentials.flags&0x28)==0x28))result=unsupported;
            }
            if(!result && !tls_algorithms_usable(credentials))result=0x80090331; // SEC_E_ALGORITHM_MISMATCH
            if(!result){if(tls.credentials.size()>=1024)result=0x80090300;else {const auto handle=tls.next_handle++;write_handle(memory,arg(7),handle);expiry(arg(8));tls.credentials.emplace(handle,credentials);}}
        }
    } else if(symbol=="FreeCredentialsHandle") {if(!tls.credentials.erase(read_handle(memory,arg(0))))result=invalid;}
    else if(symbol.starts_with("QueryCredentialsAttributes")) {
        // Schannel 認證：SECPKG_ATTR_SUPPORTED_ALGS（86，ALG_ID 陣列以 FreeContextBuffer 釋放）、SECPKG_ATTR_CIPHER_STRENGTHS（87）、SECPKG_ATTR_SUPPORTED_PROTOCOLS（88）；
        // 值來自 AcquireCredentialsHandle 的 SCHANNEL_CRED（未指定時為 OpenSSL 用戶端預設：TLS 1.2／1.3、128～256 位元）。Schannel 沒有認證名稱屬性。
        const auto found=tls.credentials.find(read_handle(memory,arg(0)));const auto attribute=static_cast<std::uint32_t>(arg(1));
        const unsigned required=attribute==86?(x86_?8U:16U):attribute==87?8U:attribute==88?4U:0U;
        if(found==tls.credentials.end())result=invalid;
        else if(!arg(2))result=0x8009035d;
        else if(symbol.starts_with("QueryCredentialsAttributesEx") && arg(3)<required)result=small_buffer;
        else if(attribute==87){memory.check(GuestAddress{arg(2)},8,Access::Write);memory.store(GuestAddress{arg(2)},32,found->second.minimum_bits?found->second.minimum_bits:128U);memory.store(GuestAddress{arg(2)+4},32,found->second.maximum_bits?found->second.maximum_bits:256U);}
        else if(attribute==88){memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,found->second.protocols?found->second.protocols:0x2800U);}
        else if(attribute==86){
            // 與連線實際套用的限制共用同一份套件對應：認證的通訊協定範圍與演算法限制下，可用套件涵蓋的 ALG_ID。
            const auto algorithms=tls_supported_algorithms(found->second);
            const unsigned unit=x86_?4U:8U;memory.check(GuestAddress{arg(2)},unit*2,Access::Write);
            const auto block=allocate_heap(memory,std::max<std::size_t>(algorithms.size(),1)*4);if(!block)result=0x80090300;
            else{for(std::size_t i=0;i<algorithms.size();++i)memory.store(GuestAddress{block+i*4},32,algorithms[i]);tls.buffers.insert(block);
                memory.store(GuestAddress{arg(2)},32,algorithms.size());memory.store(GuestAddress{arg(2)+unit},static_cast<std::uint8_t>(unit*8),block);}
        }else result=unsupported;
    }
    else if(symbol.starts_with("SetCredentialsAttributes")) {
        // (phCredential, ulAttribute, pBuffer, cbBuffer)：Schannel 認證可設定 SECPKG_ATTR_SUPPORTED_ALGS（86，SecPkgCred_SupportedAlgs）、
        // CIPHER_STRENGTHS（87，SecPkgCred_CipherStrengths）與 SUPPORTED_PROTOCOLS（88，SecPkgCred_SupportedProtocols），規則與 SCHANNEL_CRED 的
        // palgSupportedAlgs、dwMinimum／MaximumCipherStrength、grbitEnabledProtocols 相同，套用到之後由此認證建立的連線。
        // SECPKG_CRED_ATTR_NAMES（1）與 Kerberos 的 KDC_PROXY_SETTINGS（3）不是這裡 Schannel 的屬性（與 QueryCredentialsAttributes 一致）。
        const auto found=tls.credentials.find(read_handle(memory,arg(0)));const auto attribute=static_cast<std::uint32_t>(arg(1));const auto size=static_cast<std::uint32_t>(arg(3));
        const unsigned unit=x86_?4U:8U,required=attribute==86?unit*2:attribute==87?8U:attribute==88?4U:0U;
        if(found==tls.credentials.end())result=invalid;
        else if(!required)result=unsupported;
        else if(!arg(2) || size<required)result=0x8009035d;
        else {
            memory.check(GuestAddress{arg(2)},required,Access::Read);auto updated=found->second;
            if(attribute==86){
                const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));const auto list=memory.load(GuestAddress{arg(2)+unit},static_cast<std::uint8_t>(unit*8));
                if(count>256 || (count && !list))result=0x8009035d;
                else{updated.algorithms.clear();if(count)memory.check(GuestAddress{list},count*4,Access::Read);
                    for(std::uint32_t i=0;i<count;++i)updated.algorithms.push_back(static_cast<std::uint32_t>(memory.load(GuestAddress{list+i*4},32)));}
            }else if(attribute==87){
                updated.minimum_bits=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));updated.maximum_bits=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)+4},32));
            }else{
                updated.protocols=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));if(updated.protocols&~0x2a80U)result=unsupported;
            }
            if(!result && !tls_protocol_range(updated.protocols))result=unsupported;
            if(!result && !tls_algorithms_usable(updated))result=0x80090331; // SEC_E_ALGORITHM_MISMATCH
            if(!result)found->second=std::move(updated);
        }
    }
    else if(symbol=="FreeContextBuffer") {if(arg(0) && (!tls.buffers.erase(arg(0)) || !free_heap(memory,arg(0),state)))result=invalid;}
    else if(symbol=="AcceptSecurityContext")result=unsupported;
    else if(symbol.starts_with("InitializeSecurityContext")) {
        const auto flags_value=static_cast<std::uint32_t>(arg(3));const auto input=buffers(memory,arg(6)),output=buffers(memory,arg(9));
        auto handle=read_handle(memory,arg(1));auto found=tls.sessions.find(handle);
        if(static_cast<std::uint32_t>(arg(4)) || static_cast<std::uint32_t>(arg(7)) || (flags_value&~0x1c19cU))result=unsupported;
        else if(output.empty())result=invalid_token;
        else {
            if(!arg(1)) {
                const auto cred=tls.credentials.find(read_handle(memory,arg(0)));
                if(cred==tls.credentials.end())result=invalid;
                else if(tls.sessions.size()>=1024)result=0x80090300;
                else {
                    auto session=std::make_shared<NativeTlsSession>(cred->second);
                    if(!initialize_tls(*session,arg(2)?text(2):"",filesystem_))result=internal;
                    else {handle=tls.next_handle++;found=tls.sessions.emplace(handle,std::move(session)).first;}
                }
            } else if(found==tls.sessions.end())result=invalid;
            if(!result) {
                auto& session=*found->second;auto* ssl=session.ssl;std::vector<std::uint8_t> token;std::size_t consumed=0;
                const auto incoming=std::find_if(input.begin(),input.end(),[](const auto& b){return b.type==2;});
                if(incoming!=input.end())token=read_buffer(memory,*incoming);
                if(session.closing){const auto status=SSL_shutdown(ssl);result=status<0?tls_error(ssl,status):0;}
                else {
                    result=continue_needed;
                    if(token.empty()){const auto status=SSL_do_handshake(ssl);result=status==1?0:tls_error(ssl,status);}
                    while(consumed<token.size() && result==continue_needed) {
                        const auto part=std::span<const std::uint8_t>(token).subspan(consumed);const auto size=record_size(part);
                        if(size>18437){result=invalid_token;break;}
                        if(part.size()<size){if(!consumed)result=incomplete;break;}
                        if(BIO_write(SSL_get_rbio(ssl),part.data(),static_cast<int>(size))!=static_cast<int>(size)){result=internal;break;}
                        consumed+=size;ERR_clear_error();const auto status=SSL_do_handshake(ssl);result=status==1?0:tls_error(ssl,status);
                    }
                }
                if(!result && !session.closing) {
                    const auto bits=static_cast<unsigned>(SSL_get_cipher_bits(ssl,nullptr));
                    if(bits<session.credentials.minimum_bits || (session.credentials.maximum_bits && bits>session.credentials.maximum_bits))result=0x80090331;
                }
                if(incoming!=input.end() && consumed && consumed<token.size()) {
                    const auto extra=std::find_if(input.begin(),input.end(),[](const auto& b){return b.type==0;});
                    if(extra!=input.end())store_buffer(memory,*extra,5,incoming->pointer+consumed,token.size()-consumed);
                }
                const auto bytes=session.output();
                auto outgoing=std::find_if(output.begin(),output.end(),[](const auto& b){return b.type==2 || b.type==0;});
                if(outgoing==output.end())result=invalid_token;
                else if(!bytes.empty()) {
                    auto pointer=outgoing->pointer;
                    if(flags_value&0x100){pointer=allocate_heap(memory,bytes.size());if(pointer)tls.buffers.insert(pointer);else result=0x80090300;}
                    else if(bytes.size()>outgoing->size)result=small_buffer;
                    if(pointer && result!=small_buffer && result!=0x80090300){memory.write(GuestAddress{pointer},bytes);store_buffer(memory,*outgoing,2,pointer,bytes.size());}
                } else if(outgoing!=output.end())store_buffer(memory,*outgoing,2,outgoing->pointer,0);
                if(arg(8))write_handle(memory,arg(8),handle);
                if(arg(10))memory.store(GuestAddress{arg(10)},32,flags_value);expiry(arg(11));
            }
        }
    } else {
        const auto found=tls.sessions.find(read_handle(memory,arg(0)));
        if(found==tls.sessions.end())result=invalid;
        else if(symbol=="DeleteSecurityContext")tls.sessions.erase(found);
        else if(symbol=="CompleteAuthToken"){
            // Microsoft 的契約僅支援 Digest SSP；此有效 context 屬於 Schannel。
            result=unsupported;
        }
        else {
            auto& session=*found->second;auto* ssl=session.ssl;
            if(symbol=="ApplyControlToken") {
                const auto input=buffers(memory,arg(1));if(input.size()!=1 || input[0].type!=2 || input[0].size!=4 || memory.load(GuestAddress{input[0].pointer},32)!=1)result=unsupported;else session.closing=true;
            } else if(symbol.starts_with("SetContextAttributes")) {
                const auto kind=arg(1),source=arg(2),size=arg(3);const unsigned unit=x86_?4:8;const auto width=static_cast<std::uint8_t>(unit*8);
                constexpr std::uint32_t bad_parameter=0x8009035d;
                try {
                    if(kind==94){
                        if(size!=8+unit || !source)result=bad_parameter;
                        else {memory.check(GuestAddress{source},8+unit,Access::Read);const auto count=memory.load(GuestAddress{source+4},32),data=memory.load(GuestAddress{source+8},width);
                            if(memory.load(GuestAddress{source},32) || count>output_limit || (count && !data))result=bad_parameter;
                            else {std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count));if(count)memory.read(GuestAddress{data},bytes);session.application_data=std::move(bytes);}}
                    } else if(kind==106){
                        if(size!=5*unit || !source)result=bad_parameter;
                        else {memory.check(GuestAddress{source},5*unit,Access::Read);const auto label_size=memory.load(GuestAddress{source},16),label_at=memory.load(GuestAddress{source+unit},width),context_size=memory.load(GuestAddress{source+2*unit},16),context_at=memory.load(GuestAddress{source+3*unit},width),amount=memory.load(GuestAddress{source+4*unit},32);
                            if(label_size<2 || !label_at || !amount || amount>output_limit || (context_size?!context_at:context_at!=0))result=bad_parameter;
                            else {std::string label(static_cast<std::size_t>(label_size),'\0');memory.read(GuestAddress{label_at},std::span(reinterpret_cast<std::uint8_t*>(label.data()),label.size()));
                                if(label.back() || std::any_of(label.begin(),label.end()-1,[](char c){return !c || static_cast<unsigned char>(c)>127;}))result=bad_parameter;
                                else {label.pop_back();std::vector<std::uint8_t> context(static_cast<std::size_t>(context_size));if(context_size)memory.read(GuestAddress{context_at},context);session.keying_label=std::move(label);session.keying_context=std::move(context);session.keying_size=static_cast<std::uint32_t>(amount);}}
                        }
                    } else if(kind==34){
                        if(size!=4 || !source)result=bad_parameter;
                        else if(!SSL_is_dtls(ssl))result=unsupported;
                        else {const auto mtu=memory.load(GuestAddress{source},32);if(mtu<200 || mtu>65536)result=bad_parameter;else if(SSL_set_mtu(ssl,static_cast<long>(mtu))<=0)result=internal;}
                    } else result=unsupported;
                }catch(const MemoryFault&){result=bad_parameter;}
            } else if(symbol.starts_with("QueryContextAttributes")) {
                const auto kind=arg(1),destination=arg(2);
                const unsigned unit=x86_?4:8;
                unsigned required=0;
                switch(kind){
                case 4: required=20; break;
                case 94: required=8+unit; break;
                case 100: required=680; break;
                case 107: required=2*unit; break;
                }
                if(!SSL_is_init_finished(ssl))result=invalid;
                else if(!required)result=unsupported;
                else if(!destination)result=0x8009035d;
                else if(symbol.starts_with("QueryContextAttributesEx") && arg(3)<required)result=small_buffer;
                else if(kind==4) {const std::array<std::uint32_t,5> sizes{5,256,16384,4,1};for(std::size_t i=0;i<sizes.size();++i)memory.store(GuestAddress{destination+i*4},32,sizes[i]);}
                else if(kind==94 || kind==107){
                    const auto width=static_cast<std::uint8_t>(unit*8);const auto size=required;
                    memory.check(GuestAddress{destination},size,Access::Write);std::vector<std::uint8_t> payload;
                    if(kind==94)payload=session.application_data;
                    else if(!session.keying_size)result=0x8009035d;
                    else {payload.resize(session.keying_size);ERR_clear_error();if(SSL_export_keying_material(ssl,payload.data(),payload.size(),session.keying_label.data(),session.keying_label.size(),session.keying_context.data(),session.keying_context.size(),!session.keying_context.empty())!=1)result=internal;}
                    if(!result){const auto allocation=payload.empty()?0:allocate_heap(memory,payload.size());if(!payload.empty() && !allocation)result=0x80090300;
                        else {if(allocation){memory.write(GuestAddress{allocation},payload);tls.buffers.insert(allocation);}memory.write(GuestAddress{destination},std::vector<std::uint8_t>(size));memory.store(GuestAddress{destination+(kind==94?4:0)},32,payload.size());memory.store(GuestAddress{destination+(kind==94?8:unit)},width,allocation);}}
                    if(!payload.empty())OPENSSL_cleanse(payload.data(),payload.size());
                }
                else if(kind==100) {
                    memory.write(GuestAddress{destination},std::array<std::uint8_t,680>{});const auto* cipher=SSL_get_current_cipher(ssl);
                    memory.store(GuestAddress{destination},32,1);memory.store(GuestAddress{destination+4},32,static_cast<std::uint32_t>(SSL_version(ssl)));
                    memory.store(GuestAddress{destination+8},32,SSL_CIPHER_get_protocol_id(cipher));memory.store(GuestAddress{destination+12},32,SSL_CIPHER_get_protocol_id(cipher));
                    const auto put=[&](unsigned offset,const char* value){auto name=utf8_to_utf16(value?value:"");if(name.size()>63)name.resize(63);memory.write(GuestAddress{destination+offset},utf16_bytes(name));};
                    put(16,SSL_CIPHER_standard_name(cipher));put(144,OBJ_nid2sn(SSL_CIPHER_get_cipher_nid(cipher)));put(280,OBJ_nid2sn(SSL_CIPHER_get_digest_nid(cipher)));put(412,OBJ_nid2sn(SSL_CIPHER_get_kx_nid(cipher)));put(548,OBJ_nid2sn(SSL_CIPHER_get_auth_nid(cipher)));
                    memory.store(GuestAddress{destination+272},32,static_cast<unsigned>(SSL_CIPHER_get_bits(cipher,nullptr)));
                } else result=unsupported;
            } else if(symbol=="EncryptMessage") {
                auto output=buffers(memory,arg(2));
                const auto find=[&](unsigned type){return std::find_if(output.begin(),output.end(),[&](const auto& b){return b.type==type;});};
                auto header=find(7),data=find(1),trailer=find(6);
                if(arg(1) || !SSL_is_init_finished(ssl))result=unsupported;
                else if(header==output.end() || data==output.end() || trailer==output.end() || data->size>16384)result=invalid_token;
                else if(header->size<5 || trailer->size<256)result=small_buffer;
                else {
                    memory.check(GuestAddress{header->pointer},header->size,Access::Write);memory.check(GuestAddress{data->pointer},data->size,Access::Write);memory.check(GuestAddress{trailer->pointer},trailer->size,Access::Write);
                    const auto plain=read_buffer(memory,*data);std::size_t written=0;ERR_clear_error();const auto status=SSL_write_ex(ssl,plain.data(),plain.size(),&written);
                    if(!status)result=tls_error(ssl,status);
                    else {
                        const auto encrypted=session.output();
                        if(written!=plain.size() || encrypted.size()<5+written || encrypted.size()>5+written+trailer->size)result=internal;
                        else {memory.write(GuestAddress{header->pointer},std::span(encrypted).first(5));memory.write(GuestAddress{data->pointer},std::span(encrypted).subspan(5,written));memory.write(GuestAddress{trailer->pointer},std::span(encrypted).subspan(5+written));store_buffer(memory,*header,7,header->pointer,5);store_buffer(memory,*trailer,6,trailer->pointer,encrypted.size()-5-written);}
                    }
                }
            } else if(symbol=="DecryptMessage") {
                auto output=buffers(memory,arg(1));const auto input=std::find_if(output.begin(),output.end(),[](const auto& b){return b.type==1;});
                if(output.size()<4 || input==output.end() || !SSL_is_init_finished(ssl))result=invalid_token;
                else {
                    const auto bytes=read_buffer(memory,*input);const auto size=record_size(bytes);
                    if(size>18437)result=invalid_token;
                    else if(bytes.size()<size)result=incomplete;
                    else {
                        memory.check(GuestAddress{input->pointer},size,Access::Write);if(arg(3))memory.check(GuestAddress{arg(3)},4,Access::Write);
                        if(BIO_write(SSL_get_rbio(ssl),bytes.data(),static_cast<int>(size))!=static_cast<int>(size))result=internal;
                        else {
                            std::array<std::uint8_t,16384> plain{};std::size_t read=0;ERR_clear_error();const auto status=SSL_read_ex(ssl,plain.data(),plain.size(),&read);
                            result=status==1?0:tls_error(ssl,status);if(result==continue_needed)result=0;
                            if(!result || result==context_expired) {
                                memory.write(GuestAddress{input->pointer+5},std::span(plain).first(read));
                                store_buffer(memory,output[0],7,input->pointer,5);store_buffer(memory,output[1],1,input->pointer+5,read);store_buffer(memory,output[2],6,input->pointer+5+read,size-5-read);
                                store_buffer(memory,output[3],bytes.size()>size?5:0,bytes.size()>size?input->pointer+size:0,bytes.size()-size);if(arg(3))memory.store(GuestAddress{arg(3)},32,0);
                            }
                        }
                    }
                }
            }
        }
    }
    arg.return_to(state,result);return std::nullopt;
}
}
