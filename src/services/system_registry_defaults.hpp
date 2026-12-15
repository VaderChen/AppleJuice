#pragma once
// 系統預設登錄值：每個 Windows 安裝都有、程式會直接讀取的標準機碼（安裝位置、系統版本、機器識別碼）。
// 登錄檔載入時會整份取代記憶體內的狀態，所以只寫在記憶體的預設值對「既有沙箱」無效；這裡的佈建由
// 記憶體內登錄的初始化與登錄檔交易共用，只補缺少的項目並回報是否有變更（交易據此決定是否提交），
// 保留使用者或安裝程式已寫入的值。
#include "registry_direct_write.hpp"
#include "x64arm/windows_version.hpp"
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm {
namespace system_registry {
inline std::uint64_t host_filetime(){
    const auto unix_100ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count()/100;
    return static_cast<std::uint64_t>(unix_100ns)+UINT64_C(116444736000000000);
}
inline std::u16string decimal(std::uint64_t value){
    std::u16string out;do{out.insert(out.begin(),static_cast<char16_t>(u'0'+value%10));value/=10;}while(value);return out;
}
// 隨機產生的機器識別碼（小寫、無大括號）；不取用宿主的任何識別資訊。
inline std::u16string random_guid(){
    std::uint8_t bytes[16];arc4random_buf(bytes,sizeof bytes);
    bytes[6]=static_cast<std::uint8_t>((bytes[6]&0x0f)|0x40);bytes[8]=static_cast<std::uint8_t>((bytes[8]&0x3f)|0x80); // 版本 4、RFC 4122 變體。
    static constexpr char16_t digits[]=u"0123456789abcdef";std::u16string out;
    for(unsigned i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10)out.push_back(u'-');out.push_back(digits[bytes[i]>>4]);out.push_back(digits[bytes[i]&15]);}
    return out;
}
}
// now：FILETIME（100 ns）；0 表示取宿主目前時間。apply 為假時只檢查、不寫入（登錄檔交易先確認有缺再複製還原點）。
// 回傳是否有（或需要）變更。
// reset_locations：ProgramFilesDir／ProgramW6432Dir 與預設不同時是否改回（記憶體內登錄維持原本每次重設的行為；
// 既有登錄檔只補缺少的值，不動沙箱內已存在的設定）。
inline bool provision_system_registry(RegistryState& state,std::uint64_t now=0,bool apply=true,bool reset_locations=false){
    if(!now)now=system_registry::host_filetime();
    bool changed=false;
    const std::u16string machine(1,2);
    // reset 為真時值不同就改回（安裝位置由引擎的檔案系統對映決定）；為假時只補缺少的值。
    const auto put=[&](const std::u16string& key,std::u16string_view name,std::uint32_t type,std::vector<std::uint8_t> bytes,bool reset=false){
        if(const auto* found=registry_direct::find_value(state,registry_direct::folded(key),name);found && (!reset || (found->type==type && found->bytes==bytes)))return;
        changed=true;if(apply)registry_direct::put_value(state,key,name,type,std::move(bytes),now);
    };
    const auto text=[&](const std::u16string& key,std::u16string_view name,std::u16string_view value,bool reset=false){put(key,name,1,registry_direct::string_bytes(value),reset);};
    const auto dword=[&](const std::u16string& key,std::u16string_view name,std::uint32_t value){
        put(key,name,4,{static_cast<std::uint8_t>(value),static_cast<std::uint8_t>(value>>8),static_cast<std::uint8_t>(value>>16),static_cast<std::uint8_t>(value>>24)});
    };
    const auto ensure=[&](const std::u16string& key){
        if(state.keys.contains(registry_direct::folded(key)))return;
        changed=true;if(apply)registry_direct::ensure_key(state,key,now);
    };
    for(const auto* view:{u"",u"\\WOW6432Node"}){
        // 標準安裝位置：64 位元與 WOW64（Wow6432Node）兩個檢視都提供完整的 ProgramFiles／CommonFiles 值。
        // Inno Setup 等安裝程式以 KEY_WOW64_64KEY 讀 CommonFilesDir，缺少時直接以內部錯誤中止。
        // 兩個檢視沿用本沙箱 x86 程序看到的同一組路徑（%ProgramFiles%、CSIDL_PROGRAM_FILES 與之一致）。
        const auto windows=machine+u"\\SOFTWARE"+view+u"\\Microsoft\\Windows\\CurrentVersion";
        for(const auto* name:{u"ProgramFilesDir",u"ProgramW6432Dir"})text(windows,name,u"C:\\Program Files",reset_locations);
        text(windows,u"ProgramFilesDir (x86)",u"C:\\Program Files (x86)");
        text(windows,u"CommonFilesDir",u"C:\\Program Files\\Common Files");
        text(windows,u"CommonW6432Dir",u"C:\\Program Files\\Common Files");
        text(windows,u"CommonFilesDir (x86)",u"C:\\Program Files (x86)\\Common Files");
        put(windows,u"ProgramFilesPath",2,registry_direct::string_bytes(u"%ProgramFiles%"));
        // 系統版本：與 RtlGetVersion／GetVersionEx 回報的版本一致（x64arm/windows_version.hpp）。程式以這些值組出
        // 「主版本.次版本.組建.修訂」字串或判斷產品名稱；機碼不存在時讀到的是空白版本。兩個檢視各有一份（此機碼會被 WOW64 重新導向）。
        const auto nt=machine+u"\\SOFTWARE"+view+u"\\Microsoft\\Windows NT\\CurrentVersion";
        const auto build=system_registry::decimal(windows_version_build);
        text(nt,u"ProductName",u"Windows 10 Pro");text(nt,u"EditionID",u"Professional");text(nt,u"InstallationType",u"Client");
        text(nt,u"CurrentVersion",u"6.3");text(nt,u"CurrentBuild",build);text(nt,u"CurrentBuildNumber",build);
        dword(nt,u"CurrentMajorVersionNumber",windows_version_major);dword(nt,u"CurrentMinorVersionNumber",windows_version_minor);
        dword(nt,u"UBR",windows_version_revision);
        text(nt,u"CurrentType",u"Multiprocessor Free");text(nt,u"SoftwareType",u"System");
        text(nt,u"SystemRoot",u"C:\\Windows");text(nt,u"PathName",u"C:\\Windows");
        if(windows_version_build==19045){
            // Windows 10 22H2 的發行資訊。
            text(nt,u"DisplayVersion",u"22H2");text(nt,u"ReleaseId",u"2009");text(nt,u"BuildBranch",u"vb_release");
            text(nt,u"BuildLab",u"19041.vb_release.191206-1406");text(nt,u"BuildLabEx",u"19041.1.amd64fre.vb_release.191206-1406");
        }
        // 安裝時間：第一次佈建的時間（InstallDate 為 Unix 秒、InstallTime 為 FILETIME）。
        dword(nt,u"InstallDate",static_cast<std::uint32_t>((now-UINT64_C(116444736000000000))/10000000));
        {std::vector<std::uint8_t> time(8);for(unsigned i=0;i<8;++i)time[i]=static_cast<std::uint8_t>(now>>(i*8));put(nt,u"InstallTime",11,std::move(time));}
    }
    // Windows 內建的編碼器 MFT 是已登錄的 COM 類別：程式常直接 CoCreateInstance(CLSID_CMSH264EncoderMFT／CLSID_AACMFTEncoder…)。
    // 伺服器 DLL 是內建轉送模組（builtin_export_forwarders.hpp 的 mf_encoder_server_forwarders），64 位元與 WOW64 兩個檢視各一份。
    struct ComServer {std::u16string_view clsid,name,dll;};
    static constexpr ComServer encoders[]{
        {u"{93AF0C51-2275-45D2-A35B-F2BA21CAED00}",u"Microsoft AAC Audio Encoder MFT",u"mfAACEnc.dll"},
        {u"{6CA50344-051A-4DED-9779-A43305165E35}",u"H264 Encoder MFT",u"mfh264enc.dll"},
        {u"{70F598E9-F4AB-495A-99E2-A7C4D3D89ABF}",u"WMAudio Encoder MFT",u"WMADMOE.DLL"},
        {u"{7E320092-596A-41B2-BBEB-175D10504EB6}",u"WMVideo8 Encoder MFT",u"wmvencod.dll"}};
    for(const auto& server:encoders)
        for(const auto& [view,folder]:{std::pair{u"",u"System32"},std::pair{u"\\WOW6432Node",u"SysWOW64"}}){
            const auto key=machine+u"\\SOFTWARE\\Classes"+view+u"\\CLSID\\"+std::u16string(server.clsid);
            text(key,u"",server.name);
            text(key+u"\\InprocServer32",u"",u"C:\\Windows\\"+std::u16string(folder)+u"\\"+std::u16string(server.dll));
            text(key+u"\\InprocServer32",u"ThreadingModel",u"Both");
        }
    // HKLM\Software\Microsoft\Windows NT\CurrentVersion\Fonts 是 32／64 位元共用的標準機碼（見 registry_view），
    // 安裝程式註冊字型時以 KEY_SET_VALUE 開啟；機碼不存在會讓字型安裝整批中止並回復。
    ensure(machine+u"\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts");
    // 機器識別碼：每個 Windows 安裝一個隨機 GUID，程式用來產生裝置識別或授權綁定；只存在 64 位元檢視。
    if(const auto key=machine+u"\\SOFTWARE\\Microsoft\\Cryptography";!registry_direct::find_value(state,registry_direct::folded(key),u"MachineGuid"))
        text(key,u"MachineGuid",system_registry::random_guid());
    return changed;
}
}
