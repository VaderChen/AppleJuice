#include "x64arm/windows_services.hpp"
#include "x64arm/data_protection.hpp"
#include "x64arm/private_key_store.hpp"
#include "x64arm/unicode.hpp"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <algorithm>

namespace x64arm {
struct DataProtectionState{
    std::array<std::uint8_t,32> process_key{};
    DataProtectionState(){if(RAND_priv_bytes(process_key.data(),static_cast<int>(process_key.size()))!=1)throw DataProtectionError(8);}
    ~DataProtectionState(){OPENSSL_cleanse(process_key.data(),process_key.size());}
};
std::span<const WindowsServiceDescriptor> data_protection_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"crypt32.dll","CryptProtectMemory",3},{"crypt32.dll","CryptUnprotectMemory",3},
        {"advapi32.dll","SystemFunction040",3},{"advapi32.dll","SystemFunction041",3},
        {"cryptbase.dll","SystemFunction040",3},{"cryptbase.dll","SystemFunction041",3},
        {"ntdll.dll","RtlEncryptMemory",3},{"ntdll.dll","RtlDecryptMemory",3}
    };return table;
}
namespace {
struct Secret{
    std::array<std::uint8_t,32> bytes{};
    ~Secret(){OPENSSL_cleanse(bytes.data(),bytes.size());}
};
using Cipher=std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)>;
void require(bool value,std::uint32_t error=13){if(!value)throw DataProtectionError(error);}
std::vector<std::uint8_t> derive(std::span<const std::uint8_t> key,std::span<const std::uint8_t> salt,std::span<const std::uint8_t> entropy){
    CryptoHash hash("SHA256",true,key);hash.update(salt);
    std::array<std::uint8_t,4> size{};for(unsigned i=0;i<4;++i)size[i]=static_cast<std::uint8_t>(entropy.size()>>(8*i));hash.update(size);hash.update(entropy);return hash.digest();
}
// SSPI 身分密碼欄位的長度不變置換：四輪 Feistel，回合函式為 HMAC-SHA256（金鑰＝範圍金鑰，輸入含標籤、欄位、回合、總長度、區塊序號與另一半）。
// 同一金鑰下的不同明文沒有共用的金鑰串流；相同明文得到相同密文（與 CryptProtectMemory 同屬決定性加密）。單一位元組無法分半，只做遮罩。
void identity_feistel(std::span<std::uint8_t> bytes,std::span<const std::uint8_t> key,unsigned field,bool encrypt){
    const auto mask=[&](unsigned round,std::span<const std::uint8_t> input,std::span<std::uint8_t> target){
        for(std::size_t done=0,block=0;done<target.size();++block){
            CryptoHash hash("SHA256",true,key);
            std::array<std::uint8_t,28> header{'x','6','4','a','r','m','-','s','s','p','i','-','f'};header[13]=static_cast<std::uint8_t>(field);header[14]=static_cast<std::uint8_t>(round);
            for(unsigned i=0;i<8;++i)header[16+i]=static_cast<std::uint8_t>(static_cast<std::uint64_t>(bytes.size())>>(8*i));
            for(unsigned i=0;i<4;++i)header[24+i]=static_cast<std::uint8_t>(static_cast<std::uint64_t>(block)>>(8*i));
            hash.update(header);hash.update(input);auto digest=hash.digest();
            for(std::size_t i=0;i<digest.size() && done<target.size();++i)target[done++]^=digest[i];
            OPENSSL_cleanse(digest.data(),digest.size());
        }};
    if(bytes.size()<2){mask(0,{},bytes);return;}
    const auto left=bytes.first(bytes.size()/2),right=bytes.subspan(bytes.size()/2);
    const auto step=[&](unsigned round){if(round%2==0)mask(round,left,right);else mask(round,right,left);};
    if(encrypt)for(unsigned round=0;round<4;++round)step(round);
    else for(unsigned round=4;round-->0;)step(round);
}
std::vector<std::uint8_t> gcm(std::span<const std::uint8_t> data,std::span<const std::uint8_t> key,std::span<const std::uint8_t> nonce,std::span<const std::uint8_t> header,std::span<std::uint8_t> tag,bool encrypt){
    Cipher cipher(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);require(bool(cipher),8);
    require(EVP_CipherInit_ex(cipher.get(),EVP_aes_256_gcm(),nullptr,key.data(),nonce.data(),encrypt?1:0)==1);
    int written=0;require(EVP_CipherUpdate(cipher.get(),nullptr,&written,header.data(),static_cast<int>(header.size()))==1);
    std::vector<std::uint8_t> output(data.size()+16);
    require(EVP_CipherUpdate(cipher.get(),output.data(),&written,data.data(),static_cast<int>(data.size()))==1);int tail=0;
    if(!encrypt)require(EVP_CIPHER_CTX_ctrl(cipher.get(),EVP_CTRL_GCM_SET_TAG,static_cast<int>(tag.size()),tag.data())==1);
    require(EVP_CipherFinal_ex(cipher.get(),output.data()+written,&tail)==1);
    if(encrypt)require(EVP_CIPHER_CTX_ctrl(cipher.get(),EVP_CTRL_GCM_GET_TAG,static_cast<int>(tag.size()),tag.data())==1);
    output.resize(static_cast<std::size_t>(written+tail));return output;
}
constexpr std::array<std::uint8_t,8> magic{'X','6','4','D','P','A','P','1'};
std::uint32_t dword(std::span<const std::uint8_t> bytes,std::size_t at){
    std::uint32_t result=0;for(unsigned i=0;i<4;++i)result|=std::uint32_t{bytes[at+i]}<<(8*i);return result;
}
void put(std::span<std::uint8_t> bytes,std::size_t at,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));}
}
std::vector<std::uint8_t> protect_sandbox_data(const PrivateKeyStoreContext& context,std::span<const std::uint8_t> input,std::u16string_view text,bool machine,std::span<const std::uint8_t> entropy){
    const auto description=utf16_bytes(std::u16string(text));require(input.size()<=UINT32_MAX && description.size()<=65536,8);
    Secret master,key;master.bytes=sandbox_data_protection_key(context,machine?"machine-data":"user-data:"+context.user_sid,machine,true);
    std::vector<std::uint8_t> output(48+description.size());std::copy(magic.begin(),magic.end(),output.begin());
    put(output,8,machine?4U:0U);put(output,12,static_cast<std::uint32_t>(input.size()));put(output,16,static_cast<std::uint32_t>(description.size()));
    require(RAND_bytes(output.data()+20,28)==1,8);std::copy(description.begin(),description.end(),output.begin()+48);
    const auto derived=derive(master.bytes,std::span(output).subspan(20,16),entropy);std::copy_n(derived.begin(),32,key.bytes.begin());
    std::array<std::uint8_t,16> tag{};const auto ciphertext=gcm(input,key.bytes,std::span(output).subspan(36,12),output,tag,true);
    output.insert(output.end(),ciphertext.begin(),ciphertext.end());output.insert(output.end(),tag.begin(),tag.end());return output;
}
UnprotectedData unprotect_sandbox_data(const PrivateKeyStoreContext& context,std::span<const std::uint8_t> input,std::span<const std::uint8_t> entropy){
    require(input.size()>=66 && std::equal(magic.begin(),magic.end(),input.begin()));
    const auto flags=dword(input,8),count=dword(input,12),desc=dword(input,16);
    require((flags==0 || flags==4) && desc>=2 && !(desc%2) && desc<=65536 && std::uint64_t{48}+desc+count+16==input.size());
    UnprotectedData result;result.description.assign(input.begin()+48,input.begin()+48+desc);require(result.description[desc-1]==0 && result.description[desc-2]==0);
    const bool machine=flags==4;Secret master,key;master.bytes=sandbox_data_protection_key(context,machine?"machine-data":"user-data:"+context.user_sid,machine,false);
    const auto derived=derive(master.bytes,input.subspan(20,16),entropy);std::copy_n(derived.begin(),32,key.bytes.begin());
    std::array<std::uint8_t,16> tag{};std::copy_n(input.end()-16,16,tag.begin());
    result.bytes=gcm(input.subspan(48+desc,count),key.bytes,input.subspan(36,12),input.first(48+desc),tag,false);return result;
}
void WindowsServices::memory_protection_key(std::uint32_t flags,bool create,std::span<std::uint8_t,32> out){
    if(!flags){if(!data_protection_)data_protection_=std::make_shared<DataProtectionState>();std::copy(data_protection_->process_key.begin(),data_protection_->process_key.end(),out.begin());return;}
    initialize_tokens();
    const auto identity=flags==1?"machine-memory":"logon-memory:"+token_user_sid_string(effective_token_id())+":"+std::to_string(runtime_.token_objects.at(effective_token_id()).authentication_id);
    Secret master;master.bytes=sandbox_data_protection_key(private_key_context(),identity,flags==1,create);
    const auto boot=native_data_protection_boot();auto derived=derive(master.bytes,std::span(reinterpret_cast<const std::uint8_t*>(boot.data()),boot.size()),{});
    std::copy_n(derived.begin(),32,out.begin());OPENSSL_cleanse(derived.data(),derived.size());
}
void WindowsServices::sspi_identity_cipher(std::span<std::uint8_t> bytes,std::uint32_t scope,unsigned field,bool encrypt){
    require(scope==0x10U || scope==0x20U || scope==0x40U || scope==0x80U,87);
    if(bytes.empty())return;
    require(bytes.size()<=output_limit,8);
    // 隨機的程序金鑰與 sandbox 金鑰都不能在兩後端差分執行中重播。
    if(!runtime_.network.external_io)throw DataProtectionError(50);
    Secret key;memory_protection_key(scope==0x10U?0U:scope==0x80U?1U:2U,encrypt,key.bytes);
    // 就地、長度不變（欄位長度與字元格式不變）；見 identity_feistel。
    identity_feistel(bytes,key.bytes,field,encrypt);
}
std::optional<std::uint32_t> WindowsServices::invoke_data_protection(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    const bool data=name.ends_with("Data"),encrypt=name=="CryptProtectData" || name=="CryptProtectMemory" || name=="SystemFunction040" || name=="RtlEncryptMemory";
    const bool native=service.family!="crypt32.dll";const unsigned unit=x86_?4:8;const std::uint8_t bits=x86_?32:64;
    const auto finish=[&](std::uint32_t error){
        if(native)arg.return_to(state,!error?0:error==87?0xc000000dU:error==8?0xc0000017U:error==50?0xc00000bbU:error==5?0xc0000022U:error==998?0xc0000005U:0xc000003eU);
        else{if(error)last_error_=error;arg.return_to(state,error?0:1);}return std::optional<std::uint32_t>{};
    };
    std::vector<std::uint64_t> allocations;
    const auto allocate=[&](std::span<const std::uint8_t> bytes){
        if(gui_.global_memory.size()>=65536)throw DataProtectionError(8);
        const auto size=std::max<std::size_t>(1,bytes.size());const auto buffer=allocate_heap(memory,size);if(!buffer)throw DataProtectionError(8);
        allocations.push_back(buffer);gui_.global_memory.emplace(buffer,GuiGlobalMemory{buffer,size,0,0,false});
        memory.write(GuestAddress{buffer},bytes);return buffer;
    };
    const auto cleanup=[&]{for(const auto p:allocations){gui_.global_memory.erase(p);(void)free_heap(memory,p,state);}};
    try{
        initialize_tokens();
        const auto flags=static_cast<std::uint32_t>(arg(data?5:2));
        const auto read_blob=[&](std::uint64_t pointer){
            require(pointer!=0,87);memory.check(GuestAddress{pointer},unit*2,Access::Read);
            const auto count=memory.load(GuestAddress{pointer},32),buffer=memory.load(GuestAddress{pointer+unit},bits);
            require(count<=output_limit,8);require(!count || buffer,87);
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count));memory.read(GuestAddress{buffer},bytes);return bytes;
        };
        if(!data){
            const auto count=static_cast<std::uint32_t>(arg(1));require(arg(0) && count && !(count%16) && flags<=2,87);require(count<=output_limit,8);
            memory.check(GuestAddress{arg(0)},count,Access::Write);std::vector<std::uint8_t> input(count);memory.read(GuestAddress{arg(0)},input);
            if(!runtime_.network.external_io)return finish(50);
            Secret key;memory_protection_key(flags,encrypt,key.bytes);
            Cipher cipher(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);require(bool(cipher),8);const std::array<std::uint8_t,16> iv{};
            require(EVP_CipherInit_ex(cipher.get(),EVP_aes_256_cbc(),nullptr,key.bytes.data(),iv.data(),encrypt?1:0)==1);
            require(EVP_CIPHER_CTX_set_padding(cipher.get(),0)==1);std::vector<std::uint8_t> output(count+16);int length=0,tail=0;
            require(EVP_CipherUpdate(cipher.get(),output.data(),&length,input.data(),static_cast<int>(count))==1 && EVP_CipherFinal_ex(cipher.get(),output.data()+length,&tail)==1);
            require(static_cast<std::uint64_t>(length+tail)==count);memory.write(GuestAddress{arg(0)},std::span(output).first(count));return finish(0);
        }
        require(!arg(3) && arg(6),87);require(!(flags&~(encrypt?0x15U:0x41U)),87);
        memory.check(GuestAddress{arg(6)},unit*2,Access::Write);
        if(!encrypt && arg(1))memory.check(GuestAddress{arg(1)},unit,Access::Write);
        if(arg(4)){
            memory.check(GuestAddress{arg(4)},unit*2+8,Access::Read);require(memory.load(GuestAddress{arg(4)},32)==unit*2+8,87);
            if(memory.load(GuestAddress{arg(4)+4},32))return finish(flags&1U?1325U:50U);
        }
        const auto input=read_blob(arg(0)),entropy=arg(2)?read_blob(arg(2)):std::vector<std::uint8_t>{};
        if(!runtime_.network.external_io)return finish(50);
        std::vector<std::uint8_t> output,description;
        if(encrypt){
            const auto text=arg(1)?read_utf16(memory,GuestAddress{arg(1)},32767):std::u16string{};description=utf16_bytes(text);
            if((flags&16U) && description.size()>2)return finish(50); // 尚未提供宿主稽核事件紀錄。
            require(input.size()+description.size()+64<=output_limit,8);output=protect_sandbox_data(private_key_context(),input,text,(flags&4U)!=0,entropy);
        }else{
            auto plain=unprotect_sandbox_data(private_key_context(),input,entropy);output=std::move(plain.bytes);description=std::move(plain.description);
        }
        const auto buffer=allocate(output),text=!encrypt && arg(1)?allocate(description):0;
        memory.store(GuestAddress{arg(6)},32,output.size());memory.store(GuestAddress{arg(6)+unit},bits,buffer);
        if(text)memory.store(GuestAddress{arg(1)},bits,text);allocations.clear();return finish(0);
    }catch(const MemoryFault&){cleanup();return finish(998);}
    catch(const DataProtectionError& e){cleanup();return finish(e.code);}
    catch(const std::bad_alloc&){cleanup();return finish(8);}
}
}
