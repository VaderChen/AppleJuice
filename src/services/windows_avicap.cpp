// avicap32.dll（Video for Windows 擷取）：capGetDriverDescriptionA／W 與 capCreateCaptureWindowA／W 的擷取視窗（類別 ClsCapWin）。
// - 驅動程式：沙箱沒有 Video for Windows 擷取驅動程式（VfW 的 msvideo／videoX 登錄項目），capGetDriverDescription 對每個索引回 FALSE，
//   WM_CAP_DRIVER_CONNECT 失敗；需要已連線驅動程式的訊息（預覽、覆疊、縮放、捲動、格式與來源對話方塊、擷取、單張、調色盤、
//   複製到剪貼簿、驅動程式名稱與能力）回 FALSE（GET_VIDEOFORMAT 回 0）。
// - 不需要驅動程式的狀態完整保存：回呼（錯誤、狀態〔A／W〕、讓出、影格、視訊串流、音訊串流、擷取控制）、使用者資料、擷取檔名
//   （預設 C:\CAPTURE.AVI）、MCI 裝置名稱、擷取參數（CAPTUREPARMS，預設值依文件）、音訊格式（WAVEFORMATEX，預設 PCM 11.025 kHz 單聲道 8 位元）、
//   資訊區塊（CAPINFOCHUNK，依 FOURCC 取代或刪除）。
// - 檔案：WM_CAP_FILE_ALLOCATE 建立擷取檔並設定長度；WM_CAP_FILE_SAVEAS 把擷取檔複製到新名稱；WM_CAP_GET_STATUS 回報擷取檔是否存在與是否有錄音裝置。
// 限制：沒有 macOS 攝影機（AVFoundation）擷取驅動程式；狀態回呼不會被呼叫（不會有擷取工作）。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_gui_abi.hpp"
#include "ansi_codepage.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <new>
#include <optional>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Task=service_callback::Task<std::uint64_t>;
constexpr std::u16string_view class_name=u"ClsCapWin";
constexpr std::string_view window_family="internal-avicap-window";
constexpr unsigned cap_start=0x400,cap_unicode=0x400+100;
constexpr std::size_t parms_size=96,format_size=18;
}

struct AvicapWindow {
    std::array<std::uint64_t,9> callbacks{}; // 錯誤、狀態、讓出、影格、視訊串流、音訊串流、擷取控制（錯誤與狀態各記 A／W 版本旗標）
    std::array<bool,2> wide_callback{};
    std::uint64_t user_data=0;
    std::u16string capture_file=u"C:\\CAPTURE.AVI",mci_device;
    std::array<std::uint8_t,parms_size> parms{};
    std::vector<std::uint8_t> audio_format;
    std::map<std::uint32_t,std::vector<std::uint8_t>> info_chunks;
};
struct AvicapState {std::map<std::uint64_t,AvicapWindow> windows;};

