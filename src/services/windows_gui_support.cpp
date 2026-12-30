#include "gui_message_contract.hpp"
#include "dwm_thumbnails.hpp"
#include "ansi_codepage.hpp"
#include "gui_window_menu.hpp"
#include "gui_message_metadata.hpp"
#include "gui_cursor_bounds.hpp"
#include "gui_paint_region.hpp"
#include "gui_visible_region.hpp"
#include "window_class_name.hpp"
#include "shared_window_order.hpp"
#include "x64arm/windows_services.hpp"
#include "windows_icm_store.hpp"
#include "windows_display_scale.h"
#include "x64arm/windows_icon.hpp"
#include "windows_slist.hpp"
#include "resource_directory.hpp"
#include "resource_language.hpp"
#include "windows_locale_data.hpp"
#include "x64arm/windows_userdraw.hpp"
#include "x64arm/windows_geometry.hpp"
#include "x64arm/windows_window_state.hpp"
#include "x64arm/windows_gui_abi.hpp"
#include "x64arm/unicode.hpp"
#include "directmusic_interfaces.hpp"
#include "wic_interfaces.hpp"
#include "dsound_interfaces.hpp"
#include "xaudio_interfaces.hpp"
#include "wasapi_interfaces.hpp"
#include "gui_lifecycle_trace.hpp"
#include "dinput_interfaces.hpp"
#include "dxdiag_interfaces.hpp"
#include "comsvcs_interfaces.hpp"
#include "sti_interfaces.hpp"
#include "msctf_interfaces.hpp"
#include "gui_timing_layout.h"
#include "x64arm/raster_surface.hpp"
#include "x64arm/windows_transform.hpp"
#include <atomic>
#include <cstdio>
#include <algorithm>
#include <bit>
#include <limits>

