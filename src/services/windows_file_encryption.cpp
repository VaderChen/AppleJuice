#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"

namespace x64arm {
std::span<const WindowsServiceDescriptor> file_encryption_service_descriptors(){
    static constexpr WindowsServiceDescriptor entries[]{
        {"advapi32.dll","DecryptFileW",2,0,0,2},{"advapi32.dll","DecryptFileA",2,0,0,2},
        {"advapi32.dll","FileEncryptionStatusW",2},{"advapi32.dll","FileEncryptionStatusA",2},
        {"advapi32.dll","EncryptFileW",1},{"advapi32.dll","EncryptFileA",1},
        {"advapi32.dll","OpenEncryptedFileRawW",3,0,0,2},{"advapi32.dll","OpenEncryptedFileRawA",3,0,0,2},
        {"advapi32.dll","ReadEncryptedFileRaw",3},{"advapi32.dll","WriteEncryptedFileRaw",3},{"advapi32.dll","CloseEncryptedFileRaw",1}
    };return entries;
}

std::optional<std::uint32_t> WindowsServices::invoke_file_encryption(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const bool decrypt=service.symbol.starts_with("DecryptFile");
    const auto finish=[&](bool success,std::uint32_t error=0){if(!success)last_error_=error;arg.return_to(state,success?1:0);return std::optional<std::uint32_t>{};};
    // OpenEncryptedFileRaw 直接回傳錯誤碼，其餘入口回傳 BOOL 並設定 LastError。
    const auto fault=[&](std::uint32_t error){if(service.symbol.starts_with("OpenEncryptedFileRaw")){arg.return_to(state,error);return std::optional<std::uint32_t>{};}return finish(false,error);};
    try{
        const auto symbol=service.symbol;
        if(symbol=="ReadEncryptedFileRaw" || symbol=="WriteEncryptedFileRaw" || symbol=="CloseEncryptedFileRaw"){
            // (pfCallback, pvCallbackContext, pvContext)／(pvContext)：context 只能來自成功的 OpenEncryptedFileRaw；映射磁碟沒有 EFS，
            // 不會有有效的 context。Read／Write 回傳 Win32 錯誤碼，Close 沒有回傳值。
            arg.return_to(state,symbol=="CloseEncryptedFileRaw"?0U:!arg(0)?87U:6U);return std::nullopt;
        }
        if(symbol.starts_with("EncryptFile") || symbol.starts_with("OpenEncryptedFileRaw")){
            // EncryptFile(lpFileName)：BOOL。OpenEncryptedFileRaw(lpFileName, ulFlags, pvContext)：回傳 Win32 錯誤碼；ulFlags 0 匯出、
            // CREATE_FOR_IMPORT 1、CREATE_FOR_DIR 2、OVERWRITE_HIDDEN 4。匯出要求檔案已加密（ERROR_FILE_NOT_ENCRYPTED）；加密與匯入需要 EFS 驅動程式（ERROR_NO_EFS）。
            const bool raw=symbol.starts_with("OpenEncryptedFileRaw");
            const auto done=[&](std::uint32_t error){if(raw){arg.return_to(state,error);return std::optional<std::uint32_t>{};}return finish(!error,error);};
            if(!arg(0) || (raw && !arg(2)))return done(87);
            const auto flags=raw?static_cast<std::uint32_t>(arg(1)):0U;if(flags&~7U)return done(87);
            if(raw){memory.check(GuestAddress{arg(2)},x86_?4:8,Access::Write);memory.store(GuestAddress{arg(2)},x86_?32:64,0);}
            const auto path=symbol.ends_with('W')?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(0)})):ansi_to_utf8(read_ansi(memory,arg(0)));
            const auto info=filesystem_.target_information(path);
            if(info.error)return done(raw && (flags&1U) && (info.error==2 || info.error==3)?6004U:info.error);
            if(raw && !(flags&1U))return done(info.metadata.attributes&0x4000U?6004U:6007U);
            if(info.metadata.attributes&0x4000U)return done(raw?6004U:0U); // 已加密的檔案：EncryptFile 直接成功
            if(info.metadata.attributes&1U)return done(6009);              // ERROR_FILE_READ_ONLY
            if(info.metadata.attributes&4U)return done(5);                 // 系統檔案不能加密
            return done(6004);
        }
        if(!arg(0) || (decrypt?arg(1)!=0:arg(1)==0))return finish(false,87);
        if(!decrypt)memory.check(GuestAddress{arg(1)},4,Access::Write);
        const auto path=service.symbol.ends_with('W')?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(0)})):ansi_to_utf8(read_ansi(memory,arg(0)));
        const auto info=filesystem_.target_information(path);if(info.error)return finish(false,info.error);
        const auto attributes=info.metadata.attributes;
        if(!decrypt){
            std::uint32_t status=6; // FILE_SYSTEM_NOT_SUPPORT：映射磁碟沒有啟用 EFS。
            if(attributes&0x4000U)status=1;
            else if(attributes&1U)status=8;
            else if(attributes&4U)status=attributes&0x10U?4U:2U;
            else if(attributes&0x10U){const auto location=filesystem_.volume_location(path,true);if(!location.error && location.path.empty())status=3;}
            memory.store(GuestAddress{arg(1)},32,status);return finish(true);
        }
        if(attributes&1U)return finish(false,6009); // ERROR_FILE_READ_ONLY。
        if(attributes&0x4000U)return finish(false,6004); // 沒有 EFS driver 時不可假裝解密加密檔。
        if(!filesystem_.writable())return finish(false,5);
        constexpr std::uint32_t required_access=0x100183; // DATA、ATTRIBUTES 讀寫及 SYNCHRONIZE。
        if(const auto error=filesystem_.security_access(path,required_access))return finish(false,error);
        // 仍以共用檔案層取得 exclusive open，驗證 Windows token、共享及路徑邊界。
        // 目錄的 DATA 權限已核對；宿主目錄以 metadata descriptor 開啟，不寫入其內容。
        const bool directory=(attributes&0x10U)!=0;
        const auto opened=filesystem_.open_host(path,directory?(required_access&~3U):required_access,3,directory?0x02000000U:0U,0);
        if(opened.error)return finish(false,opened.error);if(!opened.file)return finish(false,6);
        const auto current=opened.file->information();if(current.error)return finish(false,current.error);
        if(current.metadata.attributes&1U)return finish(false,6009);
        if(current.metadata.attributes&0x4000U)return finish(false,6004);
        // Microsoft 的契約：已未加密的檔案／目錄直接成功，保留原內容及 metadata。
        return finish(true);
    }catch(const MemoryFault&){return fault(998);}catch(const std::invalid_argument&){return fault(123);}catch(const std::bad_alloc&){return fault(8);}
}
}