std::span<const WindowsServiceDescriptor> avicap_service_descriptors(){
    static const std::vector<WindowsServiceDescriptor> rows{
        {"avicap32.dll","capGetDriverDescriptionA",5,0,0,0x15},{"avicap32.dll","capGetDriverDescriptionW",5,0,0,0x15},
        // (lpszWindowName, dwStyle, x, y, nWidth, nHeight, hwndParent, nID)
        {"avicap32.dll","capCreateCaptureWindowA",8,0,0,0xbe},{"avicap32.dll","capCreateCaptureWindowW",8,0,0,0xbe},
        {window_family,"WindowProc",4,0,0,2},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_avicap(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!avicap_)avicap_=std::make_shared<AvicapState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(gs,m,service);
    const std::string_view name=service.symbol;
    std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
    const auto arg=[&](unsigned i){return i<a.size()?a[i]:0;};
    const auto keep=avicap_;auto& s=*keep;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto api=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> values)->Task{
        co_return co_await service_callback::call_value(resolve(f,symbol).value,std::move(values));
    };
    GuestScratch scratch(*this,m,gs);
    std::uint64_t result=0;
    try{
        if(name.starts_with("capGetDriverDescription")){
            // (wDriverIndex, lpszName, cbName, lpszVer, cbVer)：沒有擷取驅動程式，每個索引都不存在。
            result=0;
        }else if(name.starts_with("capCreateCaptureWindow")){
            const auto class_text=scratch.text(class_name);
            if(class_text && !gui_class_record(class_name,false)){
                const GuiClassAbi abi(x86_,false);
                const auto record=scratch.allocate(abi.size);
                const auto module=scratch.text(u"avicap32.dll");
                if(record && module){
                    const auto library=co_await api("kernel32.dll","GetModuleHandleW",{module});
                    const auto cursor=co_await api("user32.dll","LoadCursorW",{0,32512});
                    m.store(GuestAddress{record+abi.style},32,0x0003U); // CS_HREDRAW｜CS_VREDRAW
                    m.store(GuestAddress{record+abi.procedure},abi.pointer_bits,resolve(window_family,"WindowProc").value);
                    m.store(GuestAddress{record+abi.instance},abi.pointer_bits,library);
                    m.store(GuestAddress{record+abi.cursor},abi.pointer_bits,cursor);
                    m.store(GuestAddress{record+abi.background},abi.pointer_bits,6); // COLOR_WINDOW＋1
                    m.store(GuestAddress{record+abi.name},abi.pointer_bits,class_text);
                    (void)co_await api("user32.dll","RegisterClassW",{record});
                }
            }
            if(class_text && gui_class_record(class_name,false)){
                std::uint64_t title=0;
                if(arg(0))title=name.ends_with('W')?arg(0):scratch.text(ansi_to_utf16_lossy(read_ansi(m,arg(0),32767)));
                const auto module=scratch.text(u"avicap32.dll");
                const auto library=module?co_await api("kernel32.dll","GetModuleHandleW",{module}):0;
                result=co_await api("user32.dll","CreateWindowExW",{0,class_text,title,static_cast<std::uint32_t>(arg(1)),arg(2),arg(3),arg(4),arg(5),arg(6),
                    static_cast<std::uint64_t>(static_cast<std::uint32_t>(arg(7))),library,0});
            }
        }else{
            // 擷取視窗程序 (hwnd, msg, wParam, lParam)。
            const auto hwnd=arg(0),wp=arg(2),lp=arg(3);const auto message=static_cast<std::uint32_t>(arg(1));
            const auto def=[&]()->Task{co_return co_await api("user32.dll","DefWindowProcW",{hwnd,message,wp,lp});};
            if(message==1){ // WM_CREATE：預設擷取參數與音訊格式
                AvicapWindow w;
                const std::uint32_t defaults[24]{66667,0,10,0,34952,0,0,10,0,4,0x1b,1,1,0,0,0,0,0,0,0,3,0,0,0};
                for(std::size_t i=0;i<24;++i)for(std::size_t b=0;b<4;++b)w.parms[i*4+b]=static_cast<std::uint8_t>(defaults[i]>>(8*b));
                const auto inputs=static_cast<std::uint32_t>(co_await api("winmm.dll","waveInGetNumDevs",{}));
                w.parms[32]=inputs?1:0; // fCaptureAudio：有錄音裝置時預設擷取音訊
                w.audio_format={1,0,1,0,0x11,0x2b,0,0,0x11,0x2b,0,0,1,0,8,0,0,0}; // PCM、1 聲道、11025 Hz、11025 B/s、區塊 1、8 位元
                s.windows[hwnd]=std::move(w);
                result=co_await def();
            }else if(message==0x82){ // WM_NCDESTROY
                s.windows.erase(hwnd);result=co_await def();
            }else if(message<cap_start || message>cap_unicode+81 || !s.windows.contains(hwnd)){
                result=co_await def();
            }else{
                const bool wide=message>=cap_unicode;const auto code=message-(wide?cap_unicode:cap_start);
                // 文字參數：A 版依程序 ANSI 碼頁。
                const auto read_text=[&](std::uint64_t p){return wide?read_utf16(m,GuestAddress{p},32767):ansi_to_utf16_lossy(read_ansi(m,p,32767));};
                const auto write_text=[&](std::uint64_t p,std::uint64_t capacity,std::u16string_view text)->bool{
                    if(!p || !capacity)return false;
                    if(wide){
                        const auto count=std::min<std::uint64_t>(text.size(),capacity-1);
                        std::u16string part(text.substr(0,static_cast<std::size_t>(count)));
                        m.write(GuestAddress{p},utf16_bytes(part)); // 含結尾 NUL
                    }else{
                        auto bytes=utf16_to_ansi(text);if(bytes.size()>capacity-1)bytes.resize(static_cast<std::size_t>(capacity-1));
                        bytes.push_back('\0');m.write(GuestAddress{p},std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()));
                    }
                    return true;
                };
                // 只有 A／W 成對的訊息接受寬字元版本。
                const auto unicode_codes={2U,3U,12U,13U,20U,21U,23U,25U,66U,67U,80U,81U};
                if(wide && std::find(unicode_codes.begin(),unicode_codes.end(),code)==unicode_codes.end())result=co_await def();
                else switch(code){
                case 2:case 3:{ // SET_CALLBACK_ERROR／STATUS
                    auto& w=s.windows.at(hwnd);w.callbacks[code-2]=lp;w.wide_callback[code-2]=wide;result=1;break;}
                case 4:case 5:case 6:case 7:s.windows.at(hwnd).callbacks[code-2]=lp;result=1;break; // 讓出、影格、視訊串流、音訊串流
                case 85:s.windows.at(hwnd).callbacks[6]=lp;result=1;break; // SET_CALLBACK_CAPCONTROL
                case 8:result=s.windows.at(hwnd).user_data;break;
                case 9:s.windows.at(hwnd).user_data=lp;result=1;break;
                case 20:{ // FILE_SET_CAPTURE_FILE
                    if(!lp){break;}auto text=read_text(lp);if(text.empty()){break;}
                    s.windows.at(hwnd).capture_file=std::move(text);result=1;break;}
                case 21:{const auto text=s.windows.at(hwnd).capture_file;result=write_text(lp,wp,text)?1:0;break;}
                case 66:{if(!lp){break;}s.windows.at(hwnd).mci_device=read_text(lp);result=1;break;}
                case 67:{const auto text=s.windows.at(hwnd).mci_device;result=write_text(lp,wp,text)?1:0;break;}
                case 22:{ // FILE_ALLOCATE(0, dwSize)：建立擷取檔並預先配置長度
                    const auto file=scratch.text(s.windows.at(hwnd).capture_file);const auto high=scratch.allocate(4);
                    if(!file || !high){break;}
                    const auto handle=co_await api("kernel32.dll","CreateFileW",{file,0x40000000U,0,0,4,0x80,0}); // GENERIC_WRITE、OPEN_ALWAYS
                    const auto invalid=x86_?0xffffffffULL:~0ULL;
                    if(handle==invalid || !handle){break;}
                    m.store(GuestAddress{high},32,0);
                    const auto size=static_cast<std::uint32_t>(lp);
                    const auto moved=static_cast<std::uint32_t>(co_await api("kernel32.dll","SetFilePointer",{handle,size,high,0}));
                    const bool ok=(moved!=0xffffffffU || size==0xffffffffU) && co_await api("kernel32.dll","SetEndOfFile",{handle})!=0;
                    (void)co_await api("kernel32.dll","CloseHandle",{handle});
                    result=ok?1:0;break;}
                case 23:{ // FILE_SAVEAS(0, name)：把擷取檔複製到新名稱
                    if(!lp){break;}
                    const auto from=scratch.text(s.windows.at(hwnd).capture_file),to=scratch.text(read_text(lp));
                    if(!from || !to){break;}
                    result=co_await api("kernel32.dll","CopyFileW",{from,to,0})?1:0;break;}
                case 24:{ // FILE_SET_INFOCHUNK(0, CAPINFOCHUNK{fccInfoID, lpData, cbData})
                    if(!lp){break;}
                    const auto id=static_cast<std::uint32_t>(m.load(GuestAddress{lp},32));
                    const auto data=m.load(GuestAddress{lp+unit},bits);
                    const auto size=static_cast<std::int32_t>(m.load(GuestAddress{lp+2ULL*unit},32));
                    auto& chunks=s.windows.at(hwnd).info_chunks;
                    if(!id && !data){chunks.clear();result=1;break;} // 全部清除
                    if(!data){chunks.erase(id);result=1;break;}
                    if(size<=0 || size>(1<<20)){break;}
                    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));m.read(GuestAddress{data},bytes);
                    s.windows.at(hwnd).info_chunks[id]=std::move(bytes);result=1;break;}
                case 35:{ // SET_AUDIOFORMAT(wSize, WAVEFORMATEX*)：PCM，1～2 聲道、8／16 位元
                    if(!lp || wp<16){break;}
                    std::array<std::uint8_t,format_size> f{};m.read(GuestAddress{lp},std::span(f.data(),std::min<std::size_t>(format_size,static_cast<std::size_t>(wp))));
                    const auto word=[&](std::size_t at){return static_cast<std::uint32_t>(f[at]|(f[at+1]<<8));};
                    const auto dword=[&](std::size_t at){return word(at)|(word(at+2)<<16);};
                    const auto channels=word(2),rate=dword(4),block=word(12),depth=word(14);
                    if(word(0)!=1 || channels<1 || channels>2 || (depth!=8 && depth!=16) || rate<1000 || rate>192000 || block!=channels*depth/8 || dword(8)!=rate*block){break;}
                    f[16]=f[17]=0;
                    s.windows.at(hwnd).audio_format.assign(f.begin(),f.end());result=1;break;}
                case 36:{ // GET_AUDIOFORMAT(wSize, WAVEFORMATEX*)：沒有緩衝時回所需大小，否則回複製的位元組數
                    const auto& f=s.windows.at(hwnd).audio_format;
                    if(!lp){result=f.size();break;}
                    const auto count=std::min<std::size_t>(f.size(),static_cast<std::size_t>(wp));
                    m.write(GuestAddress{lp},std::span(f.data(),count));result=count;break;}
                case 54:{ // GET_STATUS(wSize, CAPSTATUS*)
                    if(!lp || !wp){break;}
                    const std::size_t size=x86_?76U:80U;
                    std::vector<std::uint8_t> status(size,0);
                    const auto put=[&](std::size_t at,std::uint32_t v){for(std::size_t b=0;b<4;++b)status[at+b]=static_cast<std::uint8_t>(v>>(8*b));};
                    put(28,1); // fUsingDefaultPalette
                    put(32,co_await api("winmm.dll","waveInGetNumDevs",{})?1U:0U); // fAudioHardware
                    const auto file=scratch.text(s.windows.at(hwnd).capture_file);
                    put(36,file && static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{file}))!=0xffffffffU?1U:0U); // fCapFileExists
                    const auto count=std::min<std::size_t>(size,static_cast<std::size_t>(wp));
                    m.write(GuestAddress{lp},std::span(status.data(),count));result=1;break;}
                case 64:{ // SET_SEQUENCE_SETUP(wSize, CAPTUREPARMS*)
                    if(!lp || !wp){break;}
                    auto& parms=s.windows.at(hwnd).parms;
                    std::array<std::uint8_t,parms_size> copy=parms;
                    m.read(GuestAddress{lp},std::span(copy.data(),std::min<std::size_t>(parms_size,static_cast<std::size_t>(wp))));
                    parms=copy;result=1;break;}
                case 65:{ // GET_SEQUENCE_SETUP(wSize, CAPTUREPARMS*)
                    if(!lp || !wp){break;}
                    const auto parms=s.windows.at(hwnd).parms;
                    m.write(GuestAddress{lp},std::span(parms.data(),std::min<std::size_t>(parms_size,static_cast<std::size_t>(wp))));result=1;break;}
                case 68:case 69:result=1;break; // STOP、ABORT：沒有進行中的擷取
                default:
                    // 1 GET_CAPSTREAMPTR、10～14 驅動程式、25 SAVEDIB、30 EDIT_COPY、41～46 視訊格式與對話方塊、50～55 預覽／覆疊／縮放／捲動、
                    // 60～63 擷取、70～72 單張、80～84 調色盤：沒有已連線的擷取驅動程式。
                    result=0;break;
                }
            }
        }
    }catch(const MemoryFault&){result=0;}
    catch(const std::bad_alloc&){result=0;}
    catch(const std::out_of_range&){result=0;}
    call.return_to(gs,result);
    co_return std::nullopt;
    });
}
}