namespace x64arm {
#include "windows_gui_timing.inc"
#include "windows_dwm_timing.inc"
// 目前執行緒的鍵盤配置名稱（KLID，8 位十六進位）；user32 GetKeyboardLayoutName 與主控台 GetConsoleKeyboardLayoutName 共用。
std::u16string WindowsServices::keyboard_layout_name(){
    auto selected=selected_keyboard_layout(threads_.current);
    if(!selected){selected=0x04090409;if(native_gui_)for(const auto& method:native_input_methods())if(method.current){selected=method.layout;break;}}
    std::uint32_t layout=static_cast<std::uint32_t>(((selected>>16)&0xffffU)==(selected&0xffffU)?selected&0xffffU:selected);
    for(const auto& item:gui_.loaded_keyboard_layouts)if(item.first==selected){layout=item.second;break;}
    std::u16string name(8,u'0');for(unsigned i=0;i<8;++i)name[7-i]=u"0123456789ABCDEF"[(layout>>(i*4))&15];
    return name;
}
std::uint32_t WindowsServices::system_metric(const GuestMemory& memory,std::uint32_t index,std::uint32_t dpi) {
    switch(index){
    case 0:case 1:{const auto area=gui_screen_area();return static_cast<std::uint32_t>(index==0?area[2]-area[0]:area[3]-area[1]);}
    case 76:case 77:case 78:case 79:{
        // SM_*VIRTUALSCREEN 為全部顯示器的聯集；主螢幕左側或上方的螢幕使左上角為負值。
        const auto bounds=gui_virtual_screen_bounds(gui_monitors());
        return static_cast<std::uint32_t>(index==76?bounds[0]:index==77?bounds[1]:index==78?bounds[2]-bounds[0]:bounds[3]-bounds[1]);
    }
    case 23:return gui_timing(memory,X64ARM_GUI_MOUSE_SWAP_OFFSET/4); // SM_SWAPBUTTON
    case 80:return static_cast<std::uint32_t>(gui_monitors().size());
    case 81:return 1;
    case 16:case 17:{const auto area=gui_work_area();return static_cast<std::uint32_t>(index==16?area[2]-area[0]:area[3]-area[1]);}
    case 56:return gui_.minimized_metrics[3];
    case 47:case 48:case 57:case 58:{
        const bool horizontal=index==47 || index==57;
        // MINIMIZEDMETRICS.iWidth 與 NONCLIENTMETRICS.iCaptionHeight 各加六個圖框像素。
        const auto size=6ULL+(horizontal?gui_.minimized_metrics[0]:24U);
        const auto gap=index==47?gui_.minimized_metrics[1]:index==48?gui_.minimized_metrics[2]:0U;
        return gui_scale_metric(static_cast<std::uint32_t>(std::min<std::uint64_t>(size+gap,INT32_MAX)),dpi);
    }
    case 68:return gui_scale_signed_metric(gui_.mouse_drag_width,dpi);
    case 69:return gui_scale_signed_metric(gui_.mouse_drag_height,dpi);
    case 36:case 37:return gui_scale_metric(4,dpi);
    default:return gui_system_metric(index,dpi);
    }
}

std::span<const WindowsServiceDescriptor> gui_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"shlwapi.dll","#395",4},{"shlwapi.dll","#397",4},
        {"shlwapi.dll","#416",5},{"shlwapi.dll","#417",5},
        {"user32.dll","WinHelpA",4},{"user32.dll","WinHelpW",4},
        {"hhctrl.ocx","HtmlHelpA",4},{"hhctrl.ocx","HtmlHelpW",4},
        {"user32.dll","DefFrameProcA",5},{"user32.dll","DefFrameProcW",5},
        {"user32.dll","DefMDIChildProcA",4},{"user32.dll","DefMDIChildProcW",4},
        {"user32.dll","CreateMDIWindowA",10},{"user32.dll","CreateMDIWindowW",10},
        {"user32.dll","TranslateMDISysAccel",2},{"user32.dll","ScrollChildren",4},{"user32.dll","CalcChildScroll",2},
        {"user32.dll","IsWindowUnicode",1},{"user32.dll","GetNextDlgTabItem",3},{"user32.dll","GetNextDlgGroupItem",3},
        {"dwmapi.dll","DwmIsCompositionEnabled",1},{"dwmapi.dll","DwmEnableComposition",1},
        {"dwmapi.dll","DwmExtendFrameIntoClientArea",2},{"dwmapi.dll","DwmEnableBlurBehindWindow",2},
        {"dwmapi.dll","DwmRegisterThumbnail",3},{"dwmapi.dll","DwmUnregisterThumbnail",1},
        {"dwmapi.dll","DwmUpdateThumbnailProperties",2},{"dwmapi.dll","DwmQueryThumbnailSourceSize",2},
        {"dwmapi.dll","DwmSetWindowAttribute",4},{"dwmapi.dll","DwmGetWindowAttribute",4},
        {"dwmapi.dll","DwmSetIconicThumbnail",3,0,0,4},{"dwmapi.dll","DwmInvalidateIconicBitmaps",1},
        {"dwmapi.dll","DwmSetIconicLivePreviewBitmap",4,0,0,8},
        {"dwmapi.dll","DwmDefWindowProc",5},{"dwmapi.dll","DwmGetCompositionTimingInfo",2},{"dwmapi.dll","DwmFlush",0},
        {"dwmapi.dll","DwmGetColorizationColor",2},{"dwmapi.dll","DwmEnableMMCSS",1},{"dwmapi.dll","DwmGetTransportAttributes",3},{"dwmapi.dll","DwmShowContact",2},
        {"dwmapi.dll","DwmAttachMilContent",1},{"dwmapi.dll","DwmDetachMilContent",1},{"dwmapi.dll","DwmGetGraphicsStreamClient",2},{"dwmapi.dll","DwmGetGraphicsStreamTransformHint",2},{"dwmapi.dll","DwmSetPresentParameters",2},{"dwmapi.dll","DwmSetDxFrameDuration",2,0,0,0x2},{"dwmapi.dll","DwmModifyPreviousDxFrameDuration",3,0,0,0x6},
        {"dwmapi.dll","#127",1},{"dwmapi.dll","#131",2,0,0,2},
        {"user32.dll","RegisterTouchWindow",2},{"user32.dll","UnregisterTouchWindow",1},{"user32.dll","IsTouchWindow",2},
        {"user32.dll","GetTouchInputInfo",4},{"user32.dll","CloseTouchInputHandle",1},
        
        
        
        
        
        {"kernel32.dll","InterlockedFlushSList",1},{"kernel32.dll","InterlockedPushEntrySList",2},{"kernel32.dll","InterlockedPushListSListEx",4},{"kernel32.dll","InterlockedPushListSList",4},{"kernel32.dll","InterlockedPopEntrySList",1},{"kernel32.dll","QueryDepthSList",1},{"kernel32.dll","InitializeSListHead",1}, {"kernel32.dll","FindResourceA",3},{"kernel32.dll","FindResourceExA",4},{"kernel32.dll","FindResourceExW",4},{"kernel32.dll","FindResourceW",3},
        {"kernel32.dll","LoadResource",2},{"kernel32.dll","LockResource",1},{"kernel32.dll","SizeofResource",2},
        {"kernel32.dll","MulDiv",3},
        {"ole32.dll","CoInitialize",1},{"ole32.dll","CoInitializeEx",2},{"ole32.dll","CoUninitialize",0},{"ole32.dll","CoCreateInstance",5,0,0,4},{"ole32.dll","CoGetClassObject",5,0,0,2},
        {"comctl32.dll","PropertySheetA",1},{"comctl32.dll","PropertySheetW",1},
        {"comctl32.dll","InitCommonControls",0},{"comctl32.dll","InitCommonControlsEx",1},
        {"user32.dll","DialogBoxParamA",5},{"user32.dll","DialogBoxParamW",5},{"user32.dll","EndDialog",2},
        {"user32.dll","DialogBoxIndirectParamAorW",6},{"user32.dll","CreateDialogIndirectParamAorW",6},
        {"user32.dll","DialogBoxIndirectParamA",5},{"user32.dll","DialogBoxIndirectParamW",5},{"user32.dll","CreateDialogIndirectParamA",5},{"user32.dll","CreateDialogIndirectParamW",5},
        {"user32.dll","MessageBoxA",4},{"user32.dll","MessageBoxW",4},
        {"user32.dll","MessageBoxIndirectA",1},{"user32.dll","MessageBoxIndirectW",1},{"user32.dll","MessageBeep",1},
        {"user32.dll","MessageBoxTimeoutA",6,0,0,0x38},{"user32.dll","MessageBoxTimeoutW",6,0,0,0x38},
        {"comctl32.dll","MakeDragList",1},{"comctl32.dll","LBItemFromPt",3,2,0,4},{"comctl32.dll","DrawInsert",3},
        {"ole32.dll","OleDuplicateData",3},
        {"shell32.dll","DragAcceptFiles",2},{"user32.dll","ClipCursor",1},{"user32.dll","GetClipCursor",1},{"user32.dll","AttachThreadInput",3},{"user32.dll","GetScrollPos",2},{"shell32.dll","DragQueryFileA",4},{"shell32.dll","DragQueryFileAorW",6},{"shell32.dll","DragQueryFileW",4},{"shell32.dll","DragQueryPoint",2},{"shell32.dll","DragFinish",1},
        {"kernel32.dll","GlobalAlloc",2},{"kernel32.dll","GlobalFree",1},{"kernel32.dll","GlobalLock",1},{"kernel32.dll","GlobalUnlock",1},
        {"kernel32.dll","GlobalSize",1},{"kernel32.dll","GlobalFlags",1},{"kernel32.dll","GlobalHandle",1},
        {"kernel32.dll","GlobalReAlloc",3},
        {"user32.dll","GetClipboardSequenceNumber",0},{"user32.dll","GetOpenClipboardWindow",0},
        {"user32.dll","CountClipboardFormats",0},{"user32.dll","EnumClipboardFormats",1},{"user32.dll","GetUpdatedClipboardFormats",3},
        {"user32.dll","GetClipboardFormatNameA",3},{"user32.dll","GetClipboardFormatNameW",3},{"user32.dll","GetPriorityClipboardFormat",2},
        {"user32.dll","AddClipboardFormatListener",1},{"user32.dll","RemoveClipboardFormatListener",1},
        {"user32.dll","GetClipboardViewer",0},{"user32.dll","SetClipboardViewer",1},{"user32.dll","ChangeClipboardChain",2},
        {"user32.dll","UserHandleGrantAccess",3},{"user32.dll","OpenClipboard",1},{"win32u.dll","NtUserOpenClipboard",2},{"user32.dll","CloseClipboard",0},{"user32.dll","EmptyClipboard",0},
        {"user32.dll","SetClipboardData",2},{"user32.dll","GetClipboardData",1},{"user32.dll","GetClipboardOwner",0},
        {"user32.dll","IsClipboardFormatAvailable",1},{"user32.dll","RegisterClipboardFormatA",1},{"user32.dll","RegisterClipboardFormatW",1},
        {"kernel32.dll","GlobalMemoryStatus",1},{"kernel32.dll","GlobalMemoryStatusEx",1},
        {"kernel32.dll","GetThreadTimes",5},{"kernel32.dll","GetProcessTimes",5},{"kernel32.dll","QueryProcessCycleTime",2},{"user32.dll","GetCursorPos",1},{"user32.dll","GetPhysicalCursorPos",1},{"user32.dll","SetPhysicalCursorPos",2},{"user32.dll","SetCursorPos",2},{"user32.dll","GetCursorInfo",1},{"win32u.dll","NtUserGetCursorInfo",1},{"user32.dll","GetCursor",0},
        {"win32u.dll","NtUserSetProcessDefaultLayout",1},{"win32u.dll","NtUserGetProcessDefaultLayout",1},
        {"user32.dll","SetProcessDefaultLayout",1},{"user32.dll","GetProcessDefaultLayout",1},
        {"user32.dll","LoadImageA",6},{"user32.dll","LoadImageW",6},
        {"user32.dll","DisableProcessWindowsGhosting",0},
        {"win32u.dll","NtUserShutdownBlockReasonCreate",3,0,0,0x4},
        {"user32.dll","ShutdownBlockReasonCreate",2},{"user32.dll","ShutdownBlockReasonQuery",3},{"user32.dll","ShutdownBlockReasonDestroy",1},
        {"user32.dll","InSendMessage",0},{"user32.dll","InSendMessageEx",1},{"user32.dll","ReplyMessage",1},
        {"user32.dll","GetWindowDisplayAffinity",2},{"user32.dll","SetWindowDisplayAffinity",2,0,0,0x2},
        {"user32.dll","GetClassLongA",2},{"user32.dll","GetClassLongW",2},{"user32.dll","SetClassLongA",3},{"user32.dll","SetClassLongW",3},
        {"user32.dll","GetClassLongPtrA",2},{"user32.dll","GetClassLongPtrW",2},{"user32.dll","SetClassLongPtrA",3},{"user32.dll","SetClassLongPtrW",3},
        {"user32.dll","GetClassWord",2},{"user32.dll","SetClassWord",3},
        {"user32.dll","GetClassNameA",3},{"user32.dll","GetClassNameW",3},{"user32.dll","RealGetWindowClassA",3},{"user32.dll","RealGetWindowClassW",3},{"user32.dll","RealGetWindowClass",3},{"win32u.dll","NtUserGetClassName",3},
        {"user32.dll","SetTimer",4},{"user32.dll","SetCoalescableTimer",5},{"user32.dll","KillTimer",2},{"user32.dll","SetSystemTimer",4},{"win32u.dll","NtUserSetSystemTimer",3},{"user32.dll","KillSystemTimer",2},{"user32.dll","GetQueueStatus",1},{"user32.dll","MsgWaitForMultipleObjects",5},{"user32.dll","MsgWaitForMultipleObjectsEx",5},
        {"user32.dll","GetKeyboardLayout",1},{"user32.dll","GetKeyboardLayoutNameA",1},{"user32.dll","GetKeyboardLayoutNameW",1},{"user32.dll","GetKeyboardLayoutList",2},{"user32.dll","TrackMouseEvent",1},{"comctl32.dll","_TrackMouseEvent",1},{"user32.dll","GetAsyncKeyState",1},{"user32.dll","GetLastInputInfo",1},{"user32.dll","GetKeyboardState",1},{"user32.dll","SetKeyboardState",1},
        {"user32.dll","CreateCaret",4},{"user32.dll","DestroyCaret",0},{"user32.dll","ShowCaret",1},{"user32.dll","HideCaret",1},{"user32.dll","SetCaretPos",2},{"user32.dll","GetCaretPos",1},
        {"internal-scroll","SetScrollInfo",4},{"internal-scroll","GetScrollInfo",3},
        {"internal-scroll","GetScrollPos",2},{"internal-scroll","GetScrollBarInfo",3},
        {"user32.dll","SetScrollInfo",4},{"user32.dll","GetScrollInfo",3},{"user32.dll","GetScrollBarInfo",3},{"user32.dll","SetCursor",1},{"user32.dll","ShowCursor",1},
        {"user32.dll","GetCapture",0},{"user32.dll","SetCapture",1},{"user32.dll","ReleaseCapture",0},
        {"user32.dll","CreateDialogParamA",5},{"user32.dll","CreateDialogParamW",5},
        {"user32.dll","DefDlgProcA",4},{"user32.dll","DefDlgProcW",4},{"user32.dll","IsDialogMessageA",2},{"user32.dll","IsDialogMessageW",2},
        {"user32.dll","GetDlgItemInt",4},{"user32.dll","SetDlgItemInt",4},
        {"user32.dll","GetDlgCtrlID",1},{"user32.dll","GetDlgItem",2},{"user32.dll","SendDlgItemMessageA",5},{"user32.dll","SendDlgItemMessageW",5},
        {"user32.dll","EnumWindows",2},{"user32.dll","EnumChildWindows",3},{"user32.dll","EnumThreadWindows",3},
        {"user32.dll","SetDlgItemTextA",3},{"user32.dll","SetDlgItemTextW",3},{"user32.dll","GetDlgItemTextA",4},{"user32.dll","GetDlgItemTextW",4},
        {"user32.dll","CheckDlgButton",3},{"user32.dll","CheckRadioButton",4},{"user32.dll","IsDlgButtonChecked",2},
        {"user32.dll","GetWindowTextA",3},{"user32.dll","GetWindowTextW",3},{"user32.dll","GetWindowTextLengthA",1},{"user32.dll","GetWindowTextLengthW",1},
        {"user32.dll","SetWindowTextA",2},{"user32.dll","SetWindowTextW",2},
        {"user32.dll","GetWindowRect",2},{"user32.dll","GetDesktopWindow",0},
        {"user32.dll","GetShellWindow",0},{"user32.dll","SetShellWindow",1},{"user32.dll","SetShellWindowEx",2},{"user32.dll","GetWindowInfo",2},
        {"user32.dll","LogicalToPhysicalPoint",2},{"user32.dll","PhysicalToLogicalPoint",2},{"user32.dll","LogicalToPhysicalPointForPerMonitorDPI",2},{"user32.dll","PhysicalToLogicalPointForPerMonitorDPI",2},{"user32.dll","MapDialogRect",2},
        {"user32.dll","MapWindowPoints",4},{"user32.dll","MoveWindow",6},{"user32.dll","SetWindowPos",7},{"user32.dll","OffsetRect",3},{"user32.dll","ScreenToClient",2},{"user32.dll","ClientToScreen",2},
        {"win32u.dll","NtUserDeferWindowPosAndBand",10},{"win32u.dll","NtUserEndDeferWindowPosEx",2},
        {"user32.dll","BeginDeferWindowPos",1},{"user32.dll","DeferWindowPos",8},{"user32.dll","EndDeferWindowPos",1},
        {"user32.dll","EnableWindow",2},{"user32.dll","IsWindowEnabled",1},{"user32.dll","IsWindow",1},{"user32.dll","IsWindowVisible",1},{"user32.dll","IsIconic",1},{"user32.dll","IsZoomed",1},
        {"user32.dll","GetAncestor",2,0,0,0x2},{"user32.dll","GetParent",1},{"user32.dll","SetParent",2},{"user32.dll","IsChild",2},{"user32.dll","SetFocus",1},{"user32.dll","GetFocus",0},
        {"user32.dll","FindWindowExA",4},{"user32.dll","FindWindowExW",4},{"user32.dll","FindWindowA",2},{"user32.dll","FindWindowW",2},{"win32u.dll","NtUserFindWindowEx",5},
        {"user32.dll","GetForegroundWindow",0},{"user32.dll","GetActiveWindow",0},{"user32.dll","GetLastActivePopup",1},{"user32.dll","SetForegroundWindow",1},{"user32.dll","SetActiveWindow",1},
        {"user32.dll","LoadIconA",2},{"user32.dll","LoadIconW",2},{"user32.dll","DestroyIcon",1},{"user32.dll","DestroyCursor",1},{"win32u.dll","NtUserDestroyCursor",2},
        {"user32.dll","CreateIconIndirect",1},{"user32.dll","CopyIcon",1},{"user32.dll","GetIconInfo",2},
        {"user32.dll","BringWindowToTop",1},{"user32.dll","WindowFromDC",1},{"user32.dll","GetDC",1},{"user32.dll","GetDCEx",3},{"user32.dll","GetWindowDC",1},{"user32.dll","ReleaseDC",2},{"user32.dll","GetSysColor",1},{"user32.dll","GetSysColorBrush",1},
        {"user32.dll","GetDoubleClickTime",0},{"user32.dll","SetDoubleClickTime",1},{"user32.dll","GetCaretBlinkTime",0},{"user32.dll","SetCaretBlinkTime",1},{"user32.dll","GetMessageTime",0},{"user32.dll","GetMessagePos",0},{"user32.dll","GetMessageExtraInfo",0},{"user32.dll","SetMessageExtraInfo",1},
        {"win32u.dll","NtUserGetWindowProcessHandle",2,0,0,0x2},
        {"user32.dll","GetWindowThreadProcessId",2},{"user32.dll","GetGuiResources",2},{"user32.dll","SetAdditionalForegroundBoostProcesses",3,0,0,0x2},
        // win32u 系統呼叫層名稱：參數與 user32 版本相同（HWND, count, HANDLE*），共用同一處理。
        {"win32u.dll","NtUserSetAdditionalForegroundBoostProcesses",3,0,0,0x2},
        {"win32u.dll","NtUserGetAtomName",2},{"win32u.dll","NtUserGetClipboardFormatName",3},{"win32u.dll","NtUserRegisterWindowMessage",1},{"user32.dll","RegisterWindowMessageA",1},{"user32.dll","RegisterWindowMessageW",1},
        {"gdi32.dll","GetCharWidth32A",4},{"gdi32.dll","GetCharWidth32W",4},
        {"gdi32.dll","GetCharABCWidthsFloatA",4},{"gdi32.dll","GetCharABCWidthsFloatW",4},
        {"gdi32.dll","GetObjectA",3},{"gdi32.dll","GetObjectW",3},{"win32u.dll","NtGdiExtGetObjectW",3,0,0,2},
        {"gdi32.dll","CreateFontA",14},{"gdi32.dll","CreateFontW",14},{"gdi32.dll","CreateFontIndirectA",1},{"gdi32.dll","CreateFontIndirectW",1},
        {"win32u.dll","NtGdiGetTextExtent",5,0,0,0x14},{"win32u.dll","NtGdiGetTextExtentExW",8,0,0,0x8c},
        {"gdi32.dll","GetTextExtentPoint32A",4},{"gdi32.dll","GetTextExtentPoint32W",4},
        {"gdi32.dll","GetTextExtentPointA",4},{"gdi32.dll","GetTextExtentPointW",4},
        {"gdi32.dll","GetTextExtentExPointA",7},{"gdi32.dll","GetTextExtentExPointW",7},
        {"gdi32.dll","GetTextMetricsA",2},{"gdi32.dll","GetTextMetricsW",2}
    };return table;
}
namespace {
std::int32_t s32(std::uint64_t v){return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(v));}
std::optional<std::uint64_t> resource_key(const GuestMemory& memory,std::uint64_t key,bool wide) {
    if(key<=65535 || memory.load(GuestAddress{key},wide?16:8)!='#')return key;
    const auto text=wide?read_utf16(memory,GuestAddress{key}):ansi_to_utf16_lossy(read_ansi(memory,key));
    std::size_t at=1;
    while(at<text.size() && text[at]<=u' ')++at;
    const bool negative=at<text.size() && text[at]==u'-';
    if(negative || (at<text.size() && text[at]==u'+'))++at;
    std::uint32_t value=0;
    while(at<text.size() && text[at]>=u'0' && text[at]<=u'9')value=value*10+(text[at++]-u'0');
    if(negative)value=0U-value;
    if(value>65535)return {};
    return value;
}
}
bool resource_name_matches(const GuestMemory& memory,std::uint64_t root,std::uint64_t extent,std::uint32_t entry,std::uint64_t requested,bool wide){
    if(!(entry&0x80000000U))return requested<=65535 && entry==requested;
    if(requested<=65535)return false;
    const auto check=[&](std::uint64_t offset,std::uint64_t length){if(offset>extent || length>extent-offset)throw HostCallFault("資源目錄超出 PE 範圍");};
    const auto offset=entry&0x7fffffffU;check(offset,2);const auto length=memory.load(GuestAddress{root+offset},16);check(offset+2,length*2);std::u16string text;
    for(std::uint64_t i=0;i<length;++i)text.push_back(static_cast<char16_t>(memory.load(GuestAddress{root+offset+2+i*2},16)));
    const auto query=wide?read_utf16(memory,GuestAddress{requested}):ansi_to_utf16_lossy(read_ansi(memory,requested));
    return std::equal(text.begin(),text.end(),query.begin(),query.end(),[](char16_t a,char16_t b){
        return unicode_case_unit(a,true)==unicode_case_unit(b,true);
    });
}
namespace {
// 內部產碼可能沒有 PE 標頭，客體也能在載入後改寫 e_lfanew。
// 在讀取 Optional Header 與資料目錄前先核對所屬映像，不能跨到相鄰映射。
std::pair<std::uint64_t,std::uint64_t> resource_range(const GuestMemory& memory,std::uint64_t base,std::uint64_t size){
    if(size<256 || size>UINT64_MAX-base)return {};
    const auto offset=memory.load(GuestAddress{base+60},32)+24;
    if(offset>size-2)return {};
    const auto optional=base+offset;
    const auto magic=memory.load(GuestAddress{optional},16);
    if(magic!=0x10b && magic!=0x20b)return {};
    const auto directory=magic==0x10b?112U:128U;
    if(size-offset<directory+8)return {};
    const auto rva=memory.load(GuestAddress{optional+directory},32),extent=memory.load(GuestAddress{optional+directory+4},32);
    if(!rva || rva>size || extent>size-rva || extent<16)return {};
    return {base+rva,extent};
}
}
ResourceLookup find_resource_entry(const GuestMemory& memory,std::uint64_t base,std::uint64_t size,std::span<const std::uint64_t> keys,bool wide){
    ResourceLookup lookup;
    const auto [root,extent]=resource_range(memory,base,size);
    if(!extent)return lookup;
    const auto check=[&](std::uint64_t offset,std::uint64_t length){if(offset>extent || length>extent-offset)throw HostCallFault("資源目錄超出 PE 範圍");};
    lookup.present=true;lookup.root=root;lookup.address=lookup.root;lookup.directory=true;
    std::uint64_t offset=0;
    for(const auto key:keys){
        if(!lookup.directory)return lookup;
        check(offset,16);const auto count=memory.load(GuestAddress{lookup.root+offset+12},16)+memory.load(GuestAddress{lookup.root+offset+14},16);check(offset+16,count*8);
        bool found=false;
        for(std::uint64_t i=0;i<count && !found;++i){
            const auto at=lookup.root+offset+16+i*8;const auto name=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));
            if(lookup.depth==2?name!=key:!resource_name_matches(memory,lookup.root,extent,name,key,wide))continue;
            const auto next=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32));
            lookup.directory=(next&0x80000000U)!=0;offset=next&0x7fffffffU;check(offset,16);lookup.address=lookup.root+offset;found=true;
        }
        if(!found)return lookup;
        ++lookup.depth;
    }
    return lookup;
}
std::uint64_t WindowsServices::gui_resource(const GuestMemory& memory,std::uint64_t module,std::uint64_t name,std::uint64_t type,bool wide,bool first,int language) const {
    const auto* image=resource_image(module?module:runtime_.image.base);if(!image || image->size<256)return 0;
    const auto base=image->base,size=image->size;
    const auto [root,extent]=resource_range(memory,base,size);
    if(!extent)return 0;
    const auto check=[&](std::uint64_t offset,std::uint64_t length){if(offset>extent || length>extent-offset)throw HostCallFault("資源目錄超出 PE 範圍");};
    const auto match=[&](std::uint32_t entry,std::uint64_t requested){return resource_name_matches(memory,root,extent,entry,requested,wide);};
    std::uint64_t offset=0;
    for(unsigned level=0;level<3;++level){
        check(offset,16);const auto count=memory.load(GuestAddress{root+offset+12},16)+memory.load(GuestAddress{root+offset+14},16);check(offset+16,count*8);bool found=false;
        for(std::uint64_t i=0;i<count;++i){
            const auto at=root+offset+16+i*8;const auto key=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));
            if(level<2 && !(level==1 && first) && !match(key,level==0?type:name))continue;
            if(level==2 && language>=0 && key!=static_cast<std::uint32_t>(language))continue;
            const auto next=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32));
            if(level==2){if(next&0x80000000U)return 0;check(next,16);const auto rva=memory.load(GuestAddress{root+next},32),length=memory.load(GuestAddress{root+next+4},32);if(rva>size || length>size-rva)return 0;return root+next;}
            if(!(next&0x80000000U))return 0;offset=next&0x7fffffffU;found=true;break;
        }
        if(!found)return 0;
    }
    return 0;
}
#include "gui_window_position.inc"
// 游標控制代碼對應的圖示：自訂游標、SetSystemCursor 取代的系統游標，或交給原生後台的系統游標識別（寫入 system）。
const GuiIcon* WindowsServices::resolve_gui_cursor(std::uint64_t handle,GuiIcon& system) const {
    if(const auto found=gui_.icons.find(handle);found!=gui_.icons.end())return found->second.is_icon?nullptr:&found->second;
    if(handle<0xd000 || !gui_system_cursor_id(handle-0xd000))return nullptr;
    const auto id=static_cast<std::uint32_t>(handle-0xd000);
    if(const auto replaced=gui_.system_cursors.find(id);replaced!=gui_.system_cursors.end())return &replaced->second;
    system=GuiIcon{};system.is_icon=false;system.system=id;return &system;
}
void WindowsServices::release_cursor_frames(std::uint64_t cursor){
    bool redisplay=false;
    for(auto it=gui_.cursor_frames.begin();it!=gui_.cursor_frames.end();){
        if(it->first.first!=cursor){++it;continue;}
        const auto frame=it->second;
        for(auto& [id,thread]:threads_.items)if(thread.keyboard_queue.cursor==frame)thread.keyboard_queue.cursor=0;
        redisplay|=gui_.cursor==frame;
        gui_.icons.erase(frame);
        it=gui_.cursor_frames.erase(it);
    }
    if(redisplay)present_gui_cursor();
}
// 依目前游標（含動畫幀）重新設定原生游標：系統游標被取代或還原、拖放結束還原游標時共用。
void WindowsServices::present_gui_cursor(){
    const auto active=gui_.windows.find(gui_.active);
    const auto owner=active==gui_.windows.end()?1:active->second.thread;
    if(threads_.items.contains(owner)){
        const auto& queue=threads_.input_queue(owner);
        if(gui_.cursor!=queue.cursor){gui_.cursor_animation_start=runtime_.clock_ticks;gui_.cursor_animation_step=0;}
        gui_.cursor=queue.cursor;gui_.cursor_count=queue.cursor_count;
    }
    if(!native_gui_ || !interactive_station())return;
    GuiIcon system;const GuiIcon* icon=gui_.cursor?resolve_gui_cursor(gui_.cursor,system):nullptr;
    if(icon && !icon->animation_sequence.empty()){
        const auto step=icon_animation_step(*icon,runtime_.clock_ticks>=gui_.cursor_animation_start?runtime_.clock_ticks-gui_.cursor_animation_start:0);
        icon=&icon->animation_frames.at(icon->animation_sequence[step]);gui_.cursor_animation_step=step;
    }
    (void)native_gui_->set_cursor(icon,gui_.cursor_count>=0 && icon);
}
std::uint64_t WindowsServices::load_gui_icon(GuestMemory& memory,std::uint64_t instance,std::uint64_t name,bool wide,std::uint32_t width,std::uint32_t height,bool intrinsic,bool first,bool cursor,std::uint32_t flags,bool prefer_larger){
    const auto fail=[&](std::uint32_t error){last_error_=error;return UINT64_C(0);};
    if(width>4096 || height>4096)return fail(87);
    try {
        if(cursor && !instance && name<=65535){
            return gui_system_cursor_id(name)?0xd000+name:fail(1814);
        }
        if(!cursor && !instance && name>=32512 && name<=32518){
#ifndef __APPLE__
            // 可攜 headless 核心沿用既有系統圖示識別值；實際 native 圖示解碼由 macOS adapter 提供。
            return store_gui_icon(GuiIcon{{},width?width:32,height?height:32,static_cast<std::uint32_t>(name)},flags);
#else
            static constexpr std::array<std::uint32_t,7> stock{2,80,23,78,79,2,77};auto icon=native_stock_icon(stock[static_cast<std::size_t>(name-32512)],width?width:32);if(!icon)return fail(50);icon->system=static_cast<std::uint32_t>(name);resize_icon(*icon,width?width:32,height?height:32,(flags&1)!=0);return store_gui_icon(std::move(*icon),flags);
#endif
        }
        const auto store_resource=[&](GuiIcon icon,std::uint64_t entry){
            icon.resource_instance=resource_image(entry,true)->base;
            if(name<=65535)icon.resource_name_id=static_cast<std::uint32_t>(name);
            else icon.resource_name=wide?read_utf16(memory,GuestAddress{name}):ansi_to_utf16_lossy(read_ansi(memory,name));
            return store_gui_icon(std::move(icon),flags);
        };
        const auto group=gui_resource(memory,instance,name,cursor?12:14,wide,first);
        if(!group){
            const auto animated=gui_resource(memory,instance,name,cursor?21:22,wide,first);if(!animated)return fail(1814);
            const auto length=memory.load(GuestAddress{animated+4},32);if(length>64*1024*1024)return fail(8);std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
            memory.read(GuestAddress{resource_image(animated,true)->base+memory.load(GuestAddress{animated},32)},bytes);
            return store_resource(decode_icon_file(bytes,cursor,width,height,flags,prefer_larger),animated);
        }
        const auto size=memory.load(GuestAddress{group+4},32);if(size>65536)return fail(1814);std::vector<std::uint8_t> directory(static_cast<std::size_t>(size));
        memory.read(GuestAddress{resource_image(group,true)->base+memory.load(GuestAddress{group},32)},directory);
        auto choice=choose_icon(directory,cursor,false,width,height,(flags&1)!=0,prefer_larger);
        if(intrinsic && !width && !height){
            const auto w=cursor?directory.at(6)+(std::uint32_t{directory.at(7)}<<8):directory.at(6)?directory[6]:256U;
            const auto h=cursor?(directory.at(8)+(std::uint32_t{directory.at(9)}<<8))/2:directory.at(7)?directory[7]:256U;
            choice=choose_icon(directory,cursor,false,w,h,(flags&1)!=0);
        }
        const auto entry=gui_resource(memory,instance,choice.id,cursor?1:3,true);if(!entry)return fail(1814);
        const auto length=memory.load(GuestAddress{entry+4},32);if(length>16*1024*1024)return fail(8);std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
        memory.read(GuestAddress{resource_image(entry,true)->base+memory.load(GuestAddress{entry},32)},bytes);
        auto icon=decode_icon_resource(bytes,!cursor,width?width:intrinsic?choice.width:32,height?height:intrinsic?choice.height:32,flags);
        return store_resource(std::move(icon),group);
    }catch(const std::invalid_argument&){return fail(193);}catch(const std::bad_alloc&){return fail(8);}
}
std::pair<std::map<std::uint64_t,GuiSentMessage>::iterator,std::size_t> WindowsServices::active_gui_sent_message(std::uint64_t* text_token){
    // 由內而外找本執行緒正在處理、且來自其他執行緒／程序（或已回覆）的傳送；同執行緒 SendMessage 不算。
    for(auto index=runtime_.callbacks.size();index-->0;){
        const auto& frame=runtime_.callbacks[index];
        auto token=frame.continuation==Continuation::GuiSentMessage?frame.value:0;
        if(frame.continuation==Continuation::GuiTextThunk){const auto text=gui_text_thunks_.find(frame.value);if(text!=gui_text_thunks_.end() && text->second.completion==Continuation::GuiSentMessage)token=text->second.value;}
        if(!token)continue;const auto sent=gui_.sent_messages.find(token);
        if(sent!=gui_.sent_messages.end() && sent->second.active && !sent->second.rpc && sent->second.receiver==threads_.current &&
           ((sent->second.sender && sent->second.sender!=threads_.current) || sent->second.remote_server || sent->second.done)){
            if(text_token && frame.continuation==Continuation::GuiTextThunk)*text_token=frame.value;
            return {sent,index};
        }
    }
    return {gui_.sent_messages.end(),runtime_.callbacks.size()};
}
std::optional<std::array<std::uint32_t,2>> WindowsServices::input_message_source(bool in_send_message){
    const auto& thread=threads_.items.at(threads_.current);
    const std::array<std::uint32_t,2> own{thread.message_source_device,thread.message_source_origin};
    const auto [sent,cross]=active_gui_sent_message();
    std::size_t local=runtime_.callbacks.size();
    for(auto index=runtime_.callbacks.size();index-->0;)if(runtime_.callbacks[index].gui_sent_message){local=index;break;}
    const bool sending=sent!=gui_.sent_messages.end() || local<runtime_.callbacks.size();
    // SendMessage 送入的訊息（含系統產生者）在返回前一律不可用。
    if(!in_send_message)return sending?std::array<std::uint32_t,2>{}:own;
    if(!sending)return own[0]?std::nullopt:std::optional{std::array<std::uint32_t,2>{}};
    // 最內層的傳送決定來源：跨執行緒取寄送端送出時的快照；同執行緒沿用送出前本執行緒的來源。
    if(sent!=gui_.sent_messages.end() && (local==runtime_.callbacks.size() || cross>local))return std::array<std::uint32_t,2>{sent->second.source_device,sent->second.source_origin};
    return own;
}
std::optional<std::uint32_t> WindowsServices::invoke_gui_support(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.family=="hhctrl.ocx" || service.symbol=="WinHelpA" || service.symbol=="WinHelpW" || (service.family=="shlwapi.dll" &&
       (service.symbol=="#395" || service.symbol=="#397" || service.symbol=="#416" || service.symbol=="#417")))return invoke_winhelp(state,memory,service);
    if(service.symbol.starts_with("DefFrameProc") || service.symbol.starts_with("DefMDIChildProc") ||
       service.symbol.starts_with("CreateMDIWindow") || service.symbol=="TranslateMDISysAccel" ||
       service.symbol=="ScrollChildren" || service.symbol=="CalcChildScroll")return invoke_mdi(state,memory,service);
    const auto input_connected=[&](std::uint64_t target){return gui_input_connected(threads_.current,target);};
    if(service.symbol=="CreateCaret" || service.symbol=="DestroyCaret" || service.symbol=="ShowCaret" || service.symbol=="HideCaret" || service.symbol=="GetCaretPos" || service.symbol=="SetCaretPos")return invoke_gui_caret(state,memory,service);

    if(service.symbol=="UserHandleGrantAccess")return invoke_job(state,memory,service);
    if(x86_ && service.symbol=="InterlockedPushListSList"){
        // Win32 fastcall：ECX、EDX 分別指向標頭與首項，堆疊上只有末項與筆數。
        const WindowsCall stack(state,memory,2);
        const auto previous=slist::push_list(memory,static_cast<std::uint32_t>(state.reg(Gpr::Rcx)),true,
            static_cast<std::uint32_t>(state.reg(Gpr::Rdx)),stack(0),static_cast<std::uint32_t>(stack(1)));
        stack.return_to(state,previous);
        return std::nullopt;
    }
    if(invoke_remote_gui(state,memory,service))return std::nullopt;
    if(service.family=="imm32.dll")return invoke_imm(state,memory,service);
    if(service.symbol.starts_with("PropertySheet"))return invoke_property_sheet(state,memory,service);
    if(service.symbol=="IsWindowUnicode" || service.symbol=="GetNextDlgTabItem" || service.symbol=="GetNextDlgGroupItem")return invoke_ui_helpers(state,memory,service);
    if(intercept_gui_cbt(state,memory,service))return std::nullopt;
    const WindowsCall arg(state,memory,service);auto symbol=service.symbol;
    if(symbol=="NtGdiExtGetObjectW")symbol="GetObjectW";

    if(symbol=="NtGdiGetTextExtent" || symbol=="NtGdiGetTextExtentExW"){
        const bool ex=symbol=="NtGdiGetTextExtentExW";
        const auto flags=arg(ex?7:4);
        if(flags>1){last_error_=87;arg.return_to(state,0);return std::nullopt;}
        if(flags==1)return invoke_fonts(state,memory,service);
        symbol=ex?"GetTextExtentExPointW":"GetTextExtentPoint32W";
    }
    const bool wide=symbol.ends_with('W');std::uint64_t result=0;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto read=[&](std::uint64_t p){return p?(wide?read_utf16(memory,GuestAddress{p}):ansi_to_utf16_lossy(read_ansi(memory,p))):std::u16string{};};
    const auto selected_font=[&](){const auto dc=gui_.contexts.find(arg(0));return gui_font(gui_,dc==gui_.contexts.end()?0xb011:dc->second.font);};
    const auto font_metrics=[&](const GuiFont& font){return native_gui_?native_gui_->font_metrics(font).value_or(fallback_font_metrics(font)):fallback_font_metrics(font);};
    const auto text_width=[&](const GuiFont& font,const std::u16string& text){const auto metrics=font_metrics(font);const auto fallback=static_cast<std::int32_t>(text.size())*metrics.average_width;return native_gui_?native_gui_->text_width(font,text).value_or(fallback):fallback;};
    const auto fail=[&](std::uint32_t error){last_error_=error;result=0;};
    const auto send=[&](const GuiMessage& msg)->bool{
        if(route_gui_send(state,memory,msg,wide))return true;
        if(!gui_.windows.contains(msg.window)){fail(1400);return false;}
        if(begin_gui_text_thunk(state,memory,msg,wide))return true;
        if(const auto value=default_gui_control(memory,msg,wide)){result=*value;return false;}
        const auto& w=gui_.windows.at(msg.window);const auto proc=w.procedure;
        if(proc){start_callbacks(state,memory,{{proc,{msg.window,msg.message,msg.wparam,msg.lparam}}},Continuation::ReturnCallback);return true;}
        return false;
    };
    if(symbol=="InSendMessage" || symbol=="InSendMessageEx" || symbol=="ReplyMessage"){
        std::uint64_t text_token=0;const auto active=active_gui_sent_message(&text_token).first;
        const auto flags=active==gui_.sent_messages.end()?0U:(active->second.kind==GuiSentMessage::Kind::Synchronous?1U:active->second.kind==GuiSentMessage::Kind::Notify?2U:4U)|(active->second.done?8U:0U);
        if(symbol=="ReplyMessage"){
            if(active!=gui_.sent_messages.end() && active->second.kind==GuiSentMessage::Kind::Synchronous){if(!active->second.done){
                auto reply=arg(0);
                if(!text_token)for(auto frame=runtime_.callbacks.rbegin();frame!=runtime_.callbacks.rend();++frame){
                    if(frame->continuation!=Continuation::GuiTextThunk)continue;const auto text=gui_text_thunks_.find(frame->value);if(text==gui_text_thunks_.end())continue;
                    const auto& message=text->second.message;const auto& original=active->second.message;
                    if(message.window==original.window && message.message==original.message && message.lparam==original.lparam)text_token=frame->value;
                }
                if(text_token){
                    std::vector<std::uint64_t> chain{text_token};
                    for(std::size_t depth=0;depth<128;++depth){const auto& parent=gui_text_thunks_.at(chain.back());std::uint64_t child=0;if(!parent.buffer)break;
                        for(const auto& frame:runtime_.callbacks){if(frame.continuation!=Continuation::GuiTextThunk || std::find(chain.begin(),chain.end(),frame.value)!=chain.end())continue;
                            const auto text=gui_text_thunks_.find(frame.value);if(text!=gui_text_thunks_.end() && text->second.message.window==parent.message.window && text->second.message.message==parent.message.message && text->second.message.lparam==parent.buffer){child=frame.value;break;}}
                        if(!child)break;chain.push_back(child);
                    }
                    for(auto token=chain.rbegin();token!=chain.rend();++token){CallbackFrame frame;frame.value=*token;frame.continuation=Continuation::ReturnCallback;(void)resume_gui_text_thunk(state,memory,frame,reply);reply=gui_text_thunks_.at(*token).capacity;}
                }
                active->second.result=reply;active->second.done=true;if(active->second.remote_server)reply_remote_gui_message(active->first);
            }result=1;}
        }else if(symbol=="InSendMessage")result=flags!=0;
        else if(arg(0))fail(87);else result=flags;
    }else if(symbol=="SetAdditionalForegroundBoostProcesses" || symbol=="NtUserSetAdditionalForegroundBoostProcesses"){
        // (HWND topLevelWindow, DWORD processHandleCount, HANDLE* processHandleArray)：視窗在前景時，列出的程序一併取得前景加速；
        // 數量 0 清除。視窗必須是本程序的最上層視窗；每個 handle 要有 PROCESS_SET_LIMITED_INFORMATION（或含它的 PROCESS_SET_INFORMATION）。
        // 本引擎的排程對一般優先序類別的客體程序一律採前景承載（宿主 QoS USER_INITIATED，見 execution_policy），列出的程序已取得與前景
        // 相同的加速，因此驗證參數後不另改變排程；低於一般類別的程序維持其類別，與 Windows 的前景加速只延長一般類別的時間片相同。
        const auto window=gui_.windows.find(arg(0));const auto count=d(1);const auto array=arg(2);
        if(window==gui_.windows.end())fail(nested_service(state,memory,"user32.dll","IsWindow",{arg(0)})?5U:1400U);
        else if((window->second.style&0x40000000U) || window->second.parent)fail(87);
        else if(count && (!array || count>4096))fail(87);
        else {
            const unsigned unit=x86_?4U:8U;bool valid=true;
            try{
                memory.check(GuestAddress{array},std::uint64_t{count}*unit,Access::Read);
                for(std::uint32_t i=0;i<count && valid;++i){
                    const auto handle=memory.load(GuestAddress{array+std::uint64_t{i}*unit},static_cast<std::uint8_t>(unit*8));
                    if(process_object_type(handle)!=u"Process"){fail(6);valid=false;}
                    else if(!process_handle_pid(handle,0x2000) && !process_handle_pid(handle,0x200)){fail(5);valid=false;}
                }
            }catch(const MemoryFault&){fail(998);valid=false;}
            if(valid){result=1;last_error_=0;}
        }
    }else if(symbol=="GetGuiResources"){
        const auto flags=d(1);const auto process=arg(0);
        if(flags!=0 && flags!=1 && flags!=2 && flags!=4)fail(87);
        else if(process==(x86_?UINT32_MAX-1ULL:UINT64_MAX-1))fail(50); // 尚未共享 session 全域 GUI 資源表。
        else if(!current_process_handle(process,0x1000) && !current_process_handle(process,0x400)){
            if(current_process_handle(process,0) || process_handle_pid(process,0x1000))fail(5);else fail(6);
        }else {gui_.observe_resources();const auto index=(flags==1 || flags==4)?1U:0U;result=std::min<std::uint64_t>(UINT32_MAX,flags>=2?gui_.resource_peaks[index]:gui_.resource_counts()[index]);last_error_=0;}
    }else if(service.family=="dwmapi.dll"){
#include "dwm_colorization.inc"
#include "windows_dwm_thumbnail_api.inc"
        // 舊式合成開關依應用程式相容性回報；縮圖與玻璃效果沿用原生視窗後端。
        // DwmExtendFrameIntoClientArea 的整片玻璃由原生非不透明視窗承接，客戶區依內容 alpha 合成。
        else if(symbol=="DwmExtendFrameIntoClientArea"){
            const auto found=gui_.windows.find(arg(0));
            if(found==gui_.windows.end())result=0x80070578U;
            else if(!arg(1) || found->second.parent)result=0x80070057U;
            else {
                bool glass=false;for(unsigned i=0;i<4;++i)glass=glass || static_cast<std::int32_t>(memory.load(GuestAddress{arg(1)+4*i},32))<0;
                if(gui_geometry_trace_enabled())std::fprintf(stderr,"[gui-geometry] pid=%u hwnd=%llx op=dwm-glass glass=%d\n",process_id(),static_cast<unsigned long long>(arg(0)),glass?1:0);
                if(found->second.dwm_glass!=glass){found->second.dwm_glass=glass;present_gui(arg(0));}
                result=0;
            }
        }
        else if(symbol=="DwmIsCompositionEnabled"){
            if(!arg(0))result=0x80070057U;else memory.store(GuestAddress{arg(0)},32,dwm_composition_aware_);
        } else if(symbol=="DwmDefWindowProc")result=0; // FALSE：交回客體一般視窗程序處理。
        // Windows 8 以後合成持續運作，舊式的兩種要求都不會切換呈現後端。
        else if(symbol=="DwmEnableComposition")result=d(0)>1?0x80070057U:0U;
        // 合成器的排程由宿主負責，MMCSS 的開關沒有要變更的狀態。
        else if(symbol=="DwmEnableMMCSS")result=0;
        else if(symbol=="DwmGetTransportAttributes"){
            // (BOOL* pfIsRemoting, BOOL* pfIsConnected, DWORD* pDwGeneration)：本機合成，沒有遠端傳輸；世代只在重新連線時遞增。
            if(!arg(0) || !arg(1) || !arg(2))result=0x80070057U;
            else{memory.check(GuestAddress{arg(0)},4,Access::Write);memory.check(GuestAddress{arg(1)},4,Access::Write);memory.check(GuestAddress{arg(2)},4,Access::Write);
                memory.store(GuestAddress{arg(0)},32,0);memory.store(GuestAddress{arg(1)},32,1);memory.store(GuestAddress{arg(2)},32,1);}
        }
        else if(symbol=="DwmShowContact"){
            // (dwPointerID, DWM_SHOW_CONTACT 旗標 0～0x1F 或 DWMSC_ALL)：顯示觸控接觸點的回饋；宿主沒有觸控指標，任何指標識別碼都不存在。
            result=0x80070057U; // E_INVALIDARG：指標識別碼無效
        }
        // 官方文件標示為未實作的入口：MIL 內容附加與圖形串流（Windows Vista 之後移除）、呈現參數與 DirectX 畫面時長
        // （DwmSetPresentParameters、DwmSetDxFrameDuration、DwmModifyPreviousDxFrameDuration：Windows 8.1 起一律回 E_NOTIMPL）。
        else if(symbol=="DwmAttachMilContent" || symbol=="DwmDetachMilContent" || symbol=="DwmGetGraphicsStreamClient" || symbol=="DwmGetGraphicsStreamTransformHint" ||
                symbol=="DwmSetPresentParameters" || symbol=="DwmSetDxFrameDuration" || symbol=="DwmModifyPreviousDxFrameDuration")result=0x80004001U;
        else if(symbol=="DwmGetWindowAttribute" && d(1)==14){
            // DWMWA_CLOAKED：宿主目前不呈現的視窗回報 DWM_CLOAKED_SHELL，瀏覽器核心等程式據此停止繪製。
            if(!gui_.windows.contains(arg(0)) && !shared_gui_window(arg(0),false))result=0x80070006U;
            else if(!arg(2) || d(3)!=4)result=0x80070057U;
            else {memory.store(GuestAddress{arg(2)},32,window_cloaked(arg(0))?2U:0U);result=0;}
        }
        else if(symbol=="DwmGetCompositionTimingInfo" || symbol=="DwmFlush"){
            const auto timing=dwm_timing(dwm_composition_aware_,native_gui_.get(),runtime_.clock_ticks);
            if(!timing)result=0x80263001U; // DWM_E_COMPOSITIONDISABLED
            else if(symbol=="DwmFlush"){
                // 等到下一次合成：交給客體 Sleep 讓出 vCPU，不阻塞協調者；剩餘不足 1 ms 時直接返回。
                result=0;const auto milliseconds=static_cast<std::uint32_t>((timing->next-runtime_.clock_ticks)/10000);
                if(milliseconds){start_callbacks(state,memory,{{resolve("kernel32.dll","Sleep").value,{milliseconds}}},Continuation::Return,0);return std::nullopt;}
            }else if(arg(0) || !arg(1) || memory.load(GuestAddress{arg(1)},32)!=292)result=0x80070057U;
            else{memory.write(GuestAddress{arg(1)},dwm_timing_info(*timing));result=0;}
        }
        else result=0x80263001U; // DWM_E_COMPOSITIONDISABLED；不回填不存在的合成資訊。
    }
    else if(symbol.starts_with("FindWindow") || symbol=="NtUserFindWindowEx"){
        result=find_gui_window(memory,arg,symbol);
        if(!result && symbol=="FindWindowA")last_error_=1407;
    }
    else if(symbol.starts_with("GetClassName") || symbol.starts_with("RealGetWindowClass") || symbol=="NtUserGetClassName"){
        const auto found=gui_.windows.find(arg(0));
        if(found==gui_.windows.end())fail(1400);
        else {
            const auto& w=found->second;
            const bool real=symbol.starts_with("Real") || (symbol=="NtUserGetClassName" && arg(1));
            const auto name=window_class_name(w,!w.class_atom || gui_.system_classes.contains(w.class_name),real);
            result=write_window_class_name(memory,arg,symbol,x86_,name,last_error_);
        }
    }
    else if(symbol.starts_with("GetClassLong") || symbol.starts_with("SetClassLong") || symbol=="GetClassWord" || symbol=="SetClassWord" || symbol.starts_with("GetClassInfo") || symbol.starts_with("UnregisterClass")){
#include "windows_class_properties.inc"
    }
    else if(symbol=="InitializeSListHead" || symbol=="InterlockedFlushSList" || symbol=="InterlockedPushEntrySList" || symbol=="InterlockedPopEntrySList" || symbol=="QueryDepthSList" ||
            symbol=="InterlockedPushListSList" || symbol=="InterlockedPushListSListEx") {
        const auto header=arg(0);
        if(symbol=="InitializeSListHead") {slist::check(memory,header,x86_,Access::Write);memory.write(GuestAddress{header},std::vector<std::uint8_t>(slist::size(x86_)));}
        else if(symbol=="QueryDepthSList")result=slist::depth(memory,header,x86_);
        else if(symbol=="InterlockedFlushSList")result=slist::flush(memory,header,x86_);
        else if(symbol=="InterlockedPushEntrySList")result=slist::push(memory,header,x86_,arg(1));
        else if(symbol=="InterlockedPushListSList" || symbol=="InterlockedPushListSListEx")result=slist::push_list(memory,header,x86_,arg(1),arg(2),static_cast<std::uint32_t>(arg(3)));
        else result=slist::pop(memory,header,x86_);
    }
    else if(symbol=="MulDiv"){
        result=windows_mul_div(s32(arg(0)),s32(arg(1)),s32(arg(2)));
    } else if(symbol.starts_with("FindResource")){
        const bool extended=symbol.starts_with("FindResourceEx");
        const auto type=resource_key(memory,arg(extended?1:2),wide);
        const auto name=resource_key(memory,arg(extended?2:1),wide);
        const auto* image=resource_image(arg(0)?arg(0):runtime_.image.base);
        if(!type || !name)fail(87);
        else if(!image)fail(1812);
        else {
            const std::array keys{*type,*name};
            const auto directory=find_resource_entry(memory,image->base,image->size,keys,wide);
            if(!directory.present)fail(1812);
            else if(directory.depth<2)fail(directory.depth==0?1813:1814);
            else {
                const auto language=extended?static_cast<std::uint16_t>(arg(3)):0;
                const auto probe=[&](int id){return gui_resource(memory,arg(0),*name,*type,wide,false,id);};
                if(language&0x3ff){
                    result=probe(language);
                    if(!result)result=probe(language&0x3ff);
                    if(!result)result=probe(0);
                }else result=preferred_resource_language(probe,current_thread_ui_languages(),runtime_.preferred_ui_languages);
                if(!result)fail(1815);
            }
        }
    }
    else if(symbol=="LoadResource" || symbol=="SizeofResource"){
        const auto* image=resource_image(arg(0)?arg(0):runtime_.image.base);
        if(!image || arg(1)<image->base || arg(1)-image->base>image->size || image->size-(arg(1)-image->base)<16)fail(6);
        else result=symbol=="LoadResource"?image->base+memory.load(GuestAddress{arg(1)},32):memory.load(GuestAddress{arg(1)+4},32);
    } else if(symbol=="LockResource")result=arg(0);
    else if(symbol=="CoInitialize" || symbol=="CoInitializeEx"){
        if(begin_initialize_spies(state,memory,service))return std::nullopt;
        const auto mode=symbol=="CoInitialize"?2U:d(1);
        result=arg(0)?0x80070057U:initialize_com_apartment(mode);
    } else if(symbol=="CoUninitialize"){
        if(begin_initialize_spies(state,memory,service))return std::nullopt;
        const auto leaving=com_apartment(threads_.current);
        auto& com=gui_.com_initializations[threads_.current];if(com>=16){com-=16;if(com<16){
            auto callbacks=retire_apartment_shutdowns(memory,threads_.current,leaving);
            {auto classes=revoke_com_classes(memory,threads_.current);callbacks.insert(callbacks.end(),classes.begin(),classes.end());}
            auto clipboard=retire_ole_clipboard(state,memory,threads_.current);callbacks.insert(callbacks.end(),clipboard.begin(),clipboard.end());
            auto context=retire_com_context(state,memory,threads_.current);callbacks.insert(callbacks.end(),context.begin(),context.end());
            auto marshaling=retire_com_marshal(memory,threads_.current);callbacks.insert(callbacks.end(),marshaling.begin(),marshaling.end());
            auto proxies=retire_com_proxy_thread(state,memory,threads_.current,true);callbacks.insert(callbacks.end(),proxies.begin(),proxies.end());
            com=0;if(gui_.com_main_sta==threads_.current)gui_.com_main_sta=0;
            auto filters=revoke_com_message_filter(memory,threads_.current);callbacks.insert(callbacks.end(),filters.begin(),filters.end());
            auto errors=retire_com_error(state,memory,threads_.current);callbacks.insert(callbacks.end(),errors.begin(),errors.end());
            if(!callbacks.empty()){start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return std::nullopt;}
        }}
    }
    else if(symbol=="CoCreateInstance" || symbol=="CoGetClassObject"){if(begin_registered_com(state,memory,service))return std::nullopt;if(begin_avi_disk(state,memory,service))return std::nullopt;if(begin_msxml_com(state,memory,service))return std::nullopt;if(begin_webbrowser_com(state,memory,service))return std::nullopt;if(begin_ribbon_com(state,memory,service))return std::nullopt;if(begin_virtual_desktop_com(state,memory,service))return std::nullopt;if(begin_moniker_com(state,memory,service))return std::nullopt;if(begin_hlink_com(state,memory,service))return std::nullopt;if(begin_url_security_com(state,memory,service))return std::nullopt;if(begin_ole_picture_com(state,memory,service))return std::nullopt;if(begin_file_dialog_com(state,memory,service))return std::nullopt;if(dmusic::is_class(memory,arg(0)))return invoke_directmusic(state,memory,service);if(wic::is_class(memory,arg(0)))return invoke_wic(state,memory,service);if(dsound::is_class(memory,arg(0)))return invoke_dsound(state,memory,service);if(xaudio::is_class(memory,arg(0)))return invoke_xaudio(state,memory,service);if(wasapi::is_class(memory,arg(0)))return invoke_wasapi(state,memory,service);if(dinput::is_class(memory,arg(0)))return invoke_dinput(state,memory,service);if(dxdiag::is_class(memory,arg(0)))return invoke_dxdiag(state,memory,service);if(comsvcs::is_class(memory,arg(0)))return invoke_comsvcs(state,memory,service);if(sti::is_class(memory,arg(0)))return invoke_sti(state,memory,service);if(msctf::is_class(memory,arg(0)))return invoke_msctf(state,memory,service);if(symbol=="CoGetClassObject"){memory.store(GuestAddress{arg(4)},x86_?32:64,0);arg.return_to(state,0x80040154U);return std::nullopt;}return invoke_wmi(state,memory,service);}
    else if(symbol.starts_with("InitCommonControls")){if(symbol.ends_with("Ex")){if(memory.load(GuestAddress{arg(0)},32)!=8)fail(87);else result=1;}}
    else if(symbol=="DisableProcessWindowsGhosting"){
        // 此 void API 停用的是 Windows 的替身視窗；AppKit 後端本來不建立替身。
        // 保留不可逆的程序政策，既有及後續 HWND 都繼續使用客體自己的視窗。
        gui_.ghosting_disabled=true;
    }
    else if(symbol=="NtUserShutdownBlockReasonCreate" || symbol=="ShutdownBlockReasonCreate" || symbol=="ShutdownBlockReasonQuery" || symbol=="ShutdownBlockReasonDestroy"){
        const auto found=gui_.windows.find(arg(0));
        if(found==gui_.windows.end())fail(shared_gui_window(arg(0))?5:1400);
        else if(found->second.thread!=threads_.current)fail(5);
        else if(symbol.ends_with("ShutdownBlockReasonCreate")){
            if(!arg(1))fail(87);
            else {
                try {
                    const GuestAddress reason{arg(1)};
                    if(symbol=="NtUserShutdownBlockReasonCreate"){
                        const auto count=d(2);
                        if(count)memory.check(reason,static_cast<std::size_t>(count)*2,Access::Read);
                        found->second.shutdown_reason=read_utf16_counted(memory,reason,count);
                    }else found->second.shutdown_reason=read_utf16(memory,reason);
                    result=1;
                }catch(const MemoryFault&){fail(998);}
            }
        }else if(symbol=="ShutdownBlockReasonDestroy"){
            found->second.shutdown_reason.reset();result=1;
        }else if(!arg(2))fail(87);
        else if(!found->second.shutdown_reason)fail(1168);
        else {
            const auto& reason=*found->second.shutdown_reason;
            const auto capacity=memory.load(GuestAddress{arg(2)},32);
            memory.check(GuestAddress{arg(2)},4,Access::Write);
            if(!arg(1)){memory.store(GuestAddress{arg(2)},32,reason.size()+1);result=1;}
            else if(capacity<=reason.size()){memory.store(GuestAddress{arg(2)},32,reason.size());fail(122);}
            else {
                memory.check(GuestAddress{arg(1)},(reason.size()+1)*2,Access::Write);
                for(std::size_t i=0;i<reason.size();++i)memory.store(GuestAddress{arg(1)+2*i},16,reason[i]);
                memory.store(GuestAddress{arg(1)+2*reason.size()},16,0);
                memory.store(GuestAddress{arg(2)},32,reason.size()+1);result=1;
            }
        }
    }
    else if(symbol=="GetWindowDisplayAffinity" || symbol=="SetWindowDisplayAffinity"){
        const auto found=gui_.windows.find(arg(0));
        if(found==gui_.windows.end())fail(1400);
        else if(found->second.style&0x40000000U)fail(87);
        else if(symbol=="GetWindowDisplayAffinity"){
            if(!arg(1))fail(87);else {memory.store(GuestAddress{arg(1)},32,found->second.display_affinity);result=1;}
        }else if(d(1)!=0 && d(1)!=1 && d(1)!=0x11)fail(87);
        else {found->second.display_affinity=d(1);present_gui(arg(0));result=1;}
    }
    else if(symbol.starts_with("LoadImage") || symbol.starts_with("LoadIcon")){
        return invoke_icon_api(state,memory,service);
    }
    else if(symbol=="RegisterTouchWindow" || symbol=="UnregisterTouchWindow" || symbol=="IsTouchWindow"){
        const auto found=gui_.windows.find(arg(0));
        if(found==gui_.windows.end())fail(1400);
        else if(symbol=="IsTouchWindow"){
            result=found->second.touch_flags.has_value();
            if(arg(1))memory.store(GuestAddress{arg(1)},32,found->second.touch_flags.value_or(0));
        } else if(found->second.thread!=threads_.current)fail(5);
        else if(symbol=="RegisterTouchWindow"){
            if(d(1)&~3U)fail(87);else {found->second.touch_flags=d(1);result=1;}
        } else {found->second.touch_flags.reset();result=1;}
    }else if(symbol=="GetTouchInputInfo" || symbol=="CloseTouchInputHandle"){
        // 沒有實體觸控來源便不產生 WM_TOUCH 或 HTOUCHINPUT；任意值不是有效封包。
        fail(6);
    }else if(symbol=="SetTimer" || symbol=="SetCoalescableTimer" || symbol=="SetSystemTimer" || symbol=="NtUserSetSystemTimer"){
        // SetSystemTimer：與 SetTimer 相同的期限與 ID 規則，但送 WM_SYSTIMER，且與同 ID 的一般計時器互不影響。
        const bool system=symbol=="SetSystemTimer" || symbol=="NtUserSetSystemTimer";
        const auto elapsed=std::clamp(d(2),10U,0x7fffffffU);
        const auto tolerance=symbol=="SetCoalescableTimer"?d(4):0U;
        if(tolerance!=UINT32_MAX && tolerance>0x7ffffff5U)fail(87);
        else if(tolerance!=UINT32_MAX && elapsed>0x7fffffffU-tolerance){
            auto caller=state;arg.return_to(caller,0);begin_exception(caller,memory,0xc000000dU,0,{});state=caller;return std::nullopt;
        }
        else if(arg(0) && !gui_.windows.contains(arg(0)))fail(1400);
        else if(arg(0) && gui_.windows.at(arg(0)).thread!=threads_.current)fail(5);
        else {
            GuiTimerKey key{arg(0),arg(1),system?0x118U:0x113U};
            const auto existing=gui_.timers.find(key);
            // 有 HWND 的 ID 屬於該視窗，包含 ID 0；只有無 HWND 的新 timer 才配置 ID。
            if(!arg(0) && (!key.id || existing==gui_.timers.end() || existing->second.thread!=threads_.current))key.id=gui_.next_object++;
            const auto interval=static_cast<std::uint64_t>(elapsed)*10000;
            const auto slack=tolerance==UINT32_MAX?0:static_cast<std::uint64_t>(tolerance)*10000;
            const auto owner=arg(0)?gui_.windows.at(arg(0)).thread:threads_.current;
            const auto deadline=gui_.timer_deadline(runtime_.clock_ticks+interval,slack,key);
            gui_.timers[key]={deadline,interval,system?0:arg(3),owner,slack};
            result=key.id?key.id:1;gui_.message_threads.insert(owner);
        }
    }else if(symbol=="KillTimer" || symbol=="KillSystemTimer"){
        const auto timer=gui_.timers.find({arg(0),arg(1),symbol=="KillSystemTimer"?0x118U:0x113U});
        if(timer!=gui_.timers.end() && (arg(0) || timer->second.thread==threads_.current)){gui_.timers.erase(timer);result=1;}
    }
    else if(symbol=="NtUserGetWindowProcessHandle"){
        auto pid=process_id();
        if(!gui_.windows.contains(arg(0))){
            const auto owner=shared_gui_window(arg(0));
            if(!owner){fail(1400);arg.return_to(state,0);return std::nullopt;}
            pid=owner->process;
        }
        result=nested_service(state,memory,"kernel32.dll","OpenProcess",{d(1),0,pid});
    }
    else if(symbol=="GetWindowThreadProcessId"){
        const auto window=gui_.windows.find(arg(0));if(window==gui_.windows.end())fail(1400);else {if(arg(1))memory.store(GuestAddress{arg(1)},32,process_id());result=thread_identifier(window->second.thread);}
    }
    else if(symbol=="GetQueueStatus"){
        if(d(0)&~0x1dffU){fail(1004);arg.return_to(state,0);return std::nullopt;} // ERROR_INVALID_FLAGS
        pump_gui(memory,false);std::uint32_t bits=pending_gui_send(threads_.current)?0x40U:0,changed=bits;
        for(auto& message:gui_.queue)if(gui_message_matches(message,threads_.current)){const auto category=gui_queue_category(message);bits|=category;if(!message.queue_seen)changed|=category;if(category&d(0))message.queue_seen=true;}
        result=(static_cast<std::uint64_t>(bits&d(0))<<16)|(changed&d(0));
    }
    else if(symbol=="MsgWaitForMultipleObjects" || symbol=="MsgWaitForMultipleObjectsEx"){
        const bool extended=symbol.ends_with("Ex");const auto count=d(0),flags=extended?d(4):(d(2)?1U:0U),timeout=d(extended?2:3),mask=d(extended?3:4);
        if(count>63 || (count && !arg(1)) || (flags&~7U)){fail(87);result=UINT32_MAX;}
        else {
            const auto key=std::pair{threads_.current,state.reg(Gpr::Rsp)};
            const auto deadline=gui_.message_wait_deadlines.try_emplace(key,timeout==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+static_cast<std::uint64_t>(timeout)*10000).first->second;result=258;
            if(dispatch_gui_send(state,memory,0,false))return std::nullopt;
            pump_gui(memory,false);bool ready=false,invalid=false;std::vector<std::uint64_t> handles;std::vector<bool> signaled;std::unique_ptr<SharedEventLock> shared_lock;
            for(unsigned i=0;i<count;++i){
                const auto h=memory.load(GuestAddress{arg(1)+i*(x86_?4:8)},x86_?32:64);handles.push_back(h);const auto f=runtime_.wait_objects.find(h);const auto thread=thread_id(h);const auto process=process_signaled(h);
                if(f==runtime_.wait_objects.end() && !thread && !process.has_value()){last_error_=6;invalid=true;break;}
                if((f!=runtime_.wait_objects.end() && !(f->second.access&0x100000)) || ((thread || process_object_type(h)==u"Thread") && !(thread_access(h)&0x100000))){last_error_=5;invalid=true;break;}
                if(!shared_lock && f!=runtime_.wait_objects.end() && runtime_.wait_lock_descriptor(f->second)>=0)shared_lock=std::make_unique<SharedEventLock>(runtime_.wait_lock_descriptor(f->second));
                signaled.push_back(f!=runtime_.wait_objects.end()?runtime_.wait_ready(f->second,handles,false,threads_.current):thread?threads_.items.at(thread).status==ThreadStatus::Exited:*process);
            }
            if(!invalid && (flags&1U)){for(std::size_t i=0;i<handles.size();++i){const auto object=runtime_.wait_objects.find(handles[i]);if(object!=runtime_.wait_objects.end())signaled[i]=runtime_.wait_ready(object->second,handles,true,threads_.current);}}
            const bool input=std::any_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& message){return gui_message_matches(message,threads_.current) && (gui_queue_category(message)&mask) && ((flags&4) || !message.queue_seen);});
            if(invalid){result=UINT32_MAX;ready=true;}
            else if((flags&2) && !threads_.items.at(threads_.current).apcs.empty()){
                shared_lock.reset();gui_.message_wait_deadlines.erase(key);threads_.items.at(threads_.current).wait={};
                (void)dispatch_user_apc(state,memory,0xc0);return std::nullopt;
            }
            // 共用 event／號誌的訊號可能在判斷後被不持鎖的單一物件等待取走（acquire_wait_objects 回 nullopt）：WaitAll 視為未就緒，
            // 任一等待改試下一個已觸發的物件。
            else if(flags&1){if(input && std::all_of(signaled.begin(),signaled.end(),[](bool value){return value;}))
                if(const auto acquired=runtime_.acquire_wait_objects(handles,true,0,threads_.current)){result=*acquired!=SIZE_MAX?0x80U:0U;ready=true;}}
            else {for(unsigned i=0;i<count;++i)if(signaled[i])if(const auto acquired=runtime_.acquire_wait_objects(handles,false,i,threads_.current)){result=*acquired!=SIZE_MAX?0x80U+i:i;ready=true;break;}
                if(!ready && input){result=count;ready=true;}}
            shared_lock.reset();
            if(!ready && runtime_.clock_ticks<deadline){ThreadWait wait;wait.handles=std::move(handles);wait.deadline=deadline;wait.all=flags&1;wait.alertable=(flags&2)!=0;wait.gui_mask=mask;wait.gui_new_only=!(flags&4);wait.gui_callbacks=false;wait_gui_input(state,memory,std::move(wait));return std::nullopt;}
            gui_.message_wait_deadlines.erase(key);
        }
    }
    else if(symbol=="GetKeyboardLayout"){
        // ActivateKeyboardLayout 選定的 HKL 優先；其次為宿主目前輸入法。
        const auto thread=d(0)?thread_from_identifier(d(0)):threads_.current;
        if(const auto selected=thread?selected_keyboard_layout(thread):0)result=selected;
        else {result=0x04090409;if(native_gui_)for(const auto& method:native_input_methods())if(method.current){result=method.layout;break;}}
        // 診斷（預設關閉）：X64ARM_KEYBOARD_LAYOUT_PROBE=<十六進位 HKL> 固定回報指定配置，用來判斷程式的文字輸入是否依鍵盤配置分支。
        if(static const char* const probe=std::getenv("X64ARM_KEYBOARD_LAYOUT_PROBE");probe && *probe)result=std::strtoull(probe,nullptr,16);
    }
    else if(symbol=="GetKeyboardLayoutNameA" || symbol=="GetKeyboardLayoutNameW"){
        if(!arg(0))fail(87);
        else {const auto name=keyboard_layout_name();
            if(wide)memory.write(GuestAddress{arg(0)},utf16_bytes(name));else {const auto bytes=utf16_to_ansi(name);std::vector<std::uint8_t> value(bytes.begin(),bytes.end());value.push_back(0);memory.write(GuestAddress{arg(0)},value);}result=1;}
    }else if(symbol=="GetKeyboardLayoutList"){
        if(s32(arg(0))<0 || (d(0) && !arg(1)))fail(87);
        else {std::vector<std::uint32_t> layouts;for(const auto layout:keyboard_layouts())layouts.push_back(static_cast<std::uint32_t>(layout));
            if(!d(0))result=layouts.size();else {result=std::min<std::size_t>(layouts.size(),d(0));memory.check(GuestAddress{arg(1)},result*(x86_?4:8),Access::Write);for(unsigned i=0;i<result;++i)memory.store(GuestAddress{arg(1)+i*(x86_?4:8)},x86_?32:64,layouts[i]);}}
    }
    else if(symbol=="GetKeyboardState" || symbol=="SetKeyboardState"){
        auto& keyboard=threads_.input_queue(threads_.current).keys;
        try{
            if(symbol=="GetKeyboardState")memory.write(GuestAddress{arg(0)},keyboard);
            else{
                std::array<std::uint8_t,256> keys{};
                memory.read(GuestAddress{arg(0)},keys);
                for(auto& key:keys)key&=0x81U;
                keyboard=keys;
            }
            result=1;
        }catch(const MemoryFault&){fail(998);}
    }
    else if(symbol=="GetCursor")result=threads_.input_queue(threads_.current).cursor;
    else if(symbol=="ShowCursor" || symbol=="SetCursor"){
        auto& queue=threads_.input_queue(threads_.current);
        const auto active=gui_.windows.find(gui_.active);
        const auto foreground=active==gui_.windows.end()?1:active->second.thread;
        const bool present=threads_.items.contains(foreground) && &queue==&threads_.input_queue(foreground);
        const bool set=symbol=="SetCursor";const auto handle=set?arg(0):queue.cursor;GuiIcon icon;
        const GuiIcon* selected=handle?resolve_gui_cursor(handle,icon):nullptr;const bool valid=!handle || selected;
        const bool changed=set && handle!=gui_.cursor;const auto start=changed?runtime_.clock_ticks:gui_.cursor_animation_start;
        const auto step=selected?icon_animation_step(*selected,runtime_.clock_ticks>=start?runtime_.clock_ticks-start:0):0;
        if(selected && !selected->animation_sequence.empty())selected=&selected->animation_frames.at(selected->animation_sequence[step]);
        const auto count=set?queue.cursor_count:static_cast<std::int32_t>(std::clamp<std::int64_t>(static_cast<std::int64_t>(queue.cursor_count)+(d(0)?1:-1),INT32_MIN,INT32_MAX));
        if(!valid)fail(1402);
        else if(present && native_gui_ && interactive_station() && !native_gui_->set_cursor(selected,count>=0 && handle!=0))fail(50);
        else {
            if(set){result=queue.cursor;queue.cursor=handle;}
            else {
                auto& delta=threads_.items.at(threads_.current).cursor_show_delta;
                delta=static_cast<std::int32_t>(std::clamp<std::int64_t>(static_cast<std::int64_t>(delta)+(d(0)?1:-1),INT32_MIN,INT32_MAX));
                queue.cursor_count=count;result=static_cast<std::uint64_t>(static_cast<std::int64_t>(count));
            }
            if(present){gui_.cursor_animation_start=start;gui_.cursor_animation_step=step;gui_.cursor=handle;gui_.cursor_count=count;}
        }
    }
    else if(symbol=="GetScrollBarInfo"){
        const auto found=gui_.windows.find(arg(0));const auto object=static_cast<std::int32_t>(arg(1));const auto out=arg(2);
        if(found==gui_.windows.end())fail(1400);
        else if(!out || memory.load(GuestAddress{out},32)!=60 || (object!=-4 && object!=-5 && object!=-6))fail(87);
        else if(object==-4 && service.family!="internal-scroll"){
            start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{arg(0),0xeb,0,out}}},Continuation::ReturnCallback,0);return std::nullopt;
        }else {
            const auto& w=found->second;const bool control=object==-4,vertical=control?(w.style&1)!=0:object==-5;
            const auto origin=gui_client_origin(gui_,arg(0));
            std::int64_t left=origin[0],top=origin[1],right=left+w.width,bottom=top+w.height;
            if(!control){if(vertical){if(w.ex_style&0x4000){right=left;left-=16;}else{left=right;right+=16;}}else{top=bottom;bottom+=16;}}
            const auto length=static_cast<std::uint32_t>(std::max<std::int64_t>(0,vertical?bottom-top:right-left));
            const auto arrow=std::min(16U,length/2),track=length-2*arrow;
            const auto stored=gui_.scroll_info.find({arg(0),control?2U:vertical?1U:0U});
            const auto load=[&](unsigned at,std::uint32_t fallback){if(stored==gui_.scroll_info.end())return fallback;std::uint32_t value=0;for(unsigned i=0;i<4;++i)value|=std::uint32_t{stored->second[at+i]}<<(8*i);return value;};
            const auto low=static_cast<std::int32_t>(load(8,0)),high=std::max(low,static_cast<std::int32_t>(load(12,100)));
            const auto range=static_cast<std::uint64_t>(static_cast<std::int64_t>(high)-low+1),page=std::min<std::uint64_t>(load(16,0),range);
            const auto limit=static_cast<std::int64_t>(high)-static_cast<std::int64_t>(page?page-1:0);
            const auto pos=std::clamp<std::int64_t>(static_cast<std::int32_t>(load(20,0)),low,limit);
            const auto thumb=std::min<std::uint64_t>(track,std::max<std::uint64_t>(8,page?track*page/range:16));
            const auto start=arrow+(limit>low?static_cast<std::uint64_t>(pos-low)*(track-thumb)/static_cast<std::uint64_t>(limit-low):0);
            memory.fill(GuestAddress{out},0,60);memory.store(GuestAddress{out},32,60);
            const std::array<std::int64_t,4> rectangle{left,top,right,bottom};for(unsigned i=0;i<4;++i)memory.store(GuestAddress{out+4+i*4},32,static_cast<std::uint32_t>(rectangle[i]));
            memory.store(GuestAddress{out+20},32,arrow);memory.store(GuestAddress{out+24},32,start);memory.store(GuestAddress{out+28},32,start+thumb);
            const auto visible=control || (w.style&(vertical?0x200000U:0x100000U));
            memory.store(GuestAddress{out+36},32,(!visible?0x8000U:0U)|(!w.visible || !length?0x10000U:0U)|(!w.enabled?1U:0U));
            for(unsigned i=1;i<6;++i){std::uint32_t flags=!w.enabled || limit<=low?1:0;
                const auto arrows=gui_.scroll_arrows.find({arg(0),control?2U:vertical?1U:0U});const auto disabled=arrows==gui_.scroll_arrows.end()?0:arrows->second;
                if(i==1 && (pos==low || (disabled&1)))flags|=1;if(i==5 && (pos==limit || (disabled&2)))flags|=1;
                if((i==2 && pos==low) || (i==4 && pos==limit))flags|=0x8000;
                memory.store(GuestAddress{out+36+i*4},32,flags);
            }result=1;
        }
    }
    else if(symbol=="SetScrollInfo" || symbol=="GetScrollInfo" || symbol=="GetScrollPos"){
        if(!gui_.windows.contains(arg(0)))fail(1400);else if(d(1)>2)fail(87);
        else if(d(1)==2 && service.family!="internal-scroll"){
            const auto message=symbol=="GetScrollPos"?0xe1U:symbol=="SetScrollInfo"?0xe9U:0xeaU;
            start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{arg(0),message,
                symbol=="SetScrollInfo"?arg(3):0,symbol=="GetScrollPos"?0:arg(2)}}},Continuation::ReturnCallback);
            return std::nullopt;
        }
        else {auto& bytes=gui_.scroll_info[{arg(0),d(1)}];const auto load=[&](unsigned at){std::uint32_t value=0;for(unsigned i=0;i<4;++i)value|=std::uint32_t{bytes[at+i]}<<(8*i);return value;};
            const auto store=[&](unsigned at,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
            if(!load(0)){store(0,28);store(12,100);}
            if(symbol=="GetScrollPos")result=load(20);
            else {
                const auto p=arg(2);
                const auto size=p?memory.load(GuestAddress{p},32):0;
                if(size!=24 && size!=28){fail(87);arg.return_to(state,0);return std::nullopt;}
                const auto mask=memory.load(GuestAddress{p+4},32);
                if(mask&~0x101fU)fail(87);
                else if(symbol=="SetScrollInfo"){
                    memory.check(GuestAddress{p},size,Access::Read);
                    const auto previous=load(20);
                    const auto old_min=load(8),old_max=load(12),old_page=load(16);
                    auto low=static_cast<std::int32_t>(old_min),high=static_cast<std::int32_t>(old_max);
                    if(mask&1){
                        low=static_cast<std::int32_t>(memory.load(GuestAddress{p+8},32));
                        high=static_cast<std::int32_t>(memory.load(GuestAddress{p+12},32));
                        if(high<low || std::int64_t{high}-low>INT32_MAX)low=high=0;
                    }
                    const auto requested_page=static_cast<std::int32_t>((mask&2)?memory.load(GuestAddress{p+16},32):old_page);
                    const auto page=std::clamp<std::int64_t>(requested_page,0,std::int64_t{high}-low+1);
                    const auto upper=std::int64_t{high}-std::max<std::int64_t>(0,page-1);
                    const auto requested_pos=static_cast<std::int32_t>((mask&4)?memory.load(GuestAddress{p+20},32):previous);
                    const auto pos=static_cast<std::uint32_t>(std::clamp<std::int64_t>(requested_pos,low,upper));
                    store(8,static_cast<std::uint32_t>(low));store(12,static_cast<std::uint32_t>(high));store(16,static_cast<std::uint32_t>(page));store(20,pos);
                    result=(mask&0x1000U)?previous:pos;
                    if((mask&0x17U) && (mask&0xbU)){
                        auto& arrows=gui_.scroll_arrows[{arg(0),d(1)}];
                        if(low>=upper && (mask&8U))arrows=3;
                        if(low<upper && mask!=2)arrows=0;
                        const bool changed=old_min!=load(8) || old_max!=load(12) || old_page!=page || previous!=pos;
                        if(d(1)!=2 && changed && (low>=upper?!(mask&8U):mask!=2)){
                            start_callbacks(state,memory,{{resolve("user32.dll","ShowScrollBar").value,{arg(0),d(1),low<upper?1U:0U}}},Continuation::Return,result);
                            return std::nullopt;
                        }
                    }
                }else {
                    memory.check(GuestAddress{p},size,Access::Write);
                    for(const auto& [flag,offset]:std::array<std::pair<unsigned,unsigned>,4>{{{1,8},{1,12},{2,16},{4,20}}})
                        if(mask&flag)memory.store(GuestAddress{p+offset},32,load(offset));
                    if((mask&16) && size==28)memory.store(GuestAddress{p+24},32,load(20));
                    result=(mask&0x17U)!=0;
                }
            }
        }
    }
    else if(symbol=="GetCapture" || symbol=="SetCapture" || symbol=="ReleaseCapture"){
        detail::trace_gui_lifecycle(symbol,gui_,process_id(),threads_.current,symbol=="SetCapture"?arg(0):0);
        const auto previous=gui_.capture;const auto owner=gui_.windows.find(previous);
        const auto in_queue=[&](const auto& window){
            return window!=gui_.windows.end() && threads_.items.contains(window->second.thread) &&
                   &threads_.input_queue(window->second.thread)==&threads_.input_queue(threads_.current);
        };
        const bool own=in_queue(owner);
        if(symbol=="GetCapture")result=own?previous:0;
        else {
            const auto next=symbol=="ReleaseCapture"?0:arg(0);
            const auto target=gui_.windows.find(next);
            if(next && !in_queue(target))fail(target==gui_.windows.end()?1400:5);
            else {
                result=symbol=="ReleaseCapture"?1:own?previous:0;
                if(next || own){
                    if(previous!=next){gui_.capture=next;++gui_.capture_generation;}
                    std::vector<GuestCallback> callbacks;
                    if(!gui_.event_hooks.empty()){
                        const auto notify=resolve("user32.dll","NotifyWinEvent").value;
                        if(previous)callbacks.push_back({notify,{9,previous,0,0}});
                        if(next)callbacks.push_back({notify,{8,next,0,0}});
                    }
                    if(owner!=gui_.windows.end()){
                        const auto notify=resolve("user32.dll",own?"SendMessageW":"SendNotifyMessageW").value;
                        callbacks.push_back({notify,{previous,0x215,0,next}});
                    }
                    if(!callbacks.empty()){start_callbacks(state,memory,std::move(callbacks),Continuation::Return,result);return std::nullopt;}
                }
            }
        }
    }
    else if(symbol=="EndDialog"){const auto f=gui_.windows.find(arg(0));if(f!=gui_.windows.end() && f->second.modal){f->second.ended=true;f->second.dialog_result=arg(1);result=1;}else fail(1400);}
    else if(symbol.starts_with("MessageBox")){
        // MessageBoxIndirect 只有一個參數：不可先讀第 2～4 個參數（x86 執行緒堆疊頂端附近會越界）。
        const bool indirect=symbol.starts_with("MessageBoxIndirect");
        std::uint64_t owner=indirect?0:arg(0),body=indirect?0:arg(1),caption=indirect?0:arg(2);std::uint32_t style=indirect?0:d(3);
        if(indirect){
            const auto p=arg(0);if(!p || memory.load(GuestAddress{p},32)!=(x86_?40:80)){fail(87);arg.return_to(state,0);return std::nullopt;}
            memory.check(GuestAddress{p},x86_?40:80,Access::Read);const auto bits=static_cast<std::uint8_t>(x86_?32:64);owner=memory.load(GuestAddress{p+(x86_?4:8)},bits);body=memory.load(GuestAddress{p+(x86_?12:24)},bits);caption=memory.load(GuestAddress{p+(x86_?16:32)},bits);style=static_cast<std::uint32_t>(memory.load(GuestAddress{p+(x86_?20:40)},32));
            // Help callback 與自訂 icon 尚未接入；回報失敗，不誤讀未啟用欄位。
            if(style&(0x4000U|0x80U)){fail(50);arg.return_to(state,0);return std::nullopt;}
        }
        // 模態對話框的擁有者是頂層視窗：本程序的子視窗改用頂層祖先（與 DialogBox 相同），停用整個框架而不只是子控制項。
        if(const auto root=owner?gui_root_window(owner):0;root)owner=root;
        GuiWindow w;w.dpi_context=effective_dpi_context();w.thread=threads_.current;w.title=read(caption);w.class_name=u"#32770";w.dialog=true;w.modal=true;w.builtin=true;w.owner=owner;w.width=500;w.height=190;w.style=0x10000000;w.visible=true;w.extra.resize(40);
        // MessageBoxTimeout(hWnd, lpText, lpCaption, uType, wLanguageId, dwMilliseconds)：到期以 MB_TIMEDOUT（32000）結束；INFINITE 不限時。
        if(symbol.starts_with("MessageBoxTimeout") && d(5)!=UINT32_MAX)w.modal_deadline=runtime_.clock_ticks+std::uint64_t{d(5)}*10000+(d(5)?0U:1U);
        w.procedure=resolve("user32.dll",wide?"DefDlgProcW":"DefDlgProcA").value;const auto h=allocate_gui_window();
        std::vector<GuiWindowCreation> plans{{h,std::move(w),wide}};
        const auto add=[&](GuiWindow child){child.thread=threads_.current;child.parent=h;child.style|=0x50000000;child.visible=true;child.builtin=true;child.control_class=child.class_name;child.procedure=stock_gui_proc(child.class_name,wide);plans.push_back({allocate_gui_window(),std::move(child),wide});};
        GuiWindow label;label.dpi_context=effective_dpi_context();label.class_name=u"static";label.title=read(body);label.x=20;label.y=20;label.width=460;label.height=110;
        std::vector<std::pair<unsigned,std::u16string>> buttons;switch(style&15){case 0:buttons={{1,u"OK"}};break;case 1:buttons={{1,u"OK"},{2,u"Cancel"}};break;case 2:buttons={{3,u"Abort"},{4,u"Retry"},{5,u"Ignore"}};break;case 3:buttons={{6,u"Yes"},{7,u"No"},{2,u"Cancel"}};break;case 4:buttons={{6,u"Yes"},{7,u"No"}};break;case 5:buttons={{4,u"Retry"},{2,u"Cancel"}};break;case 6:buttons={{2,u"Cancel"},{10,u"Try Again"},{11,u"Continue"}};break;default:throw HostCallFault("MessageBox 按鈕種類尚未支援");}
        // 與 Windows 相同依文字決定對話框大小：以 DrawText 換行規則量測，寬度最多 560，高度隨行數增加；
        // 短訊息維持原本 500×190 的最小版面。固定大小會截掉長訊息的最後幾行（例如安裝程式的 Abort／Retry／Ignore 說明）。
        const auto [label_text_width,label_text_height]=measure_wrapped_text(label.control_font,label.title,560);
        const auto buttons_width=static_cast<std::int32_t>(buttons.size()*100)-10;
        label.width=static_cast<std::uint32_t>(std::max({460,label_text_width+4,buttons_width}));label.height=static_cast<std::uint32_t>(std::clamp(label_text_height+4,110,800));
        const auto dialog_width=static_cast<std::int32_t>(label.width)+40,dialog_height=static_cast<std::int32_t>(label.height)+80;
        // add() 會擴充 plans；先寫入對話框大小，再加入子控制項。
        plans.front().window.width=static_cast<std::uint32_t>(dialog_width);plans.front().window.height=static_cast<std::uint32_t>(dialog_height);
        add(label);
        for(std::size_t i=0;i<buttons.size();++i){GuiWindow b;b.dpi_context=effective_dpi_context();b.class_name=u"button";b.id=buttons[i].first;b.title=buttons[i].second;b.x=dialog_width-20-static_cast<std::int32_t>((buttons.size()-i)*100);b.y=dialog_height-45;b.width=90;b.height=28;b.style=i==((style>>8)&3)?1:0;add(b);}
        return start_gui_creation(state,memory,std::move(plans));
    }
    else if(symbol.starts_with("CreateDialog") || symbol.starts_with("DialogBox") || symbol.starts_with("DefDlgProc"))return invoke_gui_dialog(state,memory,service);
    else if(symbol.starts_with("IsDialogMessage"))return invoke_gui_dialog(state,memory,service);
    else if(symbol=="GetDlgCtrlID"){
        const auto found=gui_.windows.find(arg(0));
        if(found==gui_.windows.end())last_error_=1400;
        else result=static_cast<std::uint32_t>(gui_menu_or_control_id(found->second));
    }
    else if(symbol=="EnumWindows" || symbol=="EnumChildWindows" || symbol=="EnumThreadWindows"){
        const bool children=symbol=="EnumChildWindows",thread_only=symbol=="EnumThreadWindows",offset=children || thread_only;const auto callback=arg(offset?1:0),parameter=arg(offset?2:1);
        const auto selected_thread=thread_only?thread_from_identifier(d(0)):threads_.current;
        auto parent=children?arg(0):0;if(parent==gui_.desktop)parent=0;
        const auto enumerate=[&](std::vector<GuestCallback> callbacks){
            if(callbacks.empty()){result=1;return false;}
            start_callbacks(state,memory,std::move(callbacks),Continuation::WindowEnumeration);return true;
        };
        const auto top_level=[&](std::uint32_t thread){
            std::vector<GuestCallback> callbacks;
            for(const auto handle:top_level_windows(thread_desktop_object(threads_.current),thread))callbacks.push_back({callback,{handle,parameter}});
            return callbacks;
        };
        if(!callback)fail(87);else if(parent && !gui_.windows.contains(parent))fail(1400);
        else if(thread_only && !selected_thread){
            // 執行緒識別碼屬於其他程序：列出它擁有的頂層視窗；沒有視窗時無從確認執行緒存在，維持參數錯誤。
            auto callbacks=top_level(d(0));
            if(!d(0) || callbacks.empty())fail(87);else if(enumerate(std::move(callbacks)))return std::nullopt;
        }
        else if(!thread_only && !parent){if(enumerate(top_level(0)))return std::nullopt;}
        else{
            auto order=gui_.z_order;for(const auto& [handle,window]:gui_.windows){(void)window;if(std::find(order.begin(),order.end(),handle)==order.end())order.push_back(handle);}
            std::vector<GuestCallback> callbacks;std::set<std::uint64_t> visited;
            const auto collect=[&](auto&& recurse,std::uint64_t root)->void{
                for(const auto handle:order){const auto found=gui_.windows.find(handle);if(found==gui_.windows.end() || handle==gui_.desktop || found->second.parent!=root || !visited.insert(handle).second)continue;
                    if(found->second.desktop_object!=thread_desktop_object(selected_thread))continue;
                    if(thread_only && found->second.thread!=selected_thread)continue;callbacks.push_back({callback,{handle,parameter}});if(children && parent)recurse(recurse,handle);
                }
            };
            collect(collect,parent);if(enumerate(std::move(callbacks)))return std::nullopt;
        }
    }
    else if(symbol=="GetDlgItemInt" || symbol=="SetDlgItemInt"){
        const bool get=symbol=="GetDlgItemInt";if(get && arg(2))memory.store(GuestAddress{arg(2)},32,0);
        const auto child=gui_child(arg(0),d(1));if(!child)fail(1400);
        else{
            const auto text=get?std::u16string{}:utf8_to_utf16(d(3)?std::to_string(static_cast<std::int32_t>(d(2))):std::to_string(d(2)));
            const auto scratch=allocate_heap(memory,get?64:(text.size()+1)*2);
            if(!scratch)fail(8);else{
                if(!get)memory.write(GuestAddress{scratch},utf16_bytes(text));
                start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{child,get?13U:12U,get?32U:0U,scratch}}},get?Continuation::GuiIntegerText:Continuation::ReturnCallbackFreeHeap,scratch);return std::nullopt;
            }
        }
    }
    else if(symbol=="GetDlgItem")result=gui_child(arg(0),d(1));
    else if(symbol.starts_with("SendDlgItemMessage")){
        const auto child=gui_child(arg(0),d(1));
        if(child && send({child,arg(3),arg(4),d(2)}))return std::nullopt;
    }
    else if(symbol.starts_with("SetDlgItemText") || symbol.starts_with("GetDlgItemText") || symbol.starts_with("SetWindowText") || symbol.starts_with("GetWindowText")){
        const bool dlg=symbol.find("DlgItem")!=std::string_view::npos,set=symbol.starts_with("Set"),length=symbol.find("Length")!=std::string_view::npos;
        if(dlg && !set && arg(2) && static_cast<std::int32_t>(d(3))>0)
            memory.store(GuestAddress{arg(2)},wide?16:8,0);
        const auto h=dlg?gui_child(arg(0),d(1)):arg(0);
        const auto f=gui_.windows.find(h);
        if(f==gui_.windows.end()){if(!dlg)fail(1400);}
        else if(f->second.procedure){
            const GuiMessage message{h,set || length?0:d(dlg?3:2),length?0:arg(dlg?2:1),set?12U:length?14U:13U};
            if(send(message))return std::nullopt;
        }
        else if(set){f->second.title=read(arg(dlg?2:1));present_gui(h);result=1;}
        else {
            const auto& value=f->second.title;const auto text=utf16_to_ansi(value);
            if(length)result=wide?value.size():text.size();
            else {const auto capacity=d(dlg?3:2);const auto pointer=arg(dlg?2:1);if(capacity){result=std::min<std::uint64_t>(wide?value.size():text.size(),capacity-1);if(wide)memory.write(GuestAddress{pointer},utf16_bytes(value.substr(0,result)));else {std::vector<std::uint8_t> bytes(text.begin(),text.begin()+static_cast<std::ptrdiff_t>(result));bytes.push_back(0);memory.write(GuestAddress{pointer},bytes);}}}
        }
    } else if(symbol=="CheckRadioButton"){
        for(auto& [h,w]:gui_.windows)if(w.parent==arg(0) && w.id>=d(1) && w.id<=d(2)){w.check=w.id==d(3)?1:0;present_gui(h);}result=1;
    } else if(symbol=="CheckDlgButton" || symbol=="IsDlgButtonChecked"){
        const auto h=gui_child(arg(0),d(1));if(h){auto& w=gui_.windows.at(h);if(symbol=="CheckDlgButton"){w.check=d(2);present_gui(h);result=1;}else result=w.check;}
    } else if(symbol=="SetParent" || symbol=="IsChild"){
        const auto message_parent=x86_?UINT64_C(0xfffffffd):gui_message_parent;
        auto parent=arg(symbol=="SetParent"?1:0);if(parent==message_parent)parent=gui_message_parent;if(parent==gui_.desktop)parent=0;
        const auto child=arg(symbol=="SetParent"?0:1);const auto found=gui_.windows.find(child);
        if(symbol=="IsChild"){
            std::set<std::uint64_t> visited;
            auto cursor=child;
            while(parent && cursor && visited.insert(cursor).second){
                if(const auto local=gui_.windows.find(cursor);local!=gui_.windows.end()){
                    if(!(local->second.style&0x40000000U))break;
                    cursor=local->second.parent;
                }else{
                    const auto remote=shared_gui_window(cursor,false);
                    if(!remote || !(remote->style&0x40000000U))break;
                    cursor=remote->parent;
                }
                if(cursor==gui_message_parent || cursor==gui_.desktop)break;
                if(cursor==parent){result=1;break;}
            }
        }else if(found==gui_.windows.end() && child && (!parent || parent==gui_message_parent || gui_.windows.contains(parent)) && shared_gui_window(child)){
            // 子視窗屬於其他程序（例如繪圖程序替本程序視窗建立的合成子視窗）：由擁有者在自己的執行緒改掛，回傳先前的父視窗。
            start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{child,gui_set_parent_message,arg(1),0}}},Continuation::ReturnCallback);
            return {};
        }else if(found==gui_.windows.end() || (parent && parent!=gui_message_parent && !gui_.windows.contains(parent) && !shared_gui_window(parent)))fail(1400);
        else {
            bool cycle=parent==child;auto cursor=parent;std::set<std::uint64_t> visited;
            while(cursor && visited.insert(cursor).second){if(cursor==child){cycle=true;break;}const auto w=gui_.windows.find(cursor);if(w==gui_.windows.end())break;cursor=w->second.parent;}
            if(cycle)fail(87);
            else {auto& w=found->second;const auto before=gui_client_origin(gui_,w.parent),after=gui_client_origin(gui_,parent);
                const auto x=static_cast<std::int64_t>(w.x)+before[0]-after[0],y=static_cast<std::int64_t>(w.y)+before[1]-after[1];
                if(x<INT32_MIN || x>INT32_MAX || y<INT32_MIN || y>INT32_MAX)fail(87);
                else {result=w.parent;const auto previous=w.parent;w.parent=parent;w.x=static_cast<std::int32_t>(x);w.y=static_cast<std::int32_t>(y);
                    present_gui(child);if(native_gui_)show_native_window(child,w.visible);invalidate_window(child,true);if(previous && gui_.windows.contains(previous))invalidate_window(previous,true);if(parent && gui_.windows.contains(parent))invalidate_window(parent);
                }
            }
        }
    } else if(symbol=="GetAncestor" || symbol=="GetParent"){
        const bool immediate=symbol=="GetParent";
        const auto mode=immediate?3U:d(1);
        auto handle=arg(0);
        if(mode<1 || mode>3)fail(87);
        else if(handle!=gui_.desktop){
            std::set<std::uint64_t> visited;
            while(visited.insert(handle).second){
                std::uint64_t parent,owner;
                std::uint32_t style;
                const auto local=gui_.windows.find(handle);
                if(local!=gui_.windows.end()){
                    parent=local->second.parent;owner=local->second.owner;style=local->second.style;
                }else{
                    const auto remote=shared_gui_window(handle,false);
                    if(!remote){if(handle==arg(0))fail(1400);break;}
                    if(!allowed_gui_window(*remote)){fail(5);break;}
                    parent=remote->parent;owner=remote->owner;style=remote->style;
                }
                if(mode==1){result=parent?parent:gui_.desktop;break;}
                // GA_ROOT 只循實際父視窗；GA_ROOTOWNER 每層套用 GetParent 的樣式規則。
                const auto next=mode==2?parent:(style&0x80000000U)?owner:(style&0x40000000U)?parent:0;
                if(immediate){result=next;break;}
                result=handle;
                if(!next || next==gui_.desktop || next==gui_message_parent)break;
                handle=next;
            }
        }
    } else if(symbol=="GetDesktopWindow")result=gui_.desktop;
    else if(symbol=="GetShellWindow")result=query_shell_window();
    else if(symbol=="SetShellWindow" || symbol=="SetShellWindowEx")result=register_shell_window(arg(0),symbol=="SetShellWindowEx"?arg(1):arg(0));
    else if(symbol=="GetWindowInfo" || symbol=="LogicalToPhysicalPoint" || symbol=="PhysicalToLogicalPoint" || symbol=="LogicalToPhysicalPointForPerMonitorDPI" || symbol=="PhysicalToLogicalPointForPerMonitorDPI"){
        std::optional<SharedWindowInfo> info;
        if(gui_.windows.contains(arg(0)))info=describe_gui_window(arg(0));
        else if(arg(0)==gui_.desktop){
            SharedWindowInfo desktop{};
            const auto screen=gui_screen_area();
            desktop.handle=gui_.desktop;
            desktop.x=desktop.client_x=screen[0];
            desktop.y=desktop.client_y=screen[1];
            desktop.width=desktop.outer_width=static_cast<std::uint32_t>(screen[2]-screen[0]);
            desktop.height=desktop.outer_height=static_cast<std::uint32_t>(screen[3]-screen[1]);
            desktop.style=0x96000000;desktop.visible=desktop.enabled=1;desktop.class_atom=32769;
            info=desktop;
        }
        else info=shared_gui_window(arg(0));
        if(!info)fail(1400);
        else if(!arg(1))fail(87);
        else if(symbol=="GetWindowInfo"){
            if(memory.load(GuestAddress{arg(1)},32)!=60)fail(87);
            else {const auto& w=*info;std::vector<std::uint8_t> bytes(60);const auto put=[&](unsigned offset,std::uint32_t value,unsigned size=4){for(unsigned i=0;i<size;++i)bytes[offset+i]=static_cast<std::uint8_t>(value>>(8*i));};
                put(0,60);put(4,static_cast<std::uint32_t>(w.x));put(8,static_cast<std::uint32_t>(w.y));put(12,static_cast<std::uint32_t>(w.x)+w.outer_width);put(16,static_cast<std::uint32_t>(w.y)+w.outer_height);
                put(20,static_cast<std::uint32_t>(w.client_x));put(24,static_cast<std::uint32_t>(w.client_y));put(28,static_cast<std::uint32_t>(w.client_x)+w.width);put(32,static_cast<std::uint32_t>(w.client_y)+w.height);
                put(36,w.style);put(40,w.ex_style);put(44,w.active?1:0);put(48,(w.outer_width-std::min(w.outer_width,w.width))/2);
                put(52,static_cast<std::uint32_t>(std::max<std::int64_t>(0,std::int64_t{w.y}+w.outer_height-w.client_y-w.height)));
                put(56,w.class_atom,2);put(58,0x400,2); // Win32 視窗相容版本；不是宿主作業系統版本。
                memory.write(GuestAddress{arg(1)},bytes);result=1;
            }
        }else {const auto& w=*info;const auto x=s32(memory.load(GuestAddress{arg(1)},32)),y=s32(memory.load(GuestAddress{arg(1)+4},32));
            const bool per_monitor=symbol.ends_with("ForPerMonitorDPI");
            const auto left=per_monitor?w.x:w.client_x,top=per_monitor?w.y:w.client_y;
            const auto width=per_monitor?w.outer_width:w.width,height=per_monitor?w.outer_height:w.height;
            if((!per_monitor && (!width || !height)) || x<left || y<top || x>std::int64_t{left}+width || y>std::int64_t{top}+height)fail(87);
            else {memory.check(GuestAddress{arg(1)},8,Access::Write);result=1;} // 共用視窗模型目前為 96 DPI，兩個座標空間相同。
        }
    }
    else if(symbol=="GetWindowRect"){
        // 桌面視窗的矩形為主顯示器；整個虛擬桌面另由 SM_*VIRTUALSCREEN 提供。
        const auto desktop=gui_screen_area();
        std::int32_t x=desktop[0],y=desktop[1];std::uint32_t width=static_cast<std::uint32_t>(desktop[2]-desktop[0]),height=static_cast<std::uint32_t>(desktop[3]-desktop[1]);
        if(arg(0)!=gui_.desktop){const auto f=gui_.windows.find(arg(0));if(f==gui_.windows.end()){fail(1400);arg.return_to(state,0);return std::nullopt;}const auto origin=gui_client_origin(gui_,f->second.parent);x=static_cast<std::int32_t>(f->second.x+origin[0]);y=static_cast<std::int32_t>(f->second.y+origin[1]);const auto outer=gui_outer_size(f->second);width=outer[0];height=outer[1];}
        memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(x));memory.store(GuestAddress{arg(1)+4},32,static_cast<std::uint32_t>(y));memory.store(GuestAddress{arg(1)+8},32,static_cast<std::uint32_t>(x)+width);memory.store(GuestAddress{arg(1)+12},32,static_cast<std::uint32_t>(y)+height);result=1;
    } else if(symbol=="MapWindowPoints"){
        const auto valid=[&](std::uint64_t h){return !h || h==gui_.desktop || gui_.windows.contains(h);};
        if(!valid(arg(0)) || !valid(arg(1)))fail(1400);
        else if(d(3)>output_limit/8 || (d(3) && !arg(2)))fail(87);
        else {
            const auto from=gui_client_origin(gui_,arg(0)),to=gui_client_origin(gui_,arg(1));
            const auto mirrored=[&](std::uint64_t h){return gui_.windows.contains(h) && (gui_.windows.at(h).ex_style&0x400000U);};
            const bool fm=mirrored(arg(0)),tm=mirrored(arg(1));
            const auto fx=from[0]+(fm?gui_.windows.at(arg(0)).width:0),tx=to[0]+(tm?gui_.windows.at(arg(1)).width:0);
            const auto dx=fx-tx,dy=from[1]-to[1];
            memory.check(GuestAddress{arg(2)},static_cast<std::size_t>(d(3))*8,Access::Read);
            memory.check(GuestAddress{arg(2)},static_cast<std::size_t>(d(3))*8,Access::Write);
            for(std::uint64_t i=0;i<d(3);++i){
                const auto at=arg(2)+i*8;const auto x=s32(memory.load(GuestAddress{at},32)),y=s32(memory.load(GuestAddress{at+4},32));
                const auto mapped=dx+(fm?-static_cast<std::int64_t>(x):x);
                memory.store(GuestAddress{at},32,static_cast<std::uint32_t>(tm?-mapped:mapped));
                memory.store(GuestAddress{at+4},32,static_cast<std::uint32_t>(y+dy));
            }
            if(d(3)==2 && fm!=tm){const auto left=memory.load(GuestAddress{arg(2)},32),right=memory.load(GuestAddress{arg(2)+8},32);memory.store(GuestAddress{arg(2)},32,right);memory.store(GuestAddress{arg(2)+8},32,left);}
            result=(static_cast<std::uint32_t>(dx)&65535U)|((static_cast<std::uint32_t>(dy)&65535U)<<16);
        }
    } else if(symbol=="ScreenToClient" || symbol=="ClientToScreen"){
        auto h=arg(0);std::int64_t x=0,y=0;if(!gui_.windows.contains(h))fail(1400);else {
            const auto origin=gui_client_origin(gui_,h);x=origin[0];y=origin[1];
            if(symbol=="ScreenToClient"){x=-x;y=-y;}for(unsigned i=0;i<2;++i)memory.store(GuestAddress{arg(1)+i*4},32,static_cast<std::uint32_t>(s32(memory.load(GuestAddress{arg(1)+i*4},32))+(i?y:x)));result=1;
        }
    } else if(symbol=="MapDialogRect" || symbol=="OffsetRect"){
        const auto p=arg(symbol=="MapDialogRect"?1:0);for(unsigned i=0;i<4;++i){const auto v=s32(memory.load(GuestAddress{p+i*4},32));const auto n=symbol=="MapDialogRect"?(static_cast<std::int64_t>(v)*(gui_.windows.contains(arg(0))?(i%2?gui_.windows.at(arg(0)).dialog_base_y:gui_.windows.at(arg(0)).dialog_base_x):(i%2?16:8)))/(i%2?8:4):static_cast<std::int64_t>(v)+s32(arg(i%2?2:1));memory.store(GuestAddress{p+i*4},32,static_cast<std::uint32_t>(n));}result=1;
    } else if(symbol=="BeginDeferWindowPos"){
        if(s32(arg(0))<0)fail(87);
        else if(d(0)>65536)fail(8);
        else try {
            GuiWindowPositionBatch batch;batch.thread=threads_.current;batch.items.reserve(d(0));
            const auto handle=gui_.next_object++;gui_.deferred_positions.emplace(handle,std::move(batch));result=handle;
        }catch(const std::bad_alloc&){fail(8);}
    } else if(symbol=="DeferWindowPos" || symbol=="NtUserDeferWindowPosAndBand"){
        // 參考實作 共用標準定位批次，尾端兩個 band 參數保留原生 ABI。
        const auto batch=gui_.deferred_positions.find(arg(0));const auto window=gui_.windows.find(arg(1));
        if(batch==gui_.deferred_positions.end())fail(1405);
        else if(batch->second.thread!=threads_.current)fail(5);
        else {
            auto& pending=batch->second;const auto flags=d(7);
            auto after=arg(2);if(x86_ && after>=UINT32_MAX-1)after=static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(after)));
            std::uint32_t error=0;
            if(window==gui_.windows.end() || window->second.destroying)error=1400;
            else if(window->second.thread!=threads_.current)error=5;
            else if(!pending.items.empty() && pending.parent!=window->second.parent)error=87;
            else if(!(flags&4U) && after>1 && after<UINT64_MAX-1 && (!gui_.windows.contains(after) || gui_.windows.at(after).parent!=window->second.parent))error=1400;
            if(error){gui_.deferred_positions.erase(batch);fail(error);}
            else try {
                pending.parent=window->second.parent;
                const auto found=std::find_if(pending.items.begin(),pending.items.end(),[&](const auto& item){return item.window==arg(1);});
                GuiWindowPosition item;item.window=arg(1);item.after=after;item.x=s32(arg(3));item.y=s32(arg(4));
                item.width=static_cast<std::uint32_t>(std::max(0,s32(arg(5))));item.height=static_cast<std::uint32_t>(std::max(0,s32(arg(6))));item.flags=flags;
                if(found==pending.items.end())pending.items.push_back(item);
                else {
                    if(!(flags&4U))found->after=after;if(!(flags&2U)){found->x=item.x;found->y=item.y;}if(!(flags&1U)){found->width=item.width;found->height=item.height;}
                    // 多次指定同一 HWND 合併忽略旗標，保留最後有效的位置與尺寸。
                    constexpr auto ignore=1U|2U|4U|8U|0x10U|0x200U|0x400U;
                    found->flags=((found->flags&flags)&ignore)|((found->flags|flags)&~ignore);
                    if(flags&0x40U)found->flags&=~0x80U;if(flags&0x80U)found->flags&=~0x40U;
                }
                result=arg(0);
            }catch(const std::bad_alloc&){gui_.deferred_positions.erase(batch);fail(8);}
        }
    } else if(symbol=="EndDeferWindowPos" || symbol=="NtUserEndDeferWindowPosEx"){
        // 與 參考實作 一致，async 也在本次呼叫中完成視窗定位。
        const auto batch=gui_.deferred_positions.find(arg(0));
        if(batch==gui_.deferred_positions.end())fail(1405);
        else if(batch->second.thread!=threads_.current)fail(5);
        else {auto items=std::move(batch->second.items);gui_.deferred_positions.erase(batch);return start_gui_window_pos(state,memory,std::move(items));}
    } else if(symbol=="MoveWindow" || symbol=="SetWindowPos"){
        const bool move=symbol=="MoveWindow";
        // Windows 允許同程序的其他執行緒定位視窗：WM_WINDOWPOSCHANGING／NCCALCSIZE／WINDOWPOSCHANGED 在視窗所屬執行緒處理，
        // 呼叫端等到完成才返回（例如繪圖執行緒調整由專用視窗執行緒建立的子視窗）。沿用 sent-message 的 rpc 管線：
        // 以實際 API frame 辨識重試，接收端在自己的訊息迴圈中重新呼叫同一個 API。
        {
            auto pending=std::find_if(gui_.sent_messages.begin(),gui_.sent_messages.end(),[&](const auto& entry){
                const auto& request=entry.second;
                return request.rpc && request.sender==threads_.current && request.sender_stack==state.reg(Gpr::Rsp) && request.sender_rip==state.rip.value;
            });
            if(pending==gui_.sent_messages.end()){
                const auto target=gui_.windows.find(arg(0));
                if(target!=gui_.windows.end() && !target->second.destroying && target->second.thread!=threads_.current){
                    const auto receiver=threads_.items.find(target->second.thread);
                    if(receiver==threads_.items.end() || receiver->second.status==ThreadStatus::Exited){last_error_=1400;complete_call(state,memory,0);return {};}
                    if(gui_.sent_messages.size()>=8192){last_error_=1816;complete_call(state,memory,0);return {};}
                    GuestCallback callback;callback.target=state.rip.value;
                    for(unsigned i=0;i<(move?6U:7U);++i)callback.arguments.push_back(arg(i));
                    GuiSentMessage request;request.sender=threads_.current;request.receiver=target->second.thread;
                    request.sender_stack=state.reg(Gpr::Rsp);request.sender_rip=state.rip.value;request.rpc=std::move(callback);
                    pending=gui_.sent_messages.emplace(gui_.next_object++,std::move(request)).first;
                }
            }
            if(pending!=gui_.sent_messages.end()){
                if(pending->second.done){
                    const auto finished=pending->second;gui_.sent_messages.erase(pending);
                    threads_.items.at(threads_.current).wait={};
                    if(finished.error)last_error_=finished.error;
                    complete_call(state,memory,finished.error?0:finished.result);return {};
                }
                const auto token=pending->first;
                if(dispatch_gui_send(state,memory,0,false))return {};
                auto& sender=threads_.items.at(threads_.current);sender.wait={};sender.wait.kind=ThreadWaitKind::GuiSend;
                sender.wait.handles={token};sender.status=ThreadStatus::Waiting;schedule(state,memory);return {};
            }
        }
        GuiWindowPosition item;item.window=arg(0);
        // MoveWindow 等同 SetWindowPos(SWP_NOZORDER | SWP_NOACTIVATE [| SWP_NOREDRAW])：不啟用視窗。
        item.flags=move?(0x14U|(d(5)?0U:8U)):d(6);item.after=move?0:arg(1);
        if(x86_ && item.after>=UINT32_MAX-1)item.after=static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(item.after)));
        item.x=s32(arg(move?1:2));item.y=s32(arg(move?2:3));
        item.width=static_cast<std::uint32_t>(std::max(0,s32(arg(move?3:4))));item.height=static_cast<std::uint32_t>(std::max(0,s32(arg(move?4:5))));
        return start_gui_window_pos(state,memory,{item});
    } else if(symbol=="IsWindowVisible"){
        auto handle=arg(0);
        // WS_VISIBLE 只沿 parent 逐層判斷；owned popup 並不是 owner 的 child。
        for(std::size_t depth=0;handle && depth<=gui_.windows.size();++depth){
            if(handle==gui_.desktop){result=1;break;}
            const auto found=gui_.windows.find(handle);
            if(found==gui_.windows.end()){
                // 其他程序的視窗：HWND 在同一桌面全域有效，依共用視窗表沿 parent 判斷 WS_VISIBLE。
                const auto remote=shared_gui_window(handle,false);if(!remote || !(remote->style&0x10000000U))break;
                handle=remote->parent;if(!handle){result=1;break;}continue;
            }
            if(!(found->second.style&0x10000000U))break;
            handle=found->second.parent;if(!handle){result=1;break;}
        }
    } else if(symbol=="EnableWindow"){
        const auto window=gui_.windows.find(arg(0));
        if(window==gui_.windows.end() || window->second.destroying)fail(1400);
        else if(arg(1) && window->second.enabled)result=0;
        else {
            if(gui_.control_operations.size()>=128)throw HostCallFault("視窗啟用回呼超過上限");
            GuiControlOperation operation;operation.thread=threads_.current;operation.wide=window->second.unicode;
            operation.message={arg(0),arg(1)!=0,0,0xa};operation.enable=GuiControlOperation::Enable{arg(1)!=0,false};
            const auto token=gui_.next_object++;gui_.control_operations.emplace(token,std::move(operation));
            try{CallbackFrame frame;frame.value=token;(void)resume_gui_control(state,memory,frame,0);}
            catch(...){discard_gui_control(token);throw;}
            return std::nullopt;
        }
    } else if(symbol=="IsWindowEnabled" || symbol=="IsWindow" || symbol=="IsIconic" || symbol=="IsZoomed"){
        const auto f=gui_.windows.find(gui_expand_short_window(gui_,arg(0)));
        // HWND 在同一桌面跨程序有效：本程序沒有時查共用視窗表。CEF 的 GPU 程序建立 EGL 表面前以 IsWindow 檢查瀏覽器程序擁有的視窗，
        // 原本只查本程序而回 0，GPU 程序以結束碼 34 退出、Steam 停用 GPU 加速後「steamwebhelper 沒有回應」（11-23）。
        const auto remote=f==gui_.windows.end() && arg(0)?shared_gui_window(arg(0),false):std::nullopt;
        if(symbol=="IsWindow" && f==gui_.windows.end() && !remote && arg(0)>=0x10000 && arg(0)<0x0fffffff){
            static std::atomic<unsigned> reported{0};
            if(reported.fetch_add(1,std::memory_order_relaxed)<32)std::fprintf(stderr,"[iswindow_invalid] pid=%u thread=%llu hwnd=0x%llx\n",process_id(),static_cast<unsigned long long>(threads_.current),static_cast<unsigned long long>(arg(0)));
        }
        // 桌面視窗（GetDesktopWindow）不在視窗表內，但一律是有效、啟用、非最小化／最大化的視窗。
        if(arg(0) && arg(0)==gui_.desktop){if(symbol=="IsWindow" || symbol=="IsWindowEnabled")result=1;}
        else if(f!=gui_.windows.end()){if(symbol=="IsWindow")result=1;else if(symbol=="IsWindowEnabled")result=f->second.enabled?1:0;else if(symbol=="IsIconic")result=f->second.show_command==2;else if(symbol=="IsZoomed")result=f->second.show_command==3;}
        else if(remote){if(symbol=="IsWindow")result=1;else if(symbol=="IsWindowEnabled")result=remote->enabled?1:0;else if(symbol=="IsIconic")result=remote->show==2;else if(symbol=="IsZoomed")result=remote->show==3;}
    } else if(symbol=="SetFocus" || symbol=="GetFocus"){
        detail::trace_gui_lifecycle(symbol,gui_,process_id(),threads_.current,symbol=="SetFocus"?arg(0):0);
        result=gui_.focus;if(result && !input_connected(gui_.windows.at(result).thread))result=0;
        if(symbol=="SetFocus"){
            const auto found=gui_.windows.find(arg(0));
            if(arg(0) && found==gui_.windows.end())fail(1400);
            else if(found!=gui_.windows.end() && (!gui_window_input_enabled(gui_,arg(0)) || !input_connected(found->second.thread)))fail(87);
            else if(result!=arg(0)){
                std::vector<GuestCallback> callbacks;
                if(arg(0)){const auto root=gui_root_window(arg(0));if(root!=gui_.active)callbacks=activate_gui_window(root);}
                gui_.focus=arg(0);if(native_gui_)native_gui_->focus(arg(0));
                const auto old=gui_.windows.find(result);if(old!=gui_.windows.end() && old->second.procedure)callbacks.push_back({old->second.procedure,{result,8,arg(0),0}});
                if(found!=gui_.windows.end() && found->second.procedure)callbacks.push_back({found->second.procedure,{arg(0),7,result,0}});
                start_callbacks(state,memory,std::move(callbacks),Continuation::Return,result);return std::nullopt;
            }
        }
    } else if(symbol=="GetLastActivePopup"){
        const auto window=gui_.windows.find(arg(0));if(window==gui_.windows.end())fail(1400);
        else {
            result=arg(0);
            if(!window->second.parent && !window->second.owner){
                auto popup=window->second.last_active_popup;
                for(std::size_t depth=0;popup && depth<gui_.windows.size();++depth){
                    if(popup==arg(0)){result=window->second.last_active_popup;break;}
                    const auto owned=gui_.windows.find(popup);if(owned==gui_.windows.end() || owned->second.parent)break;popup=owned->second.owner;
                }
            }
        }
    } else if(symbol=="GetForegroundWindow" || symbol=="GetActiveWindow" || symbol=="SetForegroundWindow" || symbol=="SetActiveWindow"){
        detail::trace_gui_lifecycle(symbol,gui_,process_id(),threads_.current,symbol.starts_with("Set")?arg(0):0);
        result=gui_.active;if(result && gui_.windows.at(result).desktop_object!=thread_desktop_object(threads_.current))result=0;
        if(symbol=="GetActiveWindow" && result && !input_connected(gui_.windows.at(result).thread))result=0;
        if(symbol!="GetForegroundWindow" && symbol!="GetActiveWindow"){
            const auto found=gui_.windows.find(arg(0));
            if(found==gui_.windows.end() && (arg(0) || symbol=="SetForegroundWindow"))fail(1400);
            else if(found!=gui_.windows.end() && (!input_connected(found->second.thread) || found->second.desktop_object!=gui_.input_desktop || (symbol=="SetForegroundWindow" && gui_.foreground_locked)))fail(5);
            else {
                const auto previous=gui_.active;auto callbacks=activate_gui_window(arg(0));
                start_callbacks(state,memory,std::move(callbacks),Continuation::Return,symbol=="SetForegroundWindow"?1:previous);return std::nullopt;
            }
        }
    }
    else if(symbol=="CreateIconIndirect"){
        if(!arg(0))fail(87);
        else {
            const auto unit=x86_?4U:8U,mask_at=x86_?12U:16U;memory.check(GuestAddress{arg(0)},x86_?20:32,Access::Read);
            const auto mask_handle=memory.load(GuestAddress{arg(0)+mask_at},x86_?32:64),color_handle=memory.load(GuestAddress{arg(0)+mask_at+unit},x86_?32:64);
            const auto mask=gui_.bitmaps.find(mask_handle),color=gui_.bitmaps.find(color_handle);
            if(mask==gui_.bitmaps.end() || (color_handle && color==gui_.bitmaps.end()))fail(6);
            else if(mask->second.bits_per_pixel!=1 || (!color_handle && mask->second.height%2))fail(87);
            else if(std::any_of(gui_.contexts.begin(),gui_.contexts.end(),[&](const auto& item){return item.second.bitmap==mask_handle || (color_handle && item.second.bitmap==color_handle);}))fail(170);
            else {
                if(color_handle){import_dib_bitmap(memory,color_handle);if(rasters_.contains(color_handle))sync_raster_bitmap(memory,color_handle);}
                GuiIcon icon;icon.is_icon=memory.load(GuestAddress{arg(0)},32)!=0;icon.monochrome=!color_handle;icon.width=mask->second.width;icon.height=mask->second.height/(icon.monochrome?2U:1U);
                icon.hotspot_x=icon.is_icon?icon.width/2:static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+4},32));icon.hotspot_y=icon.is_icon?icon.height/2:static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+8},32));
                if(!icon.width || !icon.height || icon.width>256 || icon.height>256 || (!icon.is_icon && (icon.hotspot_x>=icon.width || icon.hotspot_y>=icon.height)) || (color_handle && (color->second.width!=icon.width || color->second.height!=icon.height)))fail(87);
                else {
                    const auto count=static_cast<std::size_t>(icon.width)*icon.height;icon.mask_pixels.reserve(mask->second.pixels.size());for(auto pixel:mask->second.pixels)icon.mask_pixels.push_back((pixel&0xffffffU)?1:0);
                    const bool alpha=color_handle && color->second.bits_per_pixel==32 && std::any_of(color->second.pixels.begin(),color->second.pixels.end(),[](auto pixel){return pixel>>24;});
                    icon.alpha=alpha;icon.rgba.resize(count);if(color_handle)icon.color_pixels=color->second.pixels;
                    for(std::size_t i=0;i<count;++i){const auto pixel=icon.monochrome?(icon.mask_pixels[count+i]?0xffffffU:0U):icon.color_pixels[i];const auto coverage=alpha?pixel>>24:icon.mask_pixels[i]?0U:255U;
                        auto rgb=pixel&0xffffffU;if(alpha && coverage && coverage<255){rgb=0;for(unsigned c=0;c<3;++c)rgb|=std::min(255U,((pixel>>(c*8))&255U)*255U/coverage)<<(c*8);}
                        icon.rgba[i]=rgb|(coverage<<24);}
                    finish_icon(icon);result=store_gui_icon(std::move(icon));
                }
            }
        }
    }
    else if(symbol=="CopyIcon"){
        const auto icon=gui_.icons.find(arg(0));if(icon==gui_.icons.end())fail(1402);else {auto copy=icon->second;copy.shared=false;result=gui_.next_object++;gui_.icons.emplace(result,std::move(copy));}
    }
    else if(symbol=="GetIconInfo"){
        const auto found=gui_.icons.find(arg(0));
        const auto system=found==gui_.icons.end()?resolve_system_cursor(gui_,arg(0)):std::nullopt;
        if(found==gui_.icons.end() && !system)fail(1402);else if(!arg(1))fail(87);
        else {
            const auto& icon=system?*system:found->second;const auto count=static_cast<std::size_t>(icon.width)*icon.height;
            if(icon.mask_pixels.size()!=count*(icon.monochrome?2U:1U) || (!icon.monochrome && icon.color_pixels.size()!=count))fail(50);
            else {
                const auto unit=x86_?4U:8U,mask_at=x86_?12U:16U;memory.check(GuestAddress{arg(1)},x86_?20:32,Access::Write);
                GuiBitmap mask{icon.width,icon.height*(icon.monochrome?2U:1U),std::vector<std::uint32_t>(icon.mask_pixels.size())};mask.bits_per_pixel=1;mask.stride=(icon.width+15)/16*2;
                for(std::size_t i=0;i<mask.pixels.size();++i)mask.pixels[i]=icon.mask_pixels[i]?0xffffffU:0;
                GuiBitmap color{icon.width,icon.height,icon.color_pixels};color.raw_alpha=true;const auto mask_handle=gui_.next_object++,color_handle=icon.monochrome?0:gui_.next_object++;
                gui_.bitmaps.emplace(mask_handle,std::move(mask));try{if(color_handle)gui_.bitmaps.emplace(color_handle,std::move(color));}catch(...){gui_.bitmaps.erase(mask_handle);throw;}
                memory.write(GuestAddress{arg(1)},std::vector<std::uint8_t>(x86_?20:32));memory.store(GuestAddress{arg(1)},32,icon.is_icon);memory.store(GuestAddress{arg(1)+4},32,icon.hotspot_x);memory.store(GuestAddress{arg(1)+8},32,icon.hotspot_y);
                memory.store(GuestAddress{arg(1)+mask_at},x86_?32:64,mask_handle);memory.store(GuestAddress{arg(1)+mask_at+unit},x86_?32:64,color_handle);result=1;
            }
        }
    }
    else if(symbol=="DestroyIcon" || symbol=="DestroyCursor" || symbol=="NtUserDestroyCursor"){
        const auto handle=arg(0);
        const bool native=symbol=="NtUserDestroyCursor";
        const auto icon=gui_.icons.find(handle);
        GuiIcon stock;
        if(icon==gui_.icons.end() && !resolve_gui_cursor(handle,stock))fail(1402);
        else if(!native && ((symbol=="DestroyIcon")!=(icon!=gui_.icons.end() && icon->second.is_icon)))fail(87);
        else {
            result=!native || threads_.input_queue(threads_.current).cursor!=handle;
            if(icon!=gui_.icons.end() && !icon->second.shared){
                release_cursor_frames(handle);
                for(auto& [id,thread]:threads_.items)if(thread.keyboard_queue.cursor==handle)thread.keyboard_queue.cursor=0;
                gui_.icons.erase(icon);
                if(gui_.cursor==handle)present_gui_cursor();
            }
        }
    }
    else if(symbol=="BringWindowToTop"){
        if(!gui_.windows.contains(arg(0)))fail(1400);
        else {start_callbacks(state,memory,{{resolve("user32.dll","SetWindowPos").value,{arg(0),0,0,0,0,0,3}}},Continuation::ReturnCallback);return std::nullopt;}
    }else if(symbol=="WindowFromDC"){
        if(arg(0)==0x10000000U)result=gui_.desktop;
        else if(arg(0)>=0x10000000U && gui_.windows.contains(arg(0)-0x10000000U))result=arg(0)-0x10000000U;
        else if(!gui_.contexts.contains(arg(0)))fail(6);
    }else if(symbol=="GetWindowDC" || symbol=="GetDC" || symbol=="GetDCEx"){
        const auto hwnd=arg(0);
        const auto window=gui_.windows.find(hwnd);
        const auto flags=symbol=="GetDCEx"?d(2):0U;
        const auto region=flags&0xc0U?arg(1):0;
        if(hwnd && hwnd!=gui_.desktop && window==gui_.windows.end())fail(1400);
        else if(region>1 && !gui_.regions.contains(region))fail(6);
        else {
            result=0x10000000U+(hwnd==gui_.desktop?0:hwnd);
            auto& dc=gui_.contexts[result];
            const bool frame=symbol=="GetWindowDC" || (flags&1U);
            if(dc.acquisition_region && dc.acquisition_region!=region)gui_.regions.erase(dc.acquisition_region);
            dc.acquisition_region=0;dc.acquisition_clip.reset();gui_refresh_dc_clip(dc);
            if(frame || dc.window_frame){
                if(icm_profiles_)icm_profiles_->release_dc(result);
                dc=GuiDc{};gui_.saved_contexts.erase(result);gui_.dc_objects[result]=0xb011;
                if(frame && window!=gui_.windows.end()){
                    const auto insets=gui_frame_insets(window->second);
                    dc.viewport_origin={-static_cast<std::int32_t>(insets.left),-static_cast<std::int32_t>(insets.top)};
                    dc.window_frame=true;
                }
            }
            gui_.dc_objects.try_emplace(result,0xb011);
            if(!frame && window!=gui_.windows.end() && (flags&0x18U)){
                dc.acquisition_clip=gui_visible_client_region(gui_,hwnd,gui_monitors(),(flags&0x10U)!=0,(flags&8U)!=0);
                gui_refresh_dc_clip(dc);
            }
            if(flags&0xc0U){
                // GetDCEx 的可見範圍是系統裁剪，SelectClipRgn 不可將它擴張。
                const auto surface=dc.acquisition_clip.value_or(window!=gui_.windows.end()?gui_client_region(window->second):GuiRegion{gui_screen_area()});
                auto input=region>1?gui_.regions.at(region):region==1?surface:GuiRegion{};
                if(region>1 && window!=gui_.windows.end()){
                    const auto origin=gui_client_origin(gui_,hwnd);
                    for(auto& rect:input)for(unsigned i=0;i<4;++i)
                        rect[i]=static_cast<std::int32_t>(std::clamp<std::int64_t>(rect[i]-origin[i%2],INT32_MIN,INT32_MAX));
                }
                dc.acquisition_region=region>1?region:0;
                dc.acquisition_clip=gui_region_combine(surface,input,(flags&0x80U)?1:4);
                gui_refresh_dc_clip(dc);
            }
        }
    }
    else if(symbol=="ReleaseDC"){
        const auto dc=arg(1);
        const bool window_dc=dc==0x10000000U || (dc>=0x10000000U && gui_.windows.contains(dc-0x10000000U));
        if(!window_dc || !gui_.dc_objects.contains(dc)){arg.return_to(state,0);return std::nullopt;}
        auto found=gui_.contexts.find(dc);
        if(found!=gui_.contexts.end()){
            if(found->second.acquisition_region)gui_.regions.erase(found->second.acquisition_region);
            found->second.acquisition_region=0;found->second.acquisition_clip.reset();
            const auto window=gui_.windows.find(dc-0x10000000U);
            const auto cls=window==gui_.windows.end()?gui_.classes.end():gui_.classes.find(window->second.class_name);
            const bool retained=cls!=gui_.classes.end() && (cls->second.style&0x60U);
            if(found->second.window_frame || !retained){
                if(icm_profiles_)icm_profiles_->release_dc(dc);
                gui_.saved_contexts.erase(dc);
                found->second.color_space=0;found->second.icm_profile.clear();found->second.icm_mode=1;
            }
            if(found->second.window_frame){found->second=GuiDc{};gui_.dc_objects[arg(1)]=0xb011;}
            found->second.application_clip.reset();found->second.meta_clip.reset();
            gui_refresh_dc_clip(found->second);
        }
        result=1;
    }
    else if(symbol=="GetSysColor")result=gui_system_color(d(0));
    else if(symbol=="GetSysColorBrush")result=gui_system_paint_object(gui_,d(0),false);
    else if(symbol=="GetDoubleClickTime" || symbol=="GetCaretBlinkTime")result=gui_timing(memory,symbol=="GetCaretBlinkTime");
    else if(symbol=="SetDoubleClickTime" || symbol=="SetCaretBlinkTime"){set_gui_timing(memory,symbol=="SetCaretBlinkTime",d(0));result=1;}
    else if(symbol=="GetMessageTime" || symbol=="GetMessagePos" || symbol=="GetMessageExtraInfo" || symbol=="SetMessageExtraInfo"){
        auto& thread=threads_.items.at(threads_.current);
        const auto offset=symbol=="GetMessageTime"?X64ARM_MESSAGE_TIME:symbol=="GetMessagePos"?X64ARM_MESSAGE_POSITION:X64ARM_MESSAGE_EXTRA;
        const auto width=static_cast<std::uint8_t>(offset==X64ARM_MESSAGE_EXTRA && !x86_?64:32);
        const auto cell=gui_message_cell(thread,x86_,static_cast<unsigned>(offset));
        if(thread.teb)result=memory.load(cell,width);
        else result=offset==X64ARM_MESSAGE_EXTRA?thread.message_extra:offset==X64ARM_MESSAGE_POSITION?thread.message_position:thread.message_time;
        if(symbol=="SetMessageExtraInfo"){
            thread.message_extra=arg(0);
            if(thread.teb)memory.store(cell,width,thread.message_extra);
        }
    }
    else if(symbol.starts_with("GetCharWidth32") || symbol.starts_with("GetCharABCWidthsFloat"))
        return invoke_fonts(state,memory,service);
    else if(symbol=="SelectObject"){auto& value=gui_.dc_objects[arg(0)];result=value?value:0xb011;value=arg(1);}
    else if(symbol=="CreateFontA" || symbol=="CreateFontW"){
        std::vector<std::uint8_t> bytes(wide?92:60);for(unsigned i=0;i<5;++i)for(unsigned j=0;j<4;++j)bytes[i*4+j]=static_cast<std::uint8_t>(d(i)>>(j*8));for(unsigned i=5;i<13;++i)bytes[20+i-5]=static_cast<std::uint8_t>(d(i));
        if(arg(13)){const auto face=read(arg(13)).substr(0,31);if(wide){const auto data=utf16_bytes(face);std::copy(data.begin(),data.end(),bytes.begin()+28);}else {const auto text=utf16_to_ansi(face);std::copy_n(text.begin(),ansi_prefix_length(text,31),bytes.begin()+28);}}
        result=gui_.next_object++;gui_.fonts[result]=std::move(bytes);if(const auto font=gui_font(gui_,result);font.native)gui_.font_natives[result]=font.native;
    }
    else if(symbol.starts_with("CreateFontIndirect")){const auto bytes=wide?92U:60U;std::vector<std::uint8_t> data(bytes);memory.read(GuestAddress{arg(0)},data);result=gui_.next_object++;gui_.fonts[result]=std::move(data);if(const auto font=gui_font(gui_,result);font.native)gui_.font_natives[result]=font.native;}
    else if(symbol=="GetObjectA" || symbol=="GetObjectW")try{
        const auto bitmap=gui_.bitmaps.find(arg(0));
        if(bitmap!=gui_.bitmaps.end() || arg(0)==0xb015){
            GuiBitmap stock_bitmap;
            stock_bitmap.width=stock_bitmap.height=stock_bitmap.bits_per_pixel=1;stock_bitmap.stride=2;
            const auto& item=bitmap==gui_.bitmaps.end()?stock_bitmap:bitmap->second;
            const bool pattern=gui_.brush_owns_bitmap(arg(0));
            const auto public_bits=pattern?0:item.dib_address;
            const auto stride=(!pattern && item.stride)?item.stride:(item.width*item.bits_per_pixel+15)/16*2;
            const auto bitmap_size=x86_?24U:32U,dib_size=x86_?84U:104U;const auto size=public_bits && s32(arg(1))>=static_cast<std::int32_t>(dib_size)?dib_size:bitmap_size;
            if(!arg(2))result=bitmap_size;
            else if(s32(arg(1))>=static_cast<std::int32_t>(size)){
                // BITMAP / DIBSECTION 依客體指標寬度對齊；A/W 佈局相同。
                std::array<std::uint8_t,104> bytes{};
                const auto put=[&](unsigned at,unsigned count,std::uint64_t value){for(unsigned i=0;i<count;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
                put(4,4,item.width);put(8,4,item.height);put(12,4,stride);put(16,2,1);put(18,2,item.bits_per_pixel);put(x86_?20:24,x86_?4:8,public_bits);
                if(size==dib_size){put(bitmap_size,4,40);put(bitmap_size+4,4,item.width);put(bitmap_size+8,4,static_cast<std::uint32_t>(item.signed_height));put(bitmap_size+12,2,1);put(bitmap_size+14,2,item.bits_per_pixel);put(bitmap_size+16,4,item.dib_compression);put(bitmap_size+20,4,static_cast<std::uint64_t>(item.stride)*item.height);put(bitmap_size+32,4,item.dib_palette.size());if(item.dib_compression==3)for(unsigned i=0;i<3;++i)put(bitmap_size+40+i*4,4,item.dib_masks[i]);put(x86_?76:88,x86_?4:8,item.dib_section);put(x86_?80:96,4,item.dib_offset);}
                memory.write(GuestAddress{arg(2)},std::span(bytes).first(size));result=size;
            }
        }else if(gui_.palettes.contains(arg(0)) || arg(0)==0xb00f){
            if(!arg(2))result=2;
            else if(s32(arg(1))>=2){memory.store(GuestAddress{arg(2)},16,arg(0)==0xb00f?20:gui_.palettes.at(arg(0)).entries.size());result=2;}
        }else if(gui_.fonts.contains(arg(0)) || (arg(0)>=0xb00a && arg(0)<=0xb011 && arg(0)!=0xb00f)){
            const auto size=wide?92U:60U;std::vector<std::uint8_t> data(size);if(gui_.fonts.contains(arg(0))){
                const auto& src=gui_.fonts.at(arg(0));std::copy_n(src.begin(),std::min<std::size_t>(28,src.size()),data.begin());
                const auto family=gui_font(gui_,arg(0)).face;
                if(wide){auto count=std::min<std::size_t>(31,family.size());if(count && family[count-1]>=0xd800 && family[count-1]<=0xdbff)--count;const auto bytes=utf16_bytes(family.substr(0,count));std::copy(bytes.begin(),bytes.end(),data.begin()+28);}
                else {const auto text=utf16_to_ansi(family);const auto count=ansi_prefix_length(text,31);std::copy_n(text.begin(),count,data.begin()+28);}
            }else {data[0]=0xf3;data[1]=data[2]=data[3]=0xff;data[16]=0x90;data[17]=1;}
            if(!arg(2))result=size;else if(d(1)>=size){memory.write(GuestAddress{arg(2)},data);result=size;}
        }else if(gui_.pens.contains(arg(0)) || (arg(0)>=0xb006 && arg(0)<=0xb008) || arg(0)==0xb013){
            const auto h=arg(0);
            const auto found=gui_.pen_definitions.find(h);
            GuiState::PenDefinition pen;
            if(found!=gui_.pen_definitions.end())pen=found->second;
            else{
                pen.style=h==0xb008?5U:0U;
                pen.width=gui_.pen_widths.contains(h)?static_cast<unsigned>(gui_.pen_widths.at(h)):1U;
            }
            const auto color=gui_.pens.contains(h)?gui_.pens.at(h):h==0xb006?0xffffffU:0U;
            const unsigned entries=x86_?24U:28U;
            const bool null_extended=h==0xb008 && arg(2) && d(1)==(x86_?28U:32U);
            const auto size=null_extended?d(1):pen.extended?entries+4*pen.count:16U;
            if(!arg(2))result=size;
            else if(d(1)>=size){
                std::vector<std::uint8_t> bytes(size);
                const auto put=[&](unsigned at,std::uint64_t value,unsigned count=4){
                    for(unsigned i=0;i<count;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(i*8));
                };
                put(0,pen.style);put(4,null_extended?0:pen.width);put(12,color);
                if(pen.extended || null_extended){
                    put(8,pen.brush_style);put(16,pen.client_hatch,x86_?4:8);put(entries-4,pen.count);
                    for(unsigned i=0;i<pen.count;++i)put(entries+4*i,pen.entries[i]);
                }
                memory.write(GuestAddress{arg(2)},bytes);result=size;
            }
        }else if(gui_.brushes.contains(arg(0)) || (arg(0)>=0xb000 && arg(0)<=0xb005) || arg(0)==0xb012){
            // LOGBRUSH：lbStyle（BS_SOLID 0／BS_NULL 1／BS_HATCHED 2／BS_PATTERN 3）、lbColor、lbHatch（ULONG_PTR：陰影樣式或圖樣點陣圖）。
            const unsigned size=x86_?12U:16U;const auto handle=arg(0);std::uint32_t style=0,color=0;std::uint64_t hatch=0;
            if(const auto found=gui_.brushes.find(handle);found!=gui_.brushes.end()){
                color=found->second;
                if(const auto hatched=gui_.brush_hatches.find(handle);hatched!=gui_.brush_hatches.end()){style=2;hatch=static_cast<std::uint32_t>(hatched->second);}
                else if(gui_.brush_pattern(handle)){
                    style=gui_.brush_pattern_usage(handle)==GuiState::bitmap_pattern_usage?3:5;color=0;
                    const auto description=gui_.brush_pattern_descriptions.find(handle);
                    if(description!=gui_.brush_pattern_descriptions.end())hatch=description->second[1];
                }
            }else if(handle==0xb005)style=1;
            else if(handle==0xb012)color=0xffffff;   // DC_BRUSH 的預設色
            else {constexpr std::array<std::uint32_t,5> stock{0xffffff,0xc0c0c0,0x808080,0x404040,0};color=stock[handle-0xb000];}
            if(!arg(2))result=size;
            else if(d(1)>=size){memory.store(GuestAddress{arg(2)},32,style);memory.store(GuestAddress{arg(2)+4},32,color);memory.store(GuestAddress{arg(2)+8},x86_?32:64,hatch);result=size;}
        }else fail(6);
    }catch(const MemoryFault&){fail(998);}
    else if(symbol.starts_with("GetTextExtent"))try{
        const bool ex=symbol.starts_with("GetTextExtentEx");const auto count=d(2);if(!gui_.contexts.contains(arg(0)) && !gui_.dc_objects.contains(arg(0)) &&
           !(arg(0)>=0x10000000 && gui_.windows.contains(arg(0)-0x10000000))){
            fail(6);arg.return_to(state,0);return std::nullopt;
        }
        if(count>1048576 || (count && !arg(1)) || !arg(ex?6:3)){
            fail(87);arg.return_to(state,0);return std::nullopt;
        }
        if(count)memory.check(GuestAddress{arg(1)},static_cast<std::size_t>(count)*(wide?2:1),Access::Read);
        const auto p=arg(ex?6:3);memory.check(GuestAddress{p},8,Access::Write);
        if(ex){if(arg(4))memory.check(GuestAddress{arg(4)},4,Access::Write);if(arg(5))memory.check(GuestAddress{arg(5)},static_cast<std::size_t>(count)*4,Access::Write);}
        const auto font=selected_font();const auto metrics=font_metrics(font);std::u16string text;std::vector<std::size_t> ends;
        if(wide){for(std::uint64_t i=0;i<count;++i)text.push_back(static_cast<char16_t>(memory.load(GuestAddress{arg(1)+i*2},16)));}
        else {std::string bytes(count,'\0');for(std::uint64_t i=0;i<count;++i)bytes[static_cast<std::size_t>(i)]=static_cast<char>(memory.load(GuestAddress{arg(1)+i},8));
            // 與 ExtTextOutA 相同依字型字元集（ACP 為 UTF-8 時為 UTF-8）解碼；ends 為每個來源位元組所屬字元結束時的 UTF-16 長度。
            std::vector<std::uint8_t> sizes;text=gdi_decode_ansi_text(bytes,font.charset,&sizes);
            for(std::size_t i=0;i<sizes.size();++i){if(!sizes[i])continue;auto end=i+1;while(end<sizes.size() && !sizes[end])++end;for(unsigned j=0;j<sizes[i];++j)ends.push_back(end);}}
        // SetTextCharacterExtra 與 SetTextJustification 的逐字間距加在各字元之後，寬度與各字元累計位置一併計入。
        const auto spacing=[&]{const auto context=gui_.contexts.find(arg(0));return context==gui_.contexts.end()?std::vector<std::int32_t>(text.size()):gui_text_spacing(context->second,text);}();
        std::int32_t total_spacing=0;for(const auto value:spacing)total_spacing+=value;
        const auto width=text_width(font,text)+total_spacing;memory.store(GuestAddress{p},32,static_cast<std::uint32_t>(width));memory.store(GuestAddress{p+4},32,static_cast<std::uint32_t>(metrics.height));
        if(ex){std::vector<std::int32_t> advances;if(native_gui_)if(const auto native=native_gui_->text_advances(font,text))advances=*native;
            if(advances.size()!=text.size()){advances.resize(text.size());std::int32_t extent=0;for(std::size_t i=0;i<text.size();++i){extent+=text_width(font,std::u16string(1,text[i]));advances[i]=extent;}}
            std::int32_t accumulated=0;for(std::size_t i=0;i<advances.size();++i){accumulated+=i<spacing.size()?spacing[i]:0;advances[i]+=accumulated;}
            std::uint32_t fit=0;for(std::size_t i=0;i<count;++i){const auto end=wide?i+1:ends[i];const auto extent=end?advances[end-1]:0;if(arg(5))memory.store(GuestAddress{arg(5)+i*4},32,static_cast<std::uint32_t>(extent));if(extent<=s32(arg(3)) && (wide || i+1==count || ends[i+1]!=end))fit=static_cast<std::uint32_t>(i+1);}
            if(arg(4))memory.store(GuestAddress{arg(4)},32,fit);}result=1;
    }catch(const MemoryFault&){fail(998);}
    else if(symbol.starts_with("GetTextMetrics"))return invoke_fonts(state,memory,service);
    else return invoke_gui_extra(state,memory,service);
    arg.return_to(state,result);return std::nullopt;
}
}
