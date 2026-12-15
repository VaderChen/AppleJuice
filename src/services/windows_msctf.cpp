// msctf.dll／msctfmonitor.dll：文字服務架構（TSF）。
// - 執行緒管理員（TF_CreateThreadMgr、TF_GetThreadMgr、CoCreateInstance(CLSID_TF_ThreadMgr)）每個客體執行緒一個：
//   ITfThreadMgr／Ex、ITfSource（執行緒管理員事件、執行緒焦點、啟用語言設定檔、按鍵追蹤、UI 元素、設定檔啟用）、
//   ITfKeystrokeMgr（每個用戶端識別碼一個按鍵事件接收器、前景接收器、保留按鍵）、ITfMessagePump（轉給 user32）、
//   ITfUIElementMgr、ITfSourceSingle（功能提供者）、ITfClientId、ITfCompartmentMgr。
// - 文件管理員：最多兩層內容的堆疊，推入第一層時 OnInitDocumentMgr、彈出最後一層時 OnUninitDocumentMgr；
//   AssociateFocus 把視窗與文件管理員關聯，焦點視窗改變時（GetFocus、IsThreadFocus、訊息幫浦與按鍵處理時核對）更新焦點並通知。
// - 內容（msctf_context.inc）：以 ITextStoreACP 為文件來源（推入時 AdviseSink 本內容的 ITextStoreACPSink），
//   RequestEditSession 經文字存放區的鎖定（同步或非同步）呼叫 ITfEditSession::DoEditSession；沒有文字存放區的內容是唯讀空文件。
//   範圍（ITfRange／ITfRangeACP）以 ACP 位置與重力記錄，文字變更時調整；屬性、應用程式屬性（RequestAttrsAtPosition）、
//   追蹤屬性、檢視、組字（ITfContextOwnerCompositionServices）、InsertAtSelection、範圍備份、編輯紀錄與 ITfTextEditSink 通知。
// - 隔間：全域、執行緒、文件與內容各自一組；VT_I4／VT_BSTR／VT_UNKNOWN 值，變更時通知 ITfCompartmentEventSink。
//   鍵盤開關（GUID_COMPARTMENT_KEYBOARD_OPENCLOSE）與輸入模式（轉換、句子）和焦點視窗的 IMM 輸入內容雙向對應
//   （ImmGetOpenStatus／ImmSetOpenStatus、ImmGetConversionStatus／ImmSetConversionStatus），與 imm32 共用狀態。
// - 輸入處理器設定檔：鍵盤配置設定檔來自 GetKeyboardLayoutList／GetKeyboardLayout，ActivateProfile 以 ActivateKeyboardLayout 切換；
//   文字服務（TIP）的登錄、語言設定檔、啟用與預設值保存在程序內；啟用 TIP 設定檔時以 CoCreateInstance 建立並呼叫
//   ITfTextInputProcessor::Activate，通知 ITfInputProcessorProfileActivationSink 與 ITfActiveLanguageProfileNotifySink。
// - 語言列管理員與項目管理員（項目、項目接收器、狀態）、類別管理員（類別、描述、DWORD、GUID 原子）、
//   顯示屬性管理員（列舉 GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER 類別的提供者 ITfDisplayAttributeProvider）。
// - InitLocalMsCtfMonitor／UninitLocalMsCtfMonitor：記錄啟用狀態；ILMCM_LANGUAGEBAROFF 隱藏語言列。
// 限制：macOS 沒有 Windows 文字服務，預設沒有 TIP 設定檔；宿主輸入法的組字仍經 imm32 的訊息送達。
// 登錄（TIP、類別）只在程序內有效，不寫入登錄檔。ITextStoreACPServices 的屬性序列化回 E_NOTIMPL。
// 不支援跨執行緒封送（GetThreadMarshalInterface 只接受目前執行緒）與語言列浮動視窗。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "msctf_interfaces.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using namespace msctf;
using Task=service_callback::Task<std::uint64_t>;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}
bool failed(std::uint64_t hr){return (hr&0x80000000ULL)!=0;}

constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_pointer=0x80004003U,e_nointerface=0x80004002U,
    e_notimpl=0x80004001U,e_fail=0x80004005U,e_unexpected=0x8000FFFFU,s_false=1,class_e_noaggregation=0x80040110U,
    connect_e_cannotconnect=0x80040202U,connect_e_noconnection=0x80040200U,connect_e_advise_limit=0x80040201U,
    co_e_notinitialized=0x800401F0U,regdb_e_classnotreg=0x80040154U;
constexpr std::uint32_t tf_e_stackfull=0x80040501U,tf_e_notownedrange=0x80040502U,tf_e_noprovider=0x80040503U,
    tf_e_disconnected=0x80040504U,tf_e_already_exists=0x80040506U,
    tf_e_invalidpos=0x80040200U,tf_e_nolock=0x80040201U,tf_e_noobject=0x80040202U,tf_e_synchronous=0x80040208U,tf_e_readonly=0x80040209U,
    tf_e_noselection=0x80040205U,tf_e_nolayout=0x80040206U,tf_s_async=0x00040300U;
constexpr std::uint16_t vt_empty=0,vt_i4=3,vt_bstr=8,vt_unknown=13;

enum class Kind {ThreadMgr,DocumentMgr,Context,Range,Property,Compartment,CompartmentMgr,Enum,Profiles,LangBarMgr,LangBarItemMgr,
    CategoryMgr,DisplayAttributeMgr,View,Composition,EditRecord,Backup,Factory};
// 每種物件的介面槽（介面指標＝區塊＋槽×指標大小）；第 0 槽是 IUnknown 識別。
constexpr std::string_view f_thread="internal-msctf-thread",f_source="internal-msctf-source",f_keystroke="internal-msctf-keystroke",
    f_pump="internal-msctf-pump",f_ui="internal-msctf-ui",f_single="internal-msctf-source-single",f_client="internal-msctf-client",
    f_compartments="internal-msctf-compartments",f_compartment="internal-msctf-compartment",f_document="internal-msctf-document",
    f_context="internal-msctf-context",f_composition_services="internal-msctf-composition-services",f_insert="internal-msctf-insert",
    f_store_sink="internal-msctf-store-sink",f_store_services="internal-msctf-store-services",f_range="internal-msctf-range",
    f_property="internal-msctf-property",f_enum="internal-msctf-enum",f_enum_std="internal-msctf-enum-std",f_profiles="internal-msctf-profiles",
    f_profile_mgr="internal-msctf-profile-mgr",f_langbar="internal-msctf-langbar",f_items="internal-msctf-langbar-items",
    f_category="internal-msctf-category",f_display="internal-msctf-display",f_view="internal-msctf-view",
    f_composition="internal-msctf-composition",f_composition_view="internal-msctf-composition-view",f_edit_record="internal-msctf-edit-record",
    f_backup="internal-msctf-backup",f_factory="internal-msctf-factory";
std::span<const std::string_view> families_of(Kind k){
    static constexpr std::string_view thread[]{f_thread,f_source,f_keystroke,f_pump,f_ui,f_single,f_client,f_compartments},
        document[]{f_document,f_source,f_compartments},
        context[]{f_context,f_source,f_composition_services,f_insert,f_compartments,f_store_sink,f_single,f_store_services},
        range[]{f_range},property[]{f_property},compartment[]{f_compartment,f_source},compartments[]{f_compartments},enumerator[]{f_enum,f_enum_std},
        profiles[]{f_profiles,f_profile_mgr,f_source},langbar[]{f_langbar},items[]{f_items},category[]{f_category},display[]{f_display},
        view[]{f_view},composition[]{f_composition,f_composition_view},edit_record[]{f_edit_record},backup[]{f_backup},factory[]{f_factory};
    switch(k){
    case Kind::ThreadMgr:return thread;case Kind::DocumentMgr:return document;case Kind::Context:return context;
    case Kind::Range:return range;case Kind::Property:return property;case Kind::Compartment:return compartment;
    case Kind::CompartmentMgr:return compartments;case Kind::Enum:return enumerator;case Kind::Profiles:return profiles;
    case Kind::LangBarMgr:return langbar;case Kind::LangBarItemMgr:return items;case Kind::CategoryMgr:return category;
    case Kind::DisplayAttributeMgr:return display;case Kind::View:return view;case Kind::Composition:return composition;
    case Kind::EditRecord:return edit_record;case Kind::Backup:return backup;default:return factory;
    }
}
constexpr Kind all_kinds[]{Kind::ThreadMgr,Kind::DocumentMgr,Kind::Context,Kind::Range,Kind::Property,Kind::Compartment,Kind::CompartmentMgr,
    Kind::Enum,Kind::Profiles,Kind::LangBarMgr,Kind::LangBarItemMgr,Kind::CategoryMgr,Kind::DisplayAttributeMgr,Kind::View,Kind::Composition,
    Kind::EditRecord,Kind::Backup,Kind::Factory};

struct Sink {std::uint32_t cookie{};Guid iid{};std::uint64_t unknown{};};
struct Preserved {Guid guid{};std::uint32_t vk{},modifiers{},client{};std::u16string description;};
struct ThreadData {
    std::uint64_t thread{};std::uint32_t activations{},client{},flags{};
    std::uint64_t focus{};                                   // 焦點文件管理員（持有參考）
    std::vector<std::uint64_t> documents;                    // 已建立的文件管理員（不持有參考）
    std::map<std::uint64_t,std::uint64_t> associations;      // 視窗 → 文件管理員（持有參考）
    std::uint64_t focus_window{};bool focus_synced{};
    bool focus_associated{};                                 // 目前焦點來自 AssociateFocus 的關聯（視窗焦點移走時跟著清除）
    std::map<std::uint32_t,std::uint64_t> key_sinks;         // 用戶端識別碼 → ITfKeyEventSink（持有參考）
    std::uint32_t foreground{};
    std::vector<Preserved> preserved;
    std::map<std::uint32_t,std::uint64_t> elements;std::uint32_t next_element{1}; // UI 元素（持有參考）
    std::map<std::uint32_t,std::uint64_t> providers;         // 用戶端識別碼 → ITfFunctionProvider（持有參考）
    std::uint64_t tip{};Guid tip_clsid{};std::uint32_t tip_client{}; // 已啟用的 TIP（ITfTextInputProcessor，持有參考）
};
struct Edit {std::int32_t start{},old_end{},new_end{};};
// waiting：RequestEditSession 仍在等待結果（由它讀取結果並釋放工作階段）；否則由 grant 在執行後釋放。
struct Request {std::uint64_t session{};std::uint32_t flags{},client{};bool done{};std::uint64_t result{};bool waiting{};};
struct Span {std::int32_t start{},end{};std::uint64_t value{};}; // value：客體 VARIANT 區塊
struct ContextData {
    std::uint64_t document{},thread{};std::uint32_t client{},flags{};
    std::uint64_t store{},owner{};       // ITextStoreACP 或 ITfContextOwner（持有參考）
    bool advised{},pushed{};
    std::uint32_t cookie{},lock{},session_client{};     // 目前編輯工作階段的編輯 Cookie、鎖定旗標與用戶端
    std::uint32_t next_cookie{0x100};
    std::deque<std::uint64_t> queue;     // 等待鎖定的工作階段（請求區塊序號）
    std::map<std::uint64_t,Request> requests;std::uint64_t next_request{1};
    bool notify_pending{};               // 已要求非同步讀取鎖定來送 OnEndEdit
    std::map<Guid,std::uint64_t> properties; // 屬性物件（持有參考）
    std::vector<std::uint64_t> ranges;   // 存活範圍（不持有參考）
    std::vector<std::uint64_t> compositions; // 進行中組字（持有參考）
    std::vector<std::uint64_t> terminations; // 等待讀寫鎖定後終止的組字（持有參考）
    std::uint64_t view{};                // 檢視（持有參考）
    std::vector<Edit> edits;bool selection_changed{};
};
struct RangeData {std::uint64_t context{};std::int32_t start{},end{};std::uint32_t gravity_start{},gravity_end{1};};
struct PropertyData {std::uint64_t context{};Guid guid{};int mode{}; // 0 一般、1 應用程式屬性、2 追蹤屬性
    std::vector<Span> spans;std::vector<std::uint64_t> tracked;std::vector<Guid> app_tracked;};
struct CompartmentData {Guid guid{};int imm{};std::uint64_t value{};std::uint32_t owner{};std::uint64_t thread{};};
// 列舉：介面指標（持有參考）或固定大小紀錄；紀錄可在 variant_offset 處帶客體 VARIANT（variants，Next 時以 VariantCopy 複製）。
struct EnumData {Guid iid{};std::size_t element{};bool interfaces{};std::vector<std::uint64_t> pointers;std::vector<std::vector<std::uint8_t>> records;
    std::vector<std::uint64_t> variants;std::size_t variant_offset{};std::size_t position{};};
// ending：結束通知進行中（防止重入，通知期間組字仍可用）；ended：已結束，GetRange／Shift 回 E_UNEXPECTED。
struct CompositionData {std::uint64_t context{},range{},sink{};std::uint32_t client{};bool ended{},ending{};};
struct EditRecordData {std::uint64_t context{};bool selection{};std::vector<Edit> edits;};
struct BackupData {std::uint64_t context{},range{};std::u16string text;}; // range：隨編輯移動的原範圍（持有參考）
struct Object {
    Kind kind{};std::uint32_t refs{1};
    std::vector<Sink> sinks;std::map<Guid,std::uint64_t> compartments; // 隔間（持有參考）
    ThreadData thread;std::uint64_t owner_thread{};std::vector<std::uint64_t> stack; // 文件管理員：內容堆疊（持有參考）
    ContextData context;RangeData range;PropertyData property;CompartmentData compartment;EnumData enumeration;
    CompositionData composition;EditRecordData record;BackupData backup;
    std::vector<std::pair<Guid,std::uint64_t>> items;  // 語言列項目（持有參考）
    Guid clsid{};std::uint64_t window_thread{};
};
struct TipProfile {Guid clsid{},profile{};std::uint16_t langid{};std::u16string description,icon_file;std::uint32_t icon_index{};bool enabled{true},by_default{true};};
struct Category {Guid clsid{},category{},item{};};
}

struct MsctfState {
    std::map<std::uint64_t,Object> objects;std::map<std::string,std::uint64_t,std::less<>> vtables;
    std::map<std::uint64_t,std::uint64_t> threads;   // 客體執行緒 → 執行緒管理員（不持有參考）
    std::map<std::uint64_t,std::uint64_t> item_mgrs; // 客體執行緒 → 語言列項目管理員（不持有參考）
    std::uint64_t global_compartments{};             // 全域隔間管理員（狀態持有一個參考）
    std::map<Guid,std::uint32_t> client_ids;std::uint32_t next_client{1};std::uint32_t next_cookie{1};
    std::set<Guid> registered;std::vector<TipProfile> profiles;std::map<std::uint16_t,std::pair<Guid,Guid>> defaults;
    std::vector<Category> categories;std::map<std::pair<Guid,Guid>,std::u16string> descriptions;std::map<std::pair<Guid,Guid>,std::uint32_t> dwords;
    std::vector<Guid> atoms;
    std::map<std::uint32_t,std::pair<std::uint64_t,std::uint64_t>> langbar_sinks; // cookie → (ITfLangBarEventSink, 執行緒)
    std::uint32_t floating{8};bool monitor{};
};

namespace {
// 方法引數規格：p＝指標大小（指標、HWND、WPARAM、LPARAM、HKL），d＝32 位元（DWORD、LONG、ULONG、BOOL、LANGID、列舉、TfClientId、TfEditCookie）。
void add(std::vector<WindowsServiceDescriptor>& r,std::string_view family,std::string_view name,std::string_view spec,unsigned first=1){
    std::uint32_t narrow=0;
    for(std::size_t i=0;i<spec.size();++i)if(spec[i]=='d')narrow|=1U<<(i+first);
    r.push_back({family,name,static_cast<unsigned>(spec.size()+first),0,0,narrow});
}
void unknown(std::vector<WindowsServiceDescriptor>& r,std::string_view f){add(r,f,"QueryInterface","pp");add(r,f,"AddRef","");add(r,f,"Release","");}
}

std::span<const WindowsServiceDescriptor> msctf_service_descriptors(){
    static const std::vector<WindowsServiceDescriptor> rows=[]{
        std::vector<WindowsServiceDescriptor> r;
        for(const auto name:{"TF_CreateThreadMgr","TF_GetThreadMgr","TF_CreateInputProcessorProfiles","TF_CreateLangBarMgr","TF_CreateLangBarItemMgr",
                             "TF_CreateCategoryMgr","TF_CreateDisplayAttributeMgr","TF_GetGlobalCompartment"})add(r,"msctf.dll",name,"p",0);
        add(r,"msctfmonitor.dll","InitLocalMsCtfMonitor","d",0);add(r,"msctfmonitor.dll","UninitLocalMsCtfMonitor","",0);
        add(r,"msctfmonitor.dll","UnInitLocalMsCtfMonitor","",0);
        unknown(r,f_thread);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"Activate","p"},{"Deactivate",""},{"CreateDocumentMgr","p"},
            {"EnumDocumentMgrs","p"},{"GetFocus","p"},{"SetFocus","p"},{"AssociateFocus","ppp"},{"IsThreadFocus","p"},{"GetFunctionProvider","pp"},
            {"EnumFunctionProviders","p"},{"GetGlobalCompartment","p"},{"ActivateEx","pd"},{"GetActiveFlags","p"}})add(r,f_thread,n,s);
        unknown(r,f_source);add(r,f_source,"AdviseSink","ppp");add(r,f_source,"UnadviseSink","d");
        unknown(r,f_keystroke);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"AdviseKeyEventSink","dpd"},{"UnadviseKeyEventSink","d"},
            {"GetForeground","p"},{"TestKeyDown","ppp"},{"TestKeyUp","ppp"},{"KeyDown","ppp"},{"KeyUp","ppp"},{"GetPreservedKey","ppp"},
            {"IsPreservedKey","ppp"},{"PreserveKey","dpppd"},{"UnpreserveKey","pp"},{"SetPreservedKeyDescription","ppd"},
            {"GetPreservedKeyDescription","pp"},{"SimulatePreservedKey","ppp"}})add(r,f_keystroke,n,s);
        unknown(r,f_pump);add(r,f_pump,"PeekMessageA","ppdddp");add(r,f_pump,"GetMessageA","ppddp");add(r,f_pump,"PeekMessageW","ppdddp");add(r,f_pump,"GetMessageW","ppddp");
        unknown(r,f_ui);add(r,f_ui,"BeginUIElement","ppp");add(r,f_ui,"UpdateUIElement","d");add(r,f_ui,"EndUIElement","d");add(r,f_ui,"GetUIElement","dp");add(r,f_ui,"EnumUIElements","p");
        unknown(r,f_single);add(r,f_single,"AdviseSingleSink","dpp");add(r,f_single,"UnadviseSingleSink","dp");
        unknown(r,f_client);add(r,f_client,"GetClientId","pp");
        unknown(r,f_compartments);add(r,f_compartments,"GetCompartment","pp");add(r,f_compartments,"ClearCompartment","dp");add(r,f_compartments,"EnumCompartments","p");
        unknown(r,f_compartment);add(r,f_compartment,"SetValue","dp");add(r,f_compartment,"GetValue","p");
        unknown(r,f_document);
        add(r,f_document,"CreateContext","ddppp");add(r,f_document,"Push","p");add(r,f_document,"Pop","d");add(r,f_document,"GetTop","p");
        add(r,f_document,"GetBase","p");add(r,f_document,"EnumContexts","p");
        unknown(r,f_context);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"RequestEditSession","dpdp"},{"InWriteSession","dp"},
            {"GetSelection","dddpp"},{"SetSelection","ddp"},{"GetStart","dp"},{"GetEnd","dp"},{"GetActiveView","p"},{"EnumViews","p"},{"GetStatus","p"},
            {"GetProperty","pp"},{"GetAppProperty","pp"},{"TrackProperties","pdpdp"},{"EnumProperties","p"},{"GetDocumentMgr","p"},
            {"CreateRangeBackup","dpp"}})add(r,f_context,n,s);
        unknown(r,f_composition_services);
        add(r,f_composition_services,"StartComposition","dppp");add(r,f_composition_services,"EnumCompositions","p");
        add(r,f_composition_services,"FindComposition","dpp");add(r,f_composition_services,"TakeOwnership","dppp");
        add(r,f_composition_services,"TerminateComposition","p");
        unknown(r,f_insert);add(r,f_insert,"InsertTextAtSelection","ddpdp");add(r,f_insert,"InsertEmbeddedAtSelection","ddpp");
        unknown(r,f_store_sink);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"OnTextChange","dp"},{"OnSelectionChange",""},
            {"OnLayoutChange","dd"},{"OnStatusChange","d"},{"OnAttrsChange","dddp"},{"OnLockGranted","d"},{"OnStartEditTransaction",""},
            {"OnEndEditTransaction",""}})add(r,f_store_sink,n,s);
        unknown(r,f_store_services);
        add(r,f_store_services,"Serialize","pppp");add(r,f_store_services,"Unserialize","pppp");add(r,f_store_services,"ForceLoadProperty","p");
        add(r,f_store_services,"CreateRange","ddp");
        unknown(r,f_range);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"GetText","ddpdp"},{"SetText","ddpd"},
            {"GetFormattedText","dp"},{"GetEmbedded","dppp"},{"InsertEmbedded","ddp"},{"ShiftStart","ddpp"},{"ShiftEnd","ddpp"},
            {"ShiftStartToRange","dpd"},{"ShiftEndToRange","dpd"},{"ShiftStartRegion","ddp"},{"ShiftEndRegion","ddp"},{"IsEmpty","dp"},
            {"Collapse","dd"},{"IsEqualStart","dpdp"},{"IsEqualEnd","dpdp"},{"CompareStart","dpdp"},{"CompareEnd","dpdp"},
            {"AdjustForInsert","ddp"},{"GetGravity","pp"},{"SetGravity","ddd"},{"Clone","p"},{"GetContext","p"},{"GetExtent","pp"},
            {"SetExtent","dd"}})add(r,f_range,n,s);
        unknown(r,f_property);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"GetType","p"},{"EnumRanges","dpp"},
            {"GetValue","dpp"},{"GetContext","p"},{"FindRange","dppd"},{"SetValueStore","dpp"},{"SetValue","dpp"},{"Clear","dp"}})add(r,f_property,n,s);
        // TSF 的列舉介面（IEnumTf*）順序為 Clone、Next、Reset、Skip；IEnumGUID 是標準的 Next、Skip、Reset、Clone。
        unknown(r,f_enum);add(r,f_enum,"Clone","p");add(r,f_enum,"Next","dpp");add(r,f_enum,"Reset","");add(r,f_enum,"Skip","d");
        unknown(r,f_enum_std);add(r,f_enum_std,"Next","dpp");add(r,f_enum_std,"Skip","d");add(r,f_enum_std,"Reset","");add(r,f_enum_std,"Clone","p");
        unknown(r,f_profiles);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"Register","p"},{"Unregister","p"},
            {"AddLanguageProfile","pdppdpdd"},{"RemoveLanguageProfile","pdp"},{"EnumInputProcessorInfo","p"},{"GetDefaultLanguageProfile","dppp"},
            {"SetDefaultLanguageProfile","dpp"},{"ActivateLanguageProfile","pdp"},{"GetActiveLanguageProfile","ppp"},
            {"GetLanguageProfileDescription","pdpp"},{"GetCurrentLanguage","p"},{"ChangeCurrentLanguage","d"},{"GetLanguageList","pp"},
            {"EnumLanguageProfiles","dp"},{"EnableLanguageProfile","pdpd"},{"IsEnabledLanguageProfile","pdpp"},
            {"EnableLanguageProfileByDefault","pdpd"},{"SubstituteKeyboardLayout","pdpp"}})add(r,f_profiles,n,s);
        unknown(r,f_profile_mgr);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"ActivateProfile","ddpppd"},
            {"DeactivateProfile","ddpppd"},{"GetProfile","ddpppp"},{"EnumProfiles","dp"},{"ReleaseInputProcessor","pd"},
            {"RegisterProfile","pdppdpddpddd"},{"UnregisterProfile","pdpd"},{"GetActiveProfile","pp"}})add(r,f_profile_mgr,n,s);
        unknown(r,f_langbar);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"AdviseEventSink","ppdp"},{"UnAdviseEventSink","d"},
            {"GetThreadMarshalInterface","ddpp"},{"GetThreadLangBarItemMgr","dpp"},{"GetInputProcessorProfiles","dpp"},{"RestoreLastFocus","pd"},
            {"SetModalInput","pdd"},{"ShowFloating","d"},{"GetShowFloatingStatus","p"}})add(r,f_langbar,n,s);
        unknown(r,f_items);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"EnumItems","p"},{"GetItem","pp"},{"AddItem","p"},
            {"RemoveItem","p"},{"AdviseItemSink","ppp"},{"UnadviseItemSink","d"},{"GetItemFloatingRect","dpp"},{"GetItemsStatus","dpp"},
            {"GetItemNum","p"},{"GetItems","dpppp"},{"AdviseItemsSink","dppp"},{"UnadviseItemsSink","dp"}})add(r,f_items,n,s);
        unknown(r,f_category);
        for(const auto& [n,s]:std::initializer_list<std::pair<std::string_view,std::string_view>>{{"RegisterCategory","ppp"},{"UnregisterCategory","ppp"},
            {"EnumCategoriesInItem","pp"},{"EnumItemsInCategory","pp"},{"FindClosestCategory","pppd"},{"RegisterGUIDDescription","pppd"},
            {"UnregisterGUIDDescription","pp"},{"GetGUIDDescription","pp"},{"RegisterGUIDDWORD","ppd"},{"UnregisterGUIDDWORD","pp"},
            {"GetGUIDDWORD","pp"},{"RegisterGUID","pp"},{"GetGUID","dp"},{"IsEqualTfGuidAtom","dpp"}})add(r,f_category,n,s);
        unknown(r,f_display);add(r,f_display,"OnUpdateInfo","");add(r,f_display,"EnumDisplayAttributeInfo","p");add(r,f_display,"GetDisplayAttributeInfo","ppp");
        unknown(r,f_view);add(r,f_view,"GetRangeFromPoint","dpdp");add(r,f_view,"GetTextExt","dppp");add(r,f_view,"GetScreenExt","p");add(r,f_view,"GetWnd","p");
        unknown(r,f_composition);add(r,f_composition,"GetRange","p");add(r,f_composition,"ShiftStart","dp");add(r,f_composition,"ShiftEnd","dp");
        add(r,f_composition,"EndComposition","d");
        unknown(r,f_composition_view);add(r,f_composition_view,"GetOwnerClsid","p");add(r,f_composition_view,"GetRange","p");
        unknown(r,f_edit_record);add(r,f_edit_record,"GetSelectionStatus","p");add(r,f_edit_record,"GetTextAndPropertyUpdates","dpdp");
        unknown(r,f_backup);add(r,f_backup,"Restore","dp");
        unknown(r,f_factory);add(r,f_factory,"CreateInstance","ppp");add(r,f_factory,"LockServer","d");
        return r;
    }();
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_msctf(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!msctf_)msctf_=std::make_shared<MsctfState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const bool com_entry=service.family=="ole32.dll" || service.family=="combase.dll";
    const WindowsCall call(gs,m,service);
    const std::string_view family=service.family,name=service.symbol;
    std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
    const auto arg=[&](unsigned i){return i<a.size()?a[i]:0;};
    const auto keep=msctf_;auto& s=*keep;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto i32=[&](unsigned i){return static_cast<std::int32_t>(static_cast<std::uint32_t>(arg(i)));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){m.store(GuestAddress{p},32,v);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},bits,v);};
    const auto get_pointer=[&](std::uint64_t p){return m.load(GuestAddress{p},bits)&mask;};
    const auto out=[&](std::uint64_t p){need(p!=0,e_invalidarg);put_pointer(p,0);};
    const auto read_guid=[&](std::uint64_t p){need(p!=0,e_invalidarg);Guid g{};m.read(GuestAddress{p},g);return g;};
    const auto write_guid=[&](std::uint64_t p,const Guid& g){need(p!=0,e_invalidarg);m.write(GuestAddress{p},g);};
    const auto current_thread=threads_.current;

    const auto vtable=[&](std::string_view f)->std::uint64_t{
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:msctf_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(m,std::vector<std::uint8_t>(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);return table;
    };
    const auto create=[&](Object o)->std::uint64_t{
        const auto families=families_of(o.kind);need(s.objects.size()<262144,e_outofmemory);
        std::vector<std::uint64_t> tables;for(const auto f:families)tables.push_back(vtable(f));
        const auto block=allocate_heap(m,tables.size()*unit);need(block!=0,e_outofmemory);
        for(std::size_t i=0;i<tables.size();++i)m.store(GuestAddress{block+i*unit},bits,tables[i]);
        s.objects.emplace(block,std::move(o));return block;
    };
    const auto find=[&](std::uint64_t block,Kind kind)->Object*{
        const auto f=s.objects.find(block);return f!=s.objects.end() && f->second.kind==kind?&f->second:nullptr;
    };
    const auto hold=[&](std::uint64_t block){if(const auto f=s.objects.find(block);f!=s.objects.end())++f->second.refs;};
    // 介面指標 → 物件區塊（依介面族可能的槽位核對）。
    const auto owner_of=[&](std::uint64_t pointer,Kind kind)->std::uint64_t{
        const auto list=families_of(kind);
        for(unsigned k=0;k<list.size();++k){
            if(pointer<std::uint64_t{k}*unit)break;
            const auto block=pointer-std::uint64_t{k}*unit;
            if(find(block,kind))return block;
        }
        return 0;
    };
    const auto code_of=[&](auto&& body)->std::uint32_t{
        try{body();return 0;}
        catch(const Failure& f){return f.code;}
        catch(const MemoryFault&){return e_pointer;}
        catch(const std::bad_alloc&){return e_outofmemory;}
        catch(const std::length_error&){return e_outofmemory;}
        catch(const std::exception&){return e_fail;}
    };
    // 客體暫存槽：介面輸出、GUID、32 位元輸出 ×4、RECT、MSG／TS_TEXTCHANGE 等（256 位元組）。
    constexpr std::uint64_t at_out=0,at_guid=8,at_u32=24,at_u32b=28,at_u32c=32,at_u32d=36,at_rect=40,at_big=64,scratch_size=320;
    std::uint64_t scratch=0;
    struct ScratchGuard {std::function<void()> release;~ScratchGuard(){release();}} guard{[&]{if(scratch)(void)free_heap(m,scratch,gs);}};
    const auto ensure=[&]{if(!scratch){scratch=allocate_heap(m,scratch_size);need(scratch!=0,e_outofmemory);m.fill(GuestAddress{scratch},0,scratch_size);}};
    const auto slot=[&](std::uint64_t offset){return scratch+offset;};

    const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> args)->Task{
        if(!object)co_return std::uint64_t{e_pointer};
        std::uint64_t fn=0;
        if(const auto error=code_of([&]{const auto table=get_pointer(object);fn=table?get_pointer(table+std::uint64_t{index}*unit):0;}))co_return std::uint64_t{error};
        if(!fn)co_return std::uint64_t{e_pointer};
        args.insert(args.begin(),object);
        GuestCallback spec{};spec.target=fn;spec.arguments=std::move(args);
        co_return (co_await service_callback::call_native(std::move(spec)))&0xffffffffULL;
    };
    const auto api=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> args)->Task{
        co_return co_await service_callback::call_value(resolve(f,symbol).value,std::move(args));
    };
    const auto add_ref=[&](std::uint64_t object)->Task{if(!object)co_return std::uint64_t{0};co_return co_await com(object,1,{});};
    const auto release=[&](std::uint64_t object)->Task{if(!object)co_return std::uint64_t{0};co_return co_await com(object,2,{});};
    const auto query=[&](std::uint64_t object,const Guid& iid,std::uint64_t& result)->Task{
        result=0;
        if(!object)co_return std::uint64_t{e_pointer};
        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},iid);put_pointer(slot(at_out),0);}))co_return std::uint64_t{error};
        const auto hr=co_await com(object,0,{slot(at_guid),slot(at_out)});
        if(const auto error=code_of([&]{result=get_pointer(slot(at_out));}))co_return std::uint64_t{error};
        if(failed(hr) && result){(void)co_await release(result);result=0;}
        if(!failed(hr) && !result)co_return std::uint64_t{e_nointerface};
        co_return hr;
    };
    // 客體 VARIANT（x86 16、x64 24 位元組）：配置、複製、清除。
    const std::uint64_t variant_size=x86_?16U:24U;
    const auto variant_alloc=[&]()->std::uint64_t{const auto p=allocate_heap(m,variant_size);need(p!=0,e_outofmemory);m.fill(GuestAddress{p},0,variant_size);return p;};
    const auto variant_free=[&](std::uint64_t p)->Task{
        if(!p)co_return std::uint64_t{0};
        (void)co_await api("oleaut32.dll","VariantClear",{p});(void)free_heap(m,p,gs);co_return std::uint64_t{0};
    };
    const auto variant_copy=[&](std::uint64_t to,std::uint64_t from)->Task{
        co_return (co_await api("oleaut32.dll","VariantCopy",{to,from}))&0xffffffffULL;
    };
    const auto bstr=[&](std::u16string_view text)->Task{
        std::uint64_t p=0;
        if(code_of([&]{const auto bytes=utf16_bytes(text);p=allocate_heap(m,bytes.size());need(p!=0,e_outofmemory);m.write(GuestAddress{p},bytes);}))co_return std::uint64_t{0};
        const auto result=(co_await api("oleaut32.dll","SysAllocStringLen",{p,text.size()}))&mask;
        (void)free_heap(m,p,gs);
        co_return result;
    };
    const auto new_cookie=[&]{auto c=s.next_cookie++;if(!c || c==0xffffffffU)c=s.next_cookie++;return c;};

    // ---- 物件生命週期 ----
    std::function<Task(std::uint64_t)> drop;
    const auto release_all=[&](std::vector<std::uint64_t> list)->Task{for(const auto p:list)(void)co_await release(p);co_return std::uint64_t{0};};
    const auto drop_all=[&](std::vector<std::uint64_t> list)->Task{for(const auto p:list)(void)co_await drop(p);co_return std::uint64_t{0};};
    // 文件管理員彈出內容：OnPopContext、最後一層時 OnUninitDocumentMgr；內容 UnadviseSink 文字存放區。
    std::function<Task(std::uint64_t,bool)> pop_context;
    drop=[&](std::uint64_t block)->Task{
        auto it=s.objects.find(block);
        if(it==s.objects.end())co_return std::uint64_t{0};
        if(it->second.refs>1){--it->second.refs;co_return std::uint64_t{0};}
        it->second.refs=0;
        auto& o=it->second;
        std::vector<std::uint64_t> sinks;for(const auto& sink:o.sinks)sinks.push_back(sink.unknown);o.sinks.clear();
        std::vector<std::uint64_t> compartments;for(const auto& [g,c]:o.compartments)compartments.push_back(c);o.compartments.clear();
        std::vector<std::uint64_t> objects,interfaces;
        switch(o.kind){
        case Kind::ThreadMgr:{
            auto& t=o.thread;
            if(const auto f=s.threads.find(t.thread);f!=s.threads.end() && f->second==block)s.threads.erase(f);
            if(t.focus)objects.push_back(std::exchange(t.focus,0));
            for(const auto& [w,d]:t.associations)objects.push_back(d);t.associations.clear();
            for(const auto& [c,k]:t.key_sinks)interfaces.push_back(k);t.key_sinks.clear();
            for(const auto& [i,e]:t.elements)interfaces.push_back(e);t.elements.clear();
            for(const auto& [c,p]:t.providers)interfaces.push_back(p);t.providers.clear();
            if(t.tip){const auto tip=std::exchange(t.tip,0);(void)co_await com(tip,4,{});interfaces.push_back(tip);}
            for(const auto d:t.documents)if(auto* x=find(d,Kind::DocumentMgr))x->owner_thread=0;
            break;
        }
        case Kind::DocumentMgr:{
            if(auto* t=find(o.owner_thread,Kind::ThreadMgr))std::erase(t->thread.documents,block);
            // 剩下的內容依序彈出（通知與 UnadviseSink）
            for(;;){
                auto* x=find(block,Kind::DocumentMgr);if(!x || x->stack.empty())break;
                (void)co_await pop_context(block,false);
            }
            break;
        }
        case Kind::Context:{
            auto& c=o.context;
            if(c.store && c.advised)(void)co_await com(c.store,4,{block+5ULL*unit});
            auto* x=find(block,Kind::Context);if(!x)co_return std::uint64_t{0};
            auto& cc=x->context;
            interfaces.push_back(std::exchange(cc.store,0));interfaces.push_back(std::exchange(cc.owner,0));
            // 一般屬性與檢視不持有內容：內容消失時清除其內容位址（之後的方法回 TF_E_DISCONNECTED）。
            for(const auto& [g,p]:cc.properties){objects.push_back(p);if(auto* y=find(p,Kind::Property))y->property.context=0;}
            cc.properties.clear();
            if(cc.view)if(auto* y=find(cc.view,Kind::View))y->range.context=0;
            for(const auto& c2:cc.compositions)objects.push_back(c2);cc.compositions.clear();
            for(const auto& c2:cc.terminations)objects.push_back(c2);cc.terminations.clear();
            if(cc.view)objects.push_back(std::exchange(cc.view,0));
            for(const auto& [id,r]:cc.requests)interfaces.push_back(r.session);cc.requests.clear();cc.queue.clear();
            for(const auto r:cc.ranges)if(auto* y=find(r,Kind::Range))y->range.context=0;
            break;
        }
        case Kind::Range:{
            const auto context=std::exchange(o.range.context,0);
            if(auto* c=find(context,Kind::Context))std::erase(c->context.ranges,block);
            objects.push_back(context);
            break;
        }
        case Kind::Property:
            // 應用程式屬性與追蹤屬性持有內容的參考；一般屬性由內容持有，不反向持有。
            if(o.property.mode!=0)objects.push_back(std::exchange(o.property.context,0));
            for(const auto& span:o.property.spans)interfaces.push_back(span.value|(1ULL<<63));o.property.spans.clear();
            objects.insert(objects.end(),o.property.tracked.begin(),o.property.tracked.end());o.property.tracked.clear();
            break;
        case Kind::Compartment:if(o.compartment.value)interfaces.push_back(std::exchange(o.compartment.value,0)|(1ULL<<63));break;
        case Kind::Enum:
            if(o.enumeration.interfaces)interfaces=std::move(o.enumeration.pointers);
            for(const auto v:o.enumeration.variants)interfaces.push_back(v|(1ULL<<63));o.enumeration.variants.clear();
            break;
        case Kind::LangBarItemMgr:
            if(const auto f=s.item_mgrs.find(o.window_thread);f!=s.item_mgrs.end() && f->second==block)s.item_mgrs.erase(f);
            for(const auto& [g,p]:o.items)interfaces.push_back(p);o.items.clear();
            break;
        case Kind::Composition:
            objects.push_back(std::exchange(o.composition.range,0));interfaces.push_back(std::exchange(o.composition.sink,0));
            break;
        case Kind::Backup:objects.push_back(std::exchange(o.backup.range,0));objects.push_back(std::exchange(o.backup.context,0));break;
        case Kind::EditRecord:objects.push_back(std::exchange(o.record.context,0));break;
        default:break;
        }
        // 先移除物件再釋放其持有的參考（釋放時可能重入）。
        if(auto f=s.objects.find(block);f!=s.objects.end() && f->second.refs==0){s.objects.erase(f);(void)free_heap(m,block,gs);}
        for(const auto p:sinks)(void)co_await release(p);
        for(const auto p:compartments)(void)co_await drop(p);
        for(const auto p:interfaces){
            if(p&(1ULL<<63))(void)co_await variant_free(p&~(1ULL<<63));
            else (void)co_await release(p);
        }
        for(const auto p:objects)(void)co_await drop(p);
        co_return std::uint64_t{0};
    };
    (void)drop_all;
    // 依 riid 回傳物件的介面（已 AddRef）。
    const auto slot_for=[&](Kind k,const Guid& iid,const Object& o)->std::optional<unsigned>{
        if(iid==iid_unknown)return 0U;
        switch(k){
        case Kind::ThreadMgr:
            if(iid==iid_thread_mgr || iid==iid_thread_mgr_ex)return 0U;
            if(iid==iid_source)return 1U;if(iid==iid_keystroke_mgr)return 2U;if(iid==iid_message_pump)return 3U;
            if(iid==iid_ui_element_mgr)return 4U;if(iid==iid_source_single)return 5U;if(iid==iid_client_id)return 6U;
            if(iid==iid_compartment_mgr)return 7U;return std::nullopt;
        case Kind::DocumentMgr:
            if(iid==iid_document_mgr)return 0U;if(iid==iid_source)return 1U;if(iid==iid_compartment_mgr)return 2U;return std::nullopt;
        case Kind::Context:
            if(iid==iid_context)return 0U;if(iid==iid_source)return 1U;
            if(iid==iid_context_composition || iid==iid_context_owner_composition)return 2U;
            if(iid==iid_insert_at_selection)return 3U;if(iid==iid_compartment_mgr)return 4U;if(iid==iid_text_store_acp_sink)return 5U;
            if(iid==iid_source_single)return 6U;if(iid==iid_text_store_acp_services)return 7U;return std::nullopt;
        case Kind::Range:return iid==iid_range || iid==iid_range_acp?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::Property:
            if(iid==iid_readonly_property)return 0U;
            return iid==iid_property && o.property.mode==0?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::Compartment:if(iid==iid_compartment)return 0U;if(iid==iid_source)return 1U;return std::nullopt;
        case Kind::CompartmentMgr:return iid==iid_compartment_mgr?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::Enum:return iid==o.enumeration.iid?std::optional<unsigned>{iid==iid_enum_guid?1U:0U}:std::nullopt;
        case Kind::Profiles:if(iid==iid_profiles)return 0U;if(iid==iid_profile_mgr)return 1U;if(iid==iid_source)return 2U;return std::nullopt;
        case Kind::LangBarMgr:return iid==iid_langbar_mgr?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::LangBarItemMgr:return iid==iid_langbar_item_mgr?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::CategoryMgr:return iid==iid_category_mgr?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::DisplayAttributeMgr:return iid==iid_display_attribute_mgr?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::View:return iid==iid_context_view?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::Composition:if(iid==iid_composition)return 0U;if(iid==iid_composition_view)return 1U;return std::nullopt;
        case Kind::EditRecord:return iid==iid_edit_record?std::optional<unsigned>{0U}:std::nullopt;
        case Kind::Backup:return iid==iid_range_backup?std::optional<unsigned>{0U}:std::nullopt;
        default:return iid==guid(1,0,0,{0xc0,0,0,0,0,0,0,0x46})?std::optional<unsigned>{0U}:std::nullopt;
        }
    };
    const auto give_slot=[&](std::uint64_t block,unsigned k,std::uint64_t out_at){hold(block);put_pointer(out_at,block+std::uint64_t{k}*unit);};
    const auto give=[&](std::uint64_t block,std::uint64_t iid_at,std::uint64_t out_at){
        out(out_at);
        const auto f=s.objects.find(block);need(f!=s.objects.end(),e_unexpected);
        const auto k=slot_for(f->second.kind,read_guid(iid_at),f->second);need(k.has_value(),e_nointerface);
        give_slot(block,*k,out_at);
    };
    // 新建物件並交出指定槽（建立的參考移交給呼叫端）。
    const auto hand_out=[&](Object o,unsigned k,std::uint64_t out_at){
        out(out_at);const auto block=create(std::move(o));put_pointer(out_at,block+std::uint64_t{k}*unit);return block;
    };
    // 列舉物件：介面（持有參考）或固定大小紀錄。
    const auto make_enum=[&](const Guid& iid,std::vector<std::uint64_t> pointers,std::uint64_t out_at)->Task{
        for(const auto p:pointers)(void)co_await add_ref(p);
        std::uint32_t error=0;
        error=code_of([&]{Object o;o.kind=Kind::Enum;o.enumeration.iid=iid;o.enumeration.interfaces=true;o.enumeration.pointers=pointers;hand_out(std::move(o),0,out_at);});
        if(error)for(const auto p:pointers)(void)co_await release(p);
        co_return std::uint64_t{error};
    };
    const auto enum_slot=[&](const Guid& iid){return iid==iid_enum_guid?1U:0U;};
    const auto make_record_enum=[&](const Guid& iid,std::size_t element,std::vector<std::vector<std::uint8_t>> records,std::uint64_t out_at){
        Object o;o.kind=Kind::Enum;o.enumeration.iid=iid;o.enumeration.element=element;o.enumeration.records=std::move(records);hand_out(std::move(o),enum_slot(iid),out_at);
    };
    const auto guid_record=[](const Guid& g){return std::vector<std::uint8_t>(g.begin(),g.end());};

    // ---- 執行緒管理員 ----
    const auto thread_mgr=[&]()->std::uint64_t{
        if(const auto f=s.threads.find(current_thread);f!=s.threads.end() && find(f->second,Kind::ThreadMgr))return f->second;
        Object o;o.kind=Kind::ThreadMgr;o.thread.thread=current_thread;o.refs=0;
        const auto block=create(std::move(o));s.threads[current_thread]=block;return block;
    };
    // 類別的實體（呼叫端取得一個參考）：執行緒管理員與語言列項目管理員每個執行緒一個，其他每次新建。
    // CoCreateInstance、類別處理站與 TF_Create* 共用。
    const auto acquire=[&](const Guid& clsid)->std::uint64_t{
        if(clsid==clsid_thread_mgr){const auto block=thread_mgr();hold(block);return block;}
        Object o;
        if(clsid==clsid_langbar_item_mgr){
            if(const auto f=s.item_mgrs.find(current_thread);f!=s.item_mgrs.end() && find(f->second,Kind::LangBarItemMgr)){hold(f->second);return f->second;}
            o.kind=Kind::LangBarItemMgr;o.window_thread=current_thread;
            const auto block=create(std::move(o));s.item_mgrs[current_thread]=block;return block;
        }
        if(clsid==clsid_profiles)o.kind=Kind::Profiles;
        else if(clsid==clsid_langbar_mgr)o.kind=Kind::LangBarMgr;
        else if(clsid==clsid_category_mgr)o.kind=Kind::CategoryMgr;
        else o.kind=Kind::DisplayAttributeMgr;
        return create(std::move(o));
    };
    // 全域隔間管理員（程序內一個，由狀態持有一個參考）：ITfThreadMgr::GetGlobalCompartment 與 TF_GetGlobalCompartment 共用。
    const auto global_compartments=[&]{
        if(!s.global_compartments || !find(s.global_compartments,Kind::CompartmentMgr)){Object o;o.kind=Kind::CompartmentMgr;s.global_compartments=create(std::move(o));}
    };
    const auto client_for=[&](const Guid& clsid){
        if(const auto f=s.client_ids.find(clsid);f!=s.client_ids.end())return f->second;
        const auto id=s.next_client++;s.client_ids.emplace(clsid,id);return id;
    };
    const auto sinks_of=[&](std::uint64_t block,const Guid& iid){
        std::vector<std::uint64_t> list;
        if(const auto f=s.objects.find(block);f!=s.objects.end())for(const auto& sink:f->second.sinks)if(sink.iid==iid)list.push_back(sink.unknown);
        return list;
    };
    // 通知（每個接收器呼叫前 AddRef，避免回呼中 UnadviseSink 釋放）。
    const auto notify=[&](std::vector<std::uint64_t> list,unsigned index,std::vector<std::uint64_t> args)->Task{
        for(const auto sink:list){(void)co_await add_ref(sink);(void)co_await com(sink,index,args);(void)co_await release(sink);}
        co_return std::uint64_t{0};
    };
    const auto document_pointer=[&](std::uint64_t block){return block;}; // ITfDocumentMgr 在第 0 槽
    // 設定焦點文件管理員並通知 OnSetFocus(新, 舊)。
    const auto set_focus=[&](std::uint64_t thread_block,std::uint64_t document)->Task{
        auto* t=find(thread_block,Kind::ThreadMgr);if(!t)co_return std::uint64_t{e_unexpected};
        const auto previous=t->thread.focus;
        if(previous==document)co_return std::uint64_t{0};
        if(document)hold(document);
        t->thread.focus=document;
        const auto list=sinks_of(thread_block,iid_thread_mgr_event_sink);
        (void)co_await notify(list,5,{document_pointer(document),document_pointer(previous)});
        (void)co_await drop(previous);
        co_return std::uint64_t{0};
    };
    // 依目前焦點視窗同步 AssociateFocus 的文件管理員。焦點視窗有關聯就切到它的文件管理員；
    // 焦點來自關聯而視窗焦點已移到沒有關聯的視窗（或關聯已解除）時，執行緒焦點跟著清除，
    // 不停在舊視窗的文件管理員上（Chromium 解除關聯後以 GetFocus→GetBase 取內容，停在無內容的文件管理員會讀到 NULL）。
    // 應用程式以 ITfThreadMgr::SetFocus 明確設定的焦點不受視窗焦點影響。
    const auto sync_focus=[&](std::uint64_t thread_block)->Task{
        auto* t=find(thread_block,Kind::ThreadMgr);
        if(!t || (t->thread.associations.empty() && !t->thread.focus_associated))co_return std::uint64_t{0};
        const auto window=(co_await api("user32.dll","GetFocus",{}))&mask;
        t=find(thread_block,Kind::ThreadMgr);if(!t)co_return std::uint64_t{0};
        if(t->thread.focus_synced && window==t->thread.focus_window)co_return std::uint64_t{0};
        t->thread.focus_synced=true;t->thread.focus_window=window;
        const auto f=t->thread.associations.find(window);
        if(f==t->thread.associations.end()){
            if(!t->thread.focus_associated)co_return std::uint64_t{0};
            t->thread.focus_associated=false;
            co_return co_await set_focus(thread_block,0);
        }
        t->thread.focus_associated=true;
        co_return co_await set_focus(thread_block,f->second);
    };
    const auto focus_context=[&](std::uint64_t thread_block)->std::uint64_t{
        auto* t=find(thread_block,Kind::ThreadMgr);if(!t || !t->thread.focus)return 0;
        auto* d=find(t->thread.focus,Kind::DocumentMgr);return d && !d->stack.empty()?d->stack.back():0;
    };

    // ---- 隔間 ----
    // 鍵盤開關與輸入模式隔間對應焦點視窗的 IMM 輸入內容。
    const auto imm_kind=[&](const Guid& g){return g==compartment_keyboard_openclose?1:g==compartment_conversion?2:g==compartment_sentence?3:0;};
    const auto imm_context=[&](std::uint64_t& window,std::uint64_t& context)->Task{
        window=(co_await api("user32.dll","GetFocus",{}))&mask;
        if(!window)window=(co_await api("user32.dll","GetActiveWindow",{}))&mask;
        context=window?(co_await api("imm32.dll","ImmGetContext",{window}))&mask:0;
        co_return std::uint64_t{0};
    };
    const auto imm_read=[&](int kind,std::int32_t& value)->Task{
        std::uint64_t window=0,context=0;(void)co_await imm_context(window,context);
        if(!context)co_return std::uint64_t{s_false};
        if(kind==1)value=static_cast<std::int32_t>((co_await api("imm32.dll","ImmGetOpenStatus",{context}))&1U);
        else{
            if(const auto error=code_of([&]{ensure();store32(slot(at_u32),0);store32(slot(at_u32b),0);})){(void)co_await api("imm32.dll","ImmReleaseContext",{window,context});co_return std::uint64_t{error};}
            (void)co_await api("imm32.dll","ImmGetConversionStatus",{context,slot(at_u32),slot(at_u32b)});
            value=static_cast<std::int32_t>(m.load(GuestAddress{slot(kind==2?at_u32:at_u32b)},32));
        }
        (void)co_await api("imm32.dll","ImmReleaseContext",{window,context});
        co_return std::uint64_t{0};
    };
    const auto imm_write=[&](int kind,std::int32_t value)->Task{
        std::uint64_t window=0,context=0;(void)co_await imm_context(window,context);
        if(!context)co_return std::uint64_t{0};
        if(kind==1)(void)co_await api("imm32.dll","ImmSetOpenStatus",{context,value?1U:0U});
        else{
            if(!code_of([&]{ensure();store32(slot(at_u32),0);store32(slot(at_u32b),0);})){
                (void)co_await api("imm32.dll","ImmGetConversionStatus",{context,slot(at_u32),slot(at_u32b)});
                auto conversion=static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32)},32));
                auto sentence=static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32b)},32));
                (kind==2?conversion:sentence)=static_cast<std::uint32_t>(value);
                (void)co_await api("imm32.dll","ImmSetConversionStatus",{context,conversion,sentence});
            }
        }
        (void)co_await api("imm32.dll","ImmReleaseContext",{window,context});
        co_return std::uint64_t{0};
    };
    // 取得（必要時建立）隔間；store_block 是擁有隔間的物件。
    const auto compartment_of=[&](std::uint64_t store_block,const Guid& g)->std::uint64_t{
        auto f=s.objects.find(store_block);need(f!=s.objects.end(),e_unexpected);
        if(const auto c=f->second.compartments.find(g);c!=f->second.compartments.end())return c->second;
        Object o;o.kind=Kind::Compartment;o.compartment.guid=g;
        o.compartment.imm=f->second.kind==Kind::ThreadMgr || f->second.kind==Kind::CompartmentMgr?imm_kind(g):0;
        const auto block=create(std::move(o));
        s.objects.at(store_block).compartments.emplace(g,block);
        return block;
    };

    // ---- 設定檔 ----
    const auto keyboard_layouts=[&](std::vector<std::uint64_t>& layouts)->Task{
        layouts.clear();
        const auto count=static_cast<std::uint32_t>((co_await api("user32.dll","GetKeyboardLayoutList",{0,0}))&0xffffffffU);
        if(!count || count>64)co_return std::uint64_t{0};
        std::uint64_t buffer=0;
        if(code_of([&]{buffer=allocate_heap(m,std::uint64_t{count}*unit);need(buffer!=0,e_outofmemory);}))co_return std::uint64_t{0};
        const auto got=static_cast<std::uint32_t>((co_await api("user32.dll","GetKeyboardLayoutList",{count,buffer}))&0xffffffffU);
        (void)code_of([&]{for(std::uint32_t i=0;i<got && i<count;++i)layouts.push_back(get_pointer(buffer+std::uint64_t{i}*unit));});
        (void)free_heap(m,buffer,gs);
        co_return std::uint64_t{0};
    };
    const auto current_layout=[&]()->Task{co_return (co_await api("user32.dll","GetKeyboardLayout",{0}))&mask;};
    // TF_INPUTPROCESSORPROFILE：dwProfileType、langid、clsid(+8)、guidProfile(+24)、catid(+40)、hklSubstitute(+56)、dwCaps、hkl、dwFlags
    // （x64：+64／+72／+80，共 88；x86：+60／+64／+68，共 72）。
    const auto profile_record=[&](std::uint32_t type,std::uint16_t langid,const Guid& clsid,const Guid& profile,std::uint64_t hkl,std::uint32_t flags){
        const std::size_t hsub=56U,caps=hsub+unit,hk=x86_?caps+4U:caps+8U,fl=hk+unit,size=x86_?fl+4U:fl+8U;
        std::vector<std::uint8_t> r(size,0);
        const auto put=[&](std::size_t at,std::uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)r[at+i]=static_cast<std::uint8_t>(v>>(8*i));};
        put(0,type,4);put(4,langid,2);std::copy(clsid.begin(),clsid.end(),r.begin()+8);std::copy(profile.begin(),profile.end(),r.begin()+24);
        if(type==1)std::copy(category_tip_keyboard.begin(),category_tip_keyboard.end(),r.begin()+40);
        put(caps,0,4);put(hk,hkl,unit);put(fl,flags,4);
        return r;
    };
    const auto active_tip=[&](std::uint64_t thread_block)->const TipProfile*{
        auto* t=find(thread_block,Kind::ThreadMgr);if(!t || !t->thread.tip)return nullptr;
        for(const auto& p:s.profiles)if(p.clsid==t->thread.tip_clsid)return &p;
        return nullptr;
    };
    // 停用目前 TIP：ITfTextInputProcessor::Deactivate 並通知。
    const auto deactivate_tip=[&](std::uint64_t thread_block)->Task{
        auto* t=find(thread_block,Kind::ThreadMgr);if(!t || !t->thread.tip)co_return std::uint64_t{0};
        const auto tip=std::exchange(t->thread.tip,0);const auto clsid=t->thread.tip_clsid;
        TipProfile profile;for(const auto& p:s.profiles)if(p.clsid==clsid){profile=p;break;}
        (void)co_await com(tip,4,{});(void)co_await release(tip);
        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},clsid);m.write(GuestAddress{slot(at_big)},profile.profile);
            m.write(GuestAddress{slot(at_big+16)},category_tip_keyboard);}))co_return std::uint64_t{error};
        (void)co_await notify(sinks_of(thread_block,iid_profile_activation_sink),3,{1,profile.langid,slot(at_guid),slot(at_big+16),slot(at_big),0,0});
        (void)co_await notify(sinks_of(thread_block,iid_active_language_sink),3,{slot(at_guid),slot(at_big),0});
        co_return std::uint64_t{0};
    };
    // 啟用 TIP 設定檔：建立文字服務並 Activate(執行緒管理員, 用戶端識別碼)。
    const auto activate_tip=[&](std::uint64_t thread_block,const TipProfile& profile)->Task{
        (void)co_await deactivate_tip(thread_block);
        auto* t=find(thread_block,Kind::ThreadMgr);if(!t)co_return std::uint64_t{e_unexpected};
        const bool active=t->thread.activations>0 && !(t->thread.flags&1U); // TF_TMAE_NOACTIVATETIP
        std::uint64_t tip=0;
        if(active){
            if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},profile.clsid);m.write(GuestAddress{slot(at_big)},iid_text_input_processor);put_pointer(slot(at_out),0);}))
                co_return std::uint64_t{error};
            auto hr=co_await api("ole32.dll","CoCreateInstance",{slot(at_guid),0,1,slot(at_big),slot(at_out)});
            if(failed(hr))co_return hr&0xffffffffULL;
            tip=get_pointer(slot(at_out));
            const auto client=client_for(profile.clsid);
            hr=co_await com(tip,3,{thread_block,client});
            if(failed(hr)){(void)co_await release(tip);co_return hr;}
            t=find(thread_block,Kind::ThreadMgr);
            if(!t){(void)co_await com(tip,4,{});(void)co_await release(tip);co_return std::uint64_t{e_unexpected};}
            t->thread.tip=tip;t->thread.tip_clsid=profile.clsid;t->thread.tip_client=client;
        }
        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},profile.clsid);m.write(GuestAddress{slot(at_big)},profile.profile);
            m.write(GuestAddress{slot(at_big+16)},category_tip_keyboard);}))co_return std::uint64_t{error};
        (void)co_await notify(sinks_of(thread_block,iid_profile_activation_sink),3,{1,profile.langid,slot(at_guid),slot(at_big+16),slot(at_big),0,1});
        (void)co_await notify(sinks_of(thread_block,iid_active_language_sink),3,{slot(at_guid),slot(at_big),1});
        co_return std::uint64_t{0};
    };
    const auto find_profile=[&](const Guid& clsid,std::uint16_t langid,const Guid& profile)->TipProfile*{
        for(auto& p:s.profiles)if(p.clsid==clsid && p.langid==langid && p.profile==profile)return &p;
        return nullptr;
    };

    constexpr std::uint32_t app_cookie=0x100; // CreateContext 交給應用程式的編輯 Cookie（應用程式自己持有文字存放區）
    // 組字擁有者的 ITfContextOwnerCompositionSink（文字存放區或內容擁有者實作）。
    const auto composition_owner=[&](std::uint64_t context,std::uint64_t& sink)->Task{
        sink=0;auto* c=find(context,Kind::Context);if(!c)co_return std::uint64_t{0};
        const auto source=c->context.store?c->context.store:c->context.owner;
        if(!source)co_return std::uint64_t{0};
        (void)co_await query(source,iid_owner_composition_sink,sink);
        co_return std::uint64_t{0};
    };
    // 結束組字：從內容移除，通知組字擁有者 OnEndComposition(ITfCompositionView)；終止時先通知組字接收器
    // OnCompositionTerminated(ecWrite, ITfComposition)（組字區塊第 0 槽）。
    const auto end_composition=[&](std::uint64_t composition,bool terminate,std::uint32_t ec)->Task{
        auto* o=find(composition,Kind::Composition);if(!o || o->composition.ended || o->composition.ending)co_return std::uint64_t{0};
        o->composition.ending=true;const auto context=o->composition.context;const auto sink=o->composition.sink;
        hold(composition);
        if(terminate && sink){(void)co_await add_ref(sink);(void)co_await com(sink,3,{ec,composition});(void)co_await release(sink);}
        std::uint64_t owner=0;(void)co_await composition_owner(context,owner);
        if(owner){(void)co_await com(owner,5,{composition+unit});(void)co_await release(owner);}
        bool listed=false;
        if(auto* c=find(context,Kind::Context)){
            auto& list=c->context.compositions;
            const auto at=std::find(list.begin(),list.end(),composition);
            if(at!=list.end()){list.erase(at);listed=true;}
        }
        // 通知都返回、已從內容移除後才標記結束；通知期間 TIP 與擁有者仍可取組字範圍。
        if(auto* x=find(composition,Kind::Composition))x->composition.ended=true;
        if(listed)(void)co_await drop(composition); // 內容持有的參考
        (void)co_await drop(composition);
        co_return std::uint64_t{0};
    };
    // 終止組字：OnCompositionTerminated 的 ecWrite 須能修改文件。已持有讀寫鎖定時直接以目前 Cookie 終止；
    // 沒有鎖定時排入內容並向文字存放區同步要求讀寫鎖定，由 OnLockGranted 的 grant 在鎖定內終止；
    // 讀取鎖定中（defer）改為等工作階段結束後非同步取得讀寫鎖定。沒有存放區、存放區拒絕或不能延後時，以應用程式 Cookie 直接終止。
    const auto terminate_compositions=[&](std::uint64_t context,std::vector<std::uint64_t> list,bool defer)->Task{
        auto* c=find(context,Kind::Context);if(!c || list.empty())co_return std::uint64_t{0};
        const auto lock=c->context.lock;const auto store=c->context.advised?c->context.store:0;
        if(lock&4U){
            const auto cookie=c->context.cookie;
            for(const auto x:list)(void)co_await end_composition(x,true,cookie);
            co_return std::uint64_t{0};
        }
        if(store && (lock==0 || defer)){
            for(const auto x:list){hold(x);c->context.terminations.push_back(x);}
            if(lock==0){
                hold(context);
                if(!code_of([&]{ensure();store32(slot(at_u32d),0);}))(void)co_await com(store,5,{7U,slot(at_u32d)}); // TS_LF_READWRITE|TS_LF_SYNC
                // 同步鎖定未取得（存放區忙碌）且可延後：改要求非同步鎖定。
                c=find(context,Kind::Context);
                if(c && !c->context.terminations.empty() && defer && !code_of([&]{ensure();store32(slot(at_u32d),0);}))
                    (void)co_await com(store,5,{6U,slot(at_u32d)});
                c=find(context,Kind::Context);
                std::vector<std::uint64_t> left;
                if(c && !defer){left=std::move(c->context.terminations);c->context.terminations.clear();}
                for(const auto x:left){(void)co_await end_composition(x,true,app_cookie);(void)co_await drop(x);}
                (void)co_await drop(context);
            }
            co_return std::uint64_t{0};
        }
        for(const auto x:list)(void)co_await end_composition(x,true,app_cookie);
        co_return std::uint64_t{0};
    };

    // 彈出文件管理員最上層的內容：終止進行中的組字，UnadviseSink 文字存放區，通知 OnPopContext，最後一層時 OnUninitDocumentMgr。
    pop_context=[&](std::uint64_t document,bool)->Task{
        auto* d=find(document,Kind::DocumentMgr);if(!d || d->stack.empty())co_return std::uint64_t{0};
        const auto context=d->stack.back();d->stack.pop_back();
        const bool last=d->stack.empty();const auto thread_block=d->owner_thread;
        // 先終止組字（通知 TIP 與組字擁有者；組字範圍持有內容，不結束會形成循環參考），再解除存放區的接收器。
        if(auto* c=find(context,Kind::Context);c && !c->context.compositions.empty())
            (void)co_await terminate_compositions(context,c->context.compositions,false);
        std::uint64_t store=0;
        std::vector<std::uint64_t> compositions;
        if(auto* c=find(context,Kind::Context)){
            c->context.pushed=false;
            if(c->context.advised){c->context.advised=false;store=c->context.store;}
            // 終止期間新開始的組字：不再通知，直接結束。
            compositions=std::move(c->context.compositions);c->context.compositions.clear();
            for(const auto x:compositions)if(auto* y=find(x,Kind::Composition))y->composition.ended=true;
            for(const auto x:c->context.terminations)compositions.push_back(x);
            c->context.terminations.clear();
        }
        for(const auto x:compositions)(void)co_await drop(x);
        if(store){(void)co_await add_ref(store);(void)co_await com(store,4,{context+5ULL*unit});(void)co_await release(store);}
        if(thread_block && find(thread_block,Kind::ThreadMgr)){
            (void)co_await notify(sinks_of(thread_block,iid_thread_mgr_event_sink),7,{context});
            if(last)(void)co_await notify(sinks_of(thread_block,iid_thread_mgr_event_sink),4,{document});
        }
        (void)co_await drop(context);
        co_return std::uint64_t{0};
    };

    std::uint64_t result=0;
    try{
        if(com_entry){
            // CoCreateInstance(clsid, outer, ctx, riid, ppv)／CoGetClassObject(clsid, ctx, info, riid, ppv)
            const bool instance=name=="CoCreateInstance";
            const auto clsid=read_guid(arg(0));const auto out_at=arg(4),iid_at=arg(3);out(out_at);need(iid_at!=0,e_invalidarg);
            need(com_apartment(threads_.current).has_value() || mta_alive(),co_e_notinitialized);
            need((u32(instance?2:1)&1U)!=0,regdb_e_classnotreg); // 只有 in-process 類別
            if(instance && arg(1))fail(class_e_noaggregation);
            std::uint64_t block=0;
            if(!instance){Object o;o.kind=Kind::Factory;o.clsid=clsid;block=create(std::move(o));}
            else block=acquire(clsid);
            const auto error=code_of([&]{give(block,iid_at,out_at);});
            (void)co_await drop(block);
            if(error)fail(error);
        }else if(family=="msctf.dll"){
            out(arg(0));
            if(name=="TF_CreateThreadMgr"){const auto block=thread_mgr();give_slot(block,0,arg(0));}
            else if(name=="TF_GetThreadMgr"){
                if(const auto f=s.threads.find(current_thread);f!=s.threads.end() && find(f->second,Kind::ThreadMgr))give_slot(f->second,0,arg(0));
            }else if(name=="TF_CreateInputProcessorProfiles" || name=="TF_CreateLangBarMgr" || name=="TF_CreateLangBarItemMgr" ||
                     name=="TF_CreateCategoryMgr" || name=="TF_CreateDisplayAttributeMgr"){
                const auto clsid=name=="TF_CreateInputProcessorProfiles"?clsid_profiles:name=="TF_CreateLangBarMgr"?clsid_langbar_mgr:
                    name=="TF_CreateLangBarItemMgr"?clsid_langbar_item_mgr:name=="TF_CreateCategoryMgr"?clsid_category_mgr:clsid_display_attribute_mgr;
                // 取得的參考直接交給呼叫端（介面槽 0）。
                put_pointer(arg(0),acquire(clsid));
            }else{ // TF_GetGlobalCompartment
                global_compartments();
                give_slot(s.global_compartments,0,arg(0));
            }
        }else if(family=="msctfmonitor.dll"){
            if(name=="InitLocalMsCtfMonitor"){
                need((u32(0)&~3U)==0,e_invalidarg); // ILMCM_CHECKLAYOUTANDTIPENUMERATION｜ILMCM_LANGUAGEBAROFF
                s.monitor=true;
                if(u32(0)&2U)s.floating=8U; // TF_SFT_HIDDEN
            }else{need(s.monitor,s_false);s.monitor=false;}
        }else{
            // ---- COM 方法 ----
            Kind kind=Kind::Factory;std::uint64_t self=0;
            for(const auto candidate:all_kinds){
                const auto list=families_of(candidate);
                for(unsigned i=0;i<list.size() && !self;++i)if(list[i]==family && arg(0)>=std::uint64_t{i}*unit){
                    const auto block=arg(0)-std::uint64_t{i}*unit;
                    if(find(block,candidate)){kind=candidate;self=block;}
                }
                if(self)break;
            }
            need(self!=0,e_pointer);
            if(name=="QueryInterface")give(self,arg(1),arg(2));
            else if(name=="AddRef")result=++s.objects.at(self).refs;
            else if(name=="Release"){const auto refs=s.objects.at(self).refs;result=refs>1?refs-1:0;(void)co_await drop(self);}
            else if(family==f_source){
                auto* o=&s.objects.at(self);
                if(name=="AdviseSink"){
                    need(arg(3)!=0,e_invalidarg);store32(arg(3),0xffffffffU);need(arg(2)!=0,e_invalidarg);
                    const auto iid=read_guid(arg(1));
                    static const Guid thread_sinks[]{iid_thread_mgr_event_sink,iid_thread_focus_sink,iid_active_language_sink,iid_key_trace_sink,
                        iid_ui_element_sink,iid_profile_activation_sink};
                    static const Guid context_sinks[]{iid_text_edit_sink,iid_text_layout_sink,iid_status_sink,iid_context_owner};
                    bool accepted=false;
                    if(kind==Kind::ThreadMgr)accepted=std::find(std::begin(thread_sinks),std::end(thread_sinks),iid)!=std::end(thread_sinks);
                    else if(kind==Kind::Context){
                        accepted=std::find(std::begin(context_sinks),std::end(context_sinks),iid)!=std::end(context_sinks);
                        // ITfContextOwner 只能有一個，且只在沒有文字存放區的內容。
                        if(iid==iid_context_owner){
                            need(!o->context.store,connect_e_cannotconnect);
                            for(const auto& sink:o->sinks)need(sink.iid!=iid_context_owner,connect_e_advise_limit);
                        }
                    }else if(kind==Kind::DocumentMgr)accepted=iid==iid_transitory_extension_sink;
                    else if(kind==Kind::Compartment)accepted=iid==iid_compartment_event_sink;
                    else if(kind==Kind::Profiles)accepted=iid==iid_language_profile_sink;
                    need(accepted,connect_e_cannotconnect);
                    std::uint64_t sink=0;
                    const auto hr=co_await query(arg(2),iid,sink);
                    if(failed(hr) || !sink)fail(connect_e_cannotconnect);
                    const auto cookie=new_cookie();
                    o=find(self,kind);if(!o){(void)co_await release(sink);fail(e_unexpected);}
                    o->sinks.push_back({cookie,iid,sink});
                    if(iid==iid_context_owner && !o->context.owner){o->context.owner=sink;(void)co_await add_ref(sink);}
                    store32(arg(3),cookie);
                }else{
                    const auto cookie=u32(1);
                    const auto at=std::find_if(o->sinks.begin(),o->sinks.end(),[&](const Sink& sink){return sink.cookie==cookie;});
                    need(at!=o->sinks.end(),connect_e_noconnection);
                    const auto sink=at->unknown;const bool owner=at->iid==iid_context_owner;o->sinks.erase(at);
                    std::uint64_t old_owner=0;
                    if(owner && kind==Kind::Context)old_owner=std::exchange(o->context.owner,0);
                    (void)co_await release(sink);(void)co_await release(old_owner);
                }
            }else if(family==f_compartments){
                if(name=="GetCompartment"){
                    out(arg(2));const auto g=read_guid(arg(1));
                    const auto block=compartment_of(self,g);give_slot(block,0,arg(2));
                }else if(name=="ClearCompartment"){
                    const auto g=read_guid(arg(2));
                    auto& store=s.objects.at(self).compartments;
                    const auto f=store.find(g);
                    if(f!=store.end()){
                        const auto block=f->second;auto* c=find(block,Kind::Compartment);
                        need(!c || !c->compartment.owner || c->compartment.owner==u32(1),e_unexpected);
                        store.erase(f);(void)co_await drop(block);
                    }
                }else{
                    out(arg(1));std::vector<std::vector<std::uint8_t>> records;
                    for(const auto& [g,c]:s.objects.at(self).compartments)records.push_back(guid_record(g));
                    make_record_enum(iid_enum_guid,16,std::move(records),arg(1));
                }
            }else if(family==f_compartment){
                auto& c=s.objects.at(self).compartment;
                if(name=="GetValue"){
                    need(arg(1)!=0,e_invalidarg);
                    m.fill(GuestAddress{arg(1)},0,variant_size);
                    if(c.imm){
                        std::int32_t value=0;const int kind_imm=c.imm;
                        const auto hr=co_await imm_read(kind_imm,value);
                        if(hr==0){m.store(GuestAddress{arg(1)},16,vt_i4);store32(arg(1)+8,static_cast<std::uint32_t>(value));co_return (call.return_to(gs,0),std::optional<std::uint32_t>{});}
                    }
                    auto* x=find(self,Kind::Compartment);
                    if(!x || !x->compartment.value)result=s_false;
                    else result=co_await variant_copy(arg(1),x->compartment.value);
                }else{
                    need(arg(2)!=0,e_invalidarg);
                    const auto type=static_cast<std::uint16_t>(m.load(GuestAddress{arg(2)},16));
                    need(type==vt_i4 || type==vt_bstr || type==vt_unknown || type==vt_empty,e_invalidarg);
                    std::uint64_t copy=0;
                    if(type!=vt_empty){
                        copy=variant_alloc();
                        const auto hr=co_await variant_copy(copy,arg(2));
                        if(failed(hr)){(void)co_await variant_free(copy);fail(static_cast<std::uint32_t>(hr));}
                    }
                    auto* x=find(self,Kind::Compartment);if(!x){(void)co_await variant_free(copy);fail(e_unexpected);}
                    const auto old=std::exchange(x->compartment.value,copy);x->compartment.owner=u32(1);
                    const int kind_imm=x->compartment.imm;const auto g=x->compartment.guid;
                    (void)co_await variant_free(old);
                    if(kind_imm && type==vt_i4)(void)co_await imm_write(kind_imm,static_cast<std::int32_t>(m.load(GuestAddress{arg(2)+8},32)));
                    if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},g);}))fail(error);
                    (void)co_await notify(sinks_of(self,iid_compartment_event_sink),3,{slot(at_guid)});
                }
            }else if(kind==Kind::ThreadMgr){
                const auto thread_block=self;
                auto* t=&s.objects.at(self).thread;
                if(family==f_thread){
                    if(name=="Activate" || name=="ActivateEx"){
                        need(arg(1)!=0,e_invalidarg);
                        if(!t->activations){t->client=s.next_client++;t->flags=name=="ActivateEx"?u32(2):0U;}
                        ++t->activations;store32(arg(1),t->client);
                        if(t->activations==1){
                            // 執行緒取得焦點通知；再以目前焦點視窗同步關聯的文件管理員。
                            (void)co_await notify(sinks_of(self,iid_thread_focus_sink),3,{});
                            t=find(self,Kind::ThreadMgr)?&s.objects.at(self).thread:nullptr;
                            if(t){t->focus_synced=false;(void)co_await sync_focus(self);}
                        }
                    }else if(name=="Deactivate"){
                        need(t->activations>0,e_unexpected);
                        if(--t->activations==0){
                            (void)co_await deactivate_tip(self);
                            if(auto* x=find(self,Kind::ThreadMgr))x->thread.focus_associated=false;
                            (void)co_await set_focus(self,0);
                            (void)co_await notify(sinks_of(self,iid_thread_focus_sink),4,{});
                            if(auto* x=find(self,Kind::ThreadMgr))x->thread.flags=0;
                        }
                    }else if(name=="CreateDocumentMgr"){
                        Object o;o.kind=Kind::DocumentMgr;o.owner_thread=self;
                        const auto block=hand_out(std::move(o),0,arg(1));
                        s.objects.at(self).thread.documents.push_back(block);
                    }else if(name=="EnumDocumentMgrs"){
                        out(arg(1));const auto list=t->documents;
                        const auto hr=co_await make_enum(iid_enum_document_mgrs,list,arg(1));if(hr)fail(static_cast<std::uint32_t>(hr));
                    }else if(name=="GetFocus"){
                        out(arg(1));(void)co_await sync_focus(self);
                        if(auto* x=find(self,Kind::ThreadMgr);x && x->thread.focus)give_slot(x->thread.focus,0,arg(1));
                        else result=s_false;
                    }else if(name=="SetFocus"){
                        std::uint64_t document=0;
                        if(arg(1)){document=owner_of(arg(1),Kind::DocumentMgr);need(document!=0,e_invalidarg);}
                        if(auto* x=find(self,Kind::ThreadMgr))x->thread.focus_associated=false;
                        result=co_await set_focus(self,document);
                    }else if(name=="AssociateFocus"){
                        need(arg(1)!=0 && arg(3)!=0,e_invalidarg);put_pointer(arg(3),0);
                        std::uint64_t document=0;
                        if(arg(2)){document=owner_of(arg(2),Kind::DocumentMgr);need(document!=0,e_invalidarg);}
                        const auto window=arg(1)&mask;
                        std::uint64_t previous=0;
                        if(const auto f=t->associations.find(window);f!=t->associations.end()){previous=f->second;t->associations.erase(f);}
                        if(document){hold(document);t->associations.emplace(window,document);}
                        if(previous)put_pointer(arg(3),previous); // 舊的關聯參考移交給呼叫端
                        t->focus_synced=false;
                        (void)co_await sync_focus(self);
                    }else if(name=="IsThreadFocus"){
                        need(arg(1)!=0,e_invalidarg);
                        const auto window=(co_await api("user32.dll","GetFocus",{}))&mask;
                        std::uint64_t owner=0;
                        if(window)owner=static_cast<std::uint32_t>(co_await api("user32.dll","GetWindowThreadProcessId",{window,0}));
                        const auto me=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetCurrentThreadId",{}));
                        store32(arg(1),window && owner==me?1U:0U);
                    }else if(name=="GetFunctionProvider"){
                        out(arg(2));const auto clsid=read_guid(arg(1));
                        const auto c=s.client_ids.find(clsid);need(c!=s.client_ids.end(),tf_e_noprovider);
                        const auto p=t->providers.find(c->second);need(p!=t->providers.end(),tf_e_noprovider);
                        const auto provider=p->second;(void)co_await add_ref(provider);put_pointer(arg(2),provider);
                    }else if(name=="EnumFunctionProviders"){
                        out(arg(1));std::vector<std::uint64_t> list;for(const auto& [c,p]:t->providers)list.push_back(p);
                        const auto hr=co_await make_enum(iid_enum_function_providers,list,arg(1));if(hr)fail(static_cast<std::uint32_t>(hr));
                    }else if(name=="GetGlobalCompartment"){
                        out(arg(1));
                        global_compartments();
                        give_slot(s.global_compartments,0,arg(1));
                    }else if(name=="GetActiveFlags"){
                        need(arg(1)!=0,e_invalidarg);store32(arg(1),t->activations?(t->flags|0x80000000U):0U);
                    }else result=e_notimpl;
                }else if(family==f_keystroke){
                    // 按鍵：保留按鍵優先，再交給前景用戶端的 ITfKeyEventSink。
                    const auto modifiers_now=[&]()->Task{
                        std::uint32_t mods=0;
                        const std::pair<std::uint32_t,std::uint32_t> keys[]{{0x12,1},{0x11,2},{0x10,4},{0xA5,8},{0xA3,0x10},{0xA1,0x20},{0xA4,0x40},{0xA2,0x80},{0xA0,0x100}};
                        for(const auto& [vk,bit]:keys)if((co_await api("user32.dll","GetKeyState",{vk}))&0x8000U)mods|=bit;
                        co_return std::uint64_t{mods};
                    };
                    const auto matches=[&](const Preserved& p,std::uint32_t vk,std::uint32_t mods,bool up){
                        if(p.vk!=vk || ((p.modifiers&0x200U)!=0)!=up)return false;
                        if(p.modifiers&0x400U)return true;
                        const auto want=p.modifiers&0x1ffU;
                        // 一般修飾鍵（ALT、CONTROL、SHIFT）比對左右任一；指定左右時要求該側。
                        const std::uint32_t generic[]{1,2,4},left[]{0x40,0x80,0x100},right[]{8,0x10,0x20};
                        for(int i=0;i<3;++i){
                            const bool down=(mods&generic[i])!=0;
                            if(want&(left[i]|right[i])){
                                if(((want&left[i])!=0)!=((mods&left[i])!=0) || ((want&right[i])!=0)!=((mods&right[i])!=0))return false;
                            }else if(((want&generic[i])!=0)!=down)return false;
                        }
                        return true;
                    };
                    const auto preserved_hit=[&](std::uint32_t vk,bool up,std::uint64_t mods,Preserved& hit){
                        auto* x=find(thread_block,Kind::ThreadMgr);if(!x)return false;
                        for(const auto& p:x->thread.preserved)if(matches(p,vk,static_cast<std::uint32_t>(mods),up)){hit=p;return true;}
                        return false;
                    };
                    if(name=="AdviseKeyEventSink"){
                        need(arg(2)!=0,e_invalidarg);need(!t->key_sinks.contains(u32(1)),connect_e_advise_limit);
                        std::uint64_t sink=0;(void)co_await query(arg(2),guid(0xaa80e7f5,0x2021,0x11d2,{0x93,0xe0,0x00,0x60,0xb0,0x67,0xb8,0x6e}),sink);
                        need(sink!=0,e_invalidarg);
                        auto* x=find(self,Kind::ThreadMgr);if(!x){(void)co_await release(sink);fail(e_unexpected);}
                        x->thread.key_sinks.emplace(u32(1),sink);
                        if(u32(3))x->thread.foreground=u32(1);
                        if(u32(3))(void)co_await com(sink,3,{1}); // OnSetFocus(TRUE)
                    }else if(name=="UnadviseKeyEventSink"){
                        const auto f=t->key_sinks.find(u32(1));need(f!=t->key_sinks.end(),connect_e_noconnection);
                        const auto sink=f->second;t->key_sinks.erase(f);if(t->foreground==u32(1))t->foreground=0;
                        (void)co_await release(sink);
                    }else if(name=="GetForeground"){
                        need(arg(1)!=0,e_invalidarg);Guid clsid{};
                        for(const auto& [g,id]:s.client_ids)if(id==t->foreground && t->foreground)clsid=g;
                        write_guid(arg(1),clsid);if(!t->foreground)result=s_false;
                    }else if(name=="TestKeyDown" || name=="TestKeyUp" || name=="KeyDown" || name=="KeyUp"){
                        need(arg(3)!=0,e_invalidarg);store32(arg(3),0);
                        (void)co_await sync_focus(self);
                        const bool up=name.ends_with("Up"),test=name.starts_with("Test");
                        const auto vk=static_cast<std::uint32_t>(arg(1)&0xffU);
                        const auto mods=co_await modifiers_now();
                        // 按鍵追蹤（KeyDown／KeyUp）。
                        if(!test)(void)co_await notify(sinks_of(self,iid_key_trace_sink),up?4U:3U,{arg(1),arg(2)});
                        Preserved hit;
                        if(preserved_hit(vk,up,mods,hit)){
                            store32(arg(3),1);
                            if(!test){
                                auto* x=find(self,Kind::ThreadMgr);
                                const auto f=x?x->thread.key_sinks.find(hit.client):decltype(x->thread.key_sinks.end()){};
                                if(x && f!=x->thread.key_sinks.end()){
                                    const auto sink=f->second;const auto ctx=focus_context(self);
                                    if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},hit.guid);store32(slot(at_u32),0);}))fail(error);
                                    (void)co_await add_ref(sink);
                                    (void)co_await com(sink,8,{ctx,slot(at_guid),slot(at_u32)});
                                    (void)co_await release(sink);
                                    store32(arg(3),static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32)},32)));
                                }
                            }
                        }else{
                            auto* x=find(self,Kind::ThreadMgr);
                            const auto f=x && x->thread.foreground?x->thread.key_sinks.find(x->thread.foreground):decltype(x->thread.key_sinks.end()){};
                            if(x && x->thread.foreground && f!=x->thread.key_sinks.end()){
                                const auto sink=f->second;const auto ctx=focus_context(self);
                                const unsigned index=test?(up?5U:4U):(up?7U:6U);
                                if(const auto error=code_of([&]{ensure();store32(slot(at_u32),0);}))fail(error);
                                (void)co_await add_ref(sink);
                                const auto hr=co_await com(sink,index,{ctx,arg(1),arg(2),slot(at_u32)});
                                (void)co_await release(sink);
                                if(!failed(hr))store32(arg(3),static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32)},32)));
                            }
                        }
                    }else if(name=="GetPreservedKey"){
                        need(arg(2)!=0 && arg(3)!=0,e_invalidarg);write_guid(arg(3),Guid{});
                        const auto vk=static_cast<std::uint32_t>(m.load(GuestAddress{arg(2)},32)),mods=static_cast<std::uint32_t>(m.load(GuestAddress{arg(2)+4},32));
                        result=s_false;
                        for(const auto& p:t->preserved)if(p.vk==vk && p.modifiers==mods){write_guid(arg(3),p.guid);result=0;break;}
                    }else if(name=="IsPreservedKey"){
                        need(arg(2)!=0 && arg(3)!=0,e_invalidarg);const auto g=read_guid(arg(1));
                        const auto vk=static_cast<std::uint32_t>(m.load(GuestAddress{arg(2)},32)),mods=static_cast<std::uint32_t>(m.load(GuestAddress{arg(2)+4},32));
                        bool found=false;for(const auto& p:t->preserved)if(p.guid==g && p.vk==vk && p.modifiers==mods)found=true;
                        store32(arg(3),found?1U:0U);if(!found)result=s_false;
                    }else if(name=="PreserveKey"){
                        need(arg(3)!=0,e_invalidarg);const auto g=read_guid(arg(2));
                        Preserved p;p.guid=g;p.client=u32(1);
                        p.vk=static_cast<std::uint32_t>(m.load(GuestAddress{arg(3)},32));p.modifiers=static_cast<std::uint32_t>(m.load(GuestAddress{arg(3)+4},32));
                        need(p.vk!=0,e_invalidarg);
                        if(arg(4) && u32(5))p.description=read_utf16(m,GuestAddress{arg(4)},std::min<std::uint32_t>(u32(5),4096));
                        for(const auto& q:t->preserved)need(!(q.vk==p.vk && q.modifiers==p.modifiers),tf_e_already_exists); // 同一 GUID 可保留多個按鍵
                        t->preserved.push_back(std::move(p));
                    }else if(name=="UnpreserveKey"){
                        const auto g=read_guid(arg(1));need(arg(2)!=0,e_invalidarg);
                        const auto vk=static_cast<std::uint32_t>(m.load(GuestAddress{arg(2)},32)),mods=static_cast<std::uint32_t>(m.load(GuestAddress{arg(2)+4},32));
                        const auto before=t->preserved.size();
                        std::erase_if(t->preserved,[&](const Preserved& p){return p.guid==g && p.vk==vk && p.modifiers==mods;});
                        need(t->preserved.size()!=before,connect_e_noconnection);
                    }else if(name=="SetPreservedKeyDescription"){
                        const auto g=read_guid(arg(1));need(arg(2)!=0 || u32(3)==0,e_invalidarg);
                        const auto text=u32(3)?read_utf16(m,GuestAddress{arg(2)},std::min<std::uint32_t>(u32(3),4096)):std::u16string{};
                        bool found=false;for(auto& p:t->preserved)if(p.guid==g){p.description=text;found=true;}
                        need(found,e_invalidarg);
                    }else if(name=="GetPreservedKeyDescription"){
                        const auto g=read_guid(arg(1));need(arg(2)!=0,e_invalidarg);put_pointer(arg(2),0);
                        std::optional<std::u16string> text;for(const auto& p:t->preserved)if(p.guid==g)text=p.description;
                        need(text.has_value(),e_invalidarg);
                        const auto value=co_await bstr(*text);need(value!=0,e_outofmemory);put_pointer(arg(2),value);
                    }else{ // SimulatePreservedKey(ctx, guid, &fEaten)
                        need(arg(3)!=0,e_invalidarg);store32(arg(3),0);const auto g=read_guid(arg(2));
                        std::optional<std::uint32_t> client;for(const auto& p:t->preserved)if(p.guid==g)client=p.client;
                        need(client.has_value(),e_invalidarg);
                        const auto f=t->key_sinks.find(*client);
                        if(f!=t->key_sinks.end()){
                            const auto sink=f->second;
                            if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},g);store32(slot(at_u32),0);}))fail(error);
                            (void)co_await add_ref(sink);(void)co_await com(sink,8,{arg(1),slot(at_guid),slot(at_u32)});(void)co_await release(sink);
                            store32(arg(3),static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32)},32)));
                        }
                    }
                }else if(family==f_pump){
                    need(arg(1)!=0 && arg(name.starts_with("Peek")?6:5)!=0,e_invalidarg);
                    (void)co_await sync_focus(self);
                    std::uint64_t value=0;
                    if(name.starts_with("Peek"))value=co_await api("user32.dll",name=="PeekMessageA"?"PeekMessageA":"PeekMessageW",{arg(1),arg(2),u32(3),u32(4),u32(5)});
                    else value=co_await api("user32.dll",name=="GetMessageA"?"GetMessageA":"GetMessageW",{arg(1),arg(2),u32(3),u32(4)});
                    store32(arg(name.starts_with("Peek")?6:5),static_cast<std::uint32_t>(value));
                }else if(family==f_ui){
                    if(name=="BeginUIElement"){
                        need(arg(1)!=0 && arg(2)!=0 && arg(3)!=0,e_invalidarg);
                        store32(arg(2),1);
                        (void)co_await add_ref(arg(1));
                        auto* x=find(self,Kind::ThreadMgr);if(!x){(void)co_await release(arg(1));fail(e_unexpected);}
                        const auto id=x->thread.next_element++;x->thread.elements.emplace(id,arg(1));store32(arg(3),id);
                        // UI 元素接收器決定是否由文字服務自行顯示（任一接收器回 FALSE 即不顯示）。
                        std::uint32_t show=1;
                        for(const auto sink:sinks_of(self,iid_ui_element_sink)){
                            if(const auto error=code_of([&]{ensure();store32(slot(at_u32),1);}))fail(error);
                            (void)co_await add_ref(sink);(void)co_await com(sink,3,{id,slot(at_u32)});(void)co_await release(sink);
                            if(!m.load(GuestAddress{slot(at_u32)},32))show=0;
                        }
                        store32(arg(2),show);
                    }else if(name=="UpdateUIElement" || name=="EndUIElement"){
                        const auto id=u32(1);need(t->elements.contains(id),e_invalidarg);
                        (void)co_await notify(sinks_of(self,iid_ui_element_sink),name=="UpdateUIElement"?4U:5U,{id});
                        if(name=="EndUIElement"){
                            auto* x=find(self,Kind::ThreadMgr);
                            if(x){if(const auto f=x->thread.elements.find(id);f!=x->thread.elements.end()){const auto e=f->second;x->thread.elements.erase(f);(void)co_await release(e);}}
                        }
                    }else if(name=="GetUIElement"){
                        out(arg(2));const auto f=t->elements.find(u32(1));need(f!=t->elements.end(),e_invalidarg);
                        const auto e=f->second;(void)co_await add_ref(e);put_pointer(arg(2),e);
                    }else{
                        out(arg(1));std::vector<std::uint64_t> list;for(const auto& [i,e]:t->elements)list.push_back(e);
                        const auto hr=co_await make_enum(iid_enum_ui_elements,list,arg(1));if(hr)fail(static_cast<std::uint32_t>(hr));
                    }
                }else if(family==f_single){
                    const auto client=u32(1);const auto iid=read_guid(arg(2));
                    need(iid==iid_function_provider,connect_e_cannotconnect);
                    if(name=="AdviseSingleSink"){
                        need(arg(3)!=0,e_invalidarg);need(!t->providers.contains(client),connect_e_advise_limit);
                        std::uint64_t provider=0;(void)co_await query(arg(3),iid_function_provider,provider);need(provider!=0,e_invalidarg);
                        auto* x=find(self,Kind::ThreadMgr);if(!x){(void)co_await release(provider);fail(e_unexpected);}
                        x->thread.providers.emplace(client,provider);
                    }else{
                        const auto f=t->providers.find(client);need(f!=t->providers.end(),connect_e_noconnection);
                        const auto provider=f->second;t->providers.erase(f);(void)co_await release(provider);
                    }
                }else{ // ITfClientId::GetClientId
                    need(arg(2)!=0,e_invalidarg);store32(arg(2),client_for(read_guid(arg(1))));
                }
            }else if(kind==Kind::DocumentMgr){
                auto* o=&s.objects.at(self);
                if(name=="CreateContext"){
                    need(arg(4)!=0 && arg(5)!=0,e_invalidarg);put_pointer(arg(4),0);store32(arg(5),0);
                    std::uint64_t store=0,owner=0;
                    if(arg(3)){
                        (void)co_await query(arg(3),iid_text_store_acp,store);
                        if(!store)(void)co_await query(arg(3),iid_context_owner,owner);
                    }
                    Object c;c.kind=Kind::Context;c.context.document=self;c.context.client=u32(1);c.context.flags=u32(2);
                    c.context.store=store;c.context.owner=owner;
                    if(auto* d=find(self,Kind::DocumentMgr))c.context.thread=d->owner_thread;
                    std::uint64_t block=0;
                    if(const auto error=code_of([&]{block=create(std::move(c));})){(void)co_await release(store);(void)co_await release(owner);fail(error);}
                    put_pointer(arg(4),block);
                    store32(arg(5),s.objects.at(block).context.next_cookie++); // 文字存放區的編輯 Cookie（應用程式自身的讀寫）
                }else if(name=="Push"){
                    const auto context=owner_of(arg(1),Kind::Context);need(context!=0,e_invalidarg);
                    need(o->stack.size()<2,tf_e_stackfull);
                    need(!s.objects.at(context).context.pushed,e_invalidarg);
                    const bool first=o->stack.empty();
                    hold(context);o->stack.push_back(context);s.objects.at(context).context.pushed=true;
                    // 文字存放區：AdviseSink(IID_ITextStoreACPSink, 本內容的接收器, TS_AS_ALL_SINKS)
                    if(const auto store=s.objects.at(context).context.store){
                        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},iid_text_store_acp_sink);}))fail(error);
                        const auto hr=co_await com(store,3,{slot(at_guid),context+5ULL*unit,0x1f});
                        if(failed(hr)){
                            if(auto* d=find(self,Kind::DocumentMgr))std::erase(d->stack,context);
                            if(auto* c=find(context,Kind::Context))c->context.pushed=false;
                            (void)co_await drop(context);fail(static_cast<std::uint32_t>(hr));
                        }
                        if(auto* c=find(context,Kind::Context))c->context.advised=true;
                    }
                    auto* d=find(self,Kind::DocumentMgr);const auto thread_block=d?d->owner_thread:0;
                    if(thread_block){
                        if(first)(void)co_await notify(sinks_of(thread_block,iid_thread_mgr_event_sink),3,{self});
                        (void)co_await notify(sinks_of(thread_block,iid_thread_mgr_event_sink),6,{context});
                    }
                }else if(name=="Pop"){
                    need(u32(1)<=1,e_invalidarg);need(!o->stack.empty(),e_fail);
                    if(u32(1)==1){while(auto* x=find(self,Kind::DocumentMgr)){if(x->stack.empty())break;(void)co_await pop_context(self,true);}}
                    else{need(o->stack.size()>1,e_fail);(void)co_await pop_context(self,true);}
                }else if(name=="GetTop" || name=="GetBase"){
                    out(arg(1));
                    if(o->stack.empty())result=0;
                    else give_slot(name=="GetTop"?o->stack.back():o->stack.front(),0,arg(1));
                }else{ // EnumContexts（由上而下）
                    out(arg(1));std::vector<std::uint64_t> list(o->stack.rbegin(),o->stack.rend());
                    const auto hr=co_await make_enum(iid_enum_contexts,list,arg(1));if(hr)fail(static_cast<std::uint32_t>(hr));
                }
            }else if(kind==Kind::Profiles){
                const auto thread_block=[&]{const auto f=s.threads.find(current_thread);return f!=s.threads.end() && find(f->second,Kind::ThreadMgr)?f->second:0;}();
                const auto read_text=[&](std::uint64_t p,std::uint32_t count){return p && count?read_utf16(m,GuestAddress{p},std::min<std::uint32_t>(count,4096)):std::u16string{};};
                if(name=="Register"){s.registered.insert(read_guid(arg(1)));}
                else if(name=="Unregister"){
                    const auto clsid=read_guid(arg(1));need(s.registered.erase(clsid)>0,e_fail);
                    std::erase_if(s.profiles,[&](const TipProfile& p){return p.clsid==clsid;});
                }else if(name=="AddLanguageProfile" || name=="RegisterProfile"){
                    const bool mgr=name=="RegisterProfile";
                    const auto clsid=read_guid(arg(1));const auto langid=static_cast<std::uint16_t>(arg(2));const auto profile=read_guid(arg(3));
                    if(!mgr)need(s.registered.contains(clsid),e_fail);else s.registered.insert(clsid);
                    TipProfile p;p.clsid=clsid;p.langid=langid;p.profile=profile;
                    p.description=read_text(arg(4),u32(5));p.icon_file=read_text(arg(6),u32(7));p.icon_index=u32(8);
                    if(mgr){p.enabled=u32(11)!=0;p.by_default=u32(11)!=0;}
                    if(auto* existing=find_profile(clsid,langid,profile))*existing=p;else s.profiles.push_back(p);
                }else if(name=="RemoveLanguageProfile" || name=="UnregisterProfile"){
                    const auto clsid=read_guid(arg(1));const auto langid=static_cast<std::uint16_t>(arg(2));const auto profile=read_guid(arg(3));
                    const auto before=s.profiles.size();
                    std::erase_if(s.profiles,[&](const TipProfile& p){return p.clsid==clsid && p.langid==langid && p.profile==profile;});
                    need(s.profiles.size()!=before,e_invalidarg);
                }else if(name=="EnumInputProcessorInfo"){
                    out(arg(1));std::vector<std::vector<std::uint8_t>> records;for(const auto& g:s.registered)records.push_back(guid_record(g));
                    make_record_enum(iid_enum_guid,16,std::move(records),arg(1));
                }else if(name=="GetDefaultLanguageProfile"){
                    need(arg(3)!=0 && arg(4)!=0,e_invalidarg);const auto langid=static_cast<std::uint16_t>(arg(1));
                    write_guid(arg(3),Guid{});write_guid(arg(4),Guid{});
                    if(const auto f=s.defaults.find(langid);f!=s.defaults.end()){write_guid(arg(3),f->second.first);write_guid(arg(4),f->second.second);}
                    else{
                        result=s_false;
                        for(const auto& p:s.profiles)if(p.langid==langid && p.enabled && p.by_default){write_guid(arg(3),p.clsid);write_guid(arg(4),p.profile);result=0;break;}
                    }
                }else if(name=="SetDefaultLanguageProfile"){
                    const auto langid=static_cast<std::uint16_t>(arg(1));const auto clsid=read_guid(arg(2)),profile=read_guid(arg(3));
                    need(find_profile(clsid,langid,profile)!=nullptr,e_invalidarg);s.defaults[langid]={clsid,profile};
                }else if(name=="ActivateLanguageProfile"){
                    const auto clsid=read_guid(arg(1));const auto langid=static_cast<std::uint16_t>(arg(2));const auto profile=read_guid(arg(3));
                    auto* p=find_profile(clsid,langid,profile);need(p!=nullptr && p->enabled,e_invalidarg);
                    need(thread_block!=0,e_unexpected);
                    const auto copy=*p;result=co_await activate_tip(thread_block,copy);
                }else if(name=="GetActiveLanguageProfile"){
                    need(arg(2)!=0 && arg(3)!=0,e_invalidarg);const auto clsid=read_guid(arg(1));
                    const auto layout=co_await current_layout();
                    m.store(GuestAddress{arg(2)},16,layout&0xffffU);write_guid(arg(3),Guid{});
                    if(const auto* tip=active_tip(thread_block);tip && tip->clsid==clsid){m.store(GuestAddress{arg(2)},16,tip->langid);write_guid(arg(3),tip->profile);}
                    else if(clsid!=Guid{})result=s_false;
                }else if(name=="GetLanguageProfileDescription"){
                    need(arg(4)!=0,e_invalidarg);put_pointer(arg(4),0);
                    const auto* p=find_profile(read_guid(arg(1)),static_cast<std::uint16_t>(arg(2)),read_guid(arg(3)));need(p!=nullptr,e_invalidarg);
                    const auto text=p->description;const auto value=co_await bstr(text);need(value!=0,e_outofmemory);put_pointer(arg(4),value);
                }else if(name=="GetCurrentLanguage"){
                    need(arg(1)!=0,e_invalidarg);const auto layout=co_await current_layout();m.store(GuestAddress{arg(1)},16,layout&0xffffU);
                }else if(name=="ChangeCurrentLanguage"){
                    const auto langid=static_cast<std::uint16_t>(arg(1));
                    std::vector<std::uint64_t> layouts;(void)co_await keyboard_layouts(layouts);
                    const auto f=std::find_if(layouts.begin(),layouts.end(),[&](std::uint64_t h){return (h&0xffffU)==langid;});
                    need(f!=layouts.end(),e_invalidarg);
                    // ITfLanguageProfileNotifySink：OnLanguageChange(langid, &fAccept) 可否決，之後 OnLanguageChanged。
                    for(const auto sink:sinks_of(self,iid_language_profile_sink)){
                        if(const auto error=code_of([&]{ensure();store32(slot(at_u32),1);}))fail(error);
                        (void)co_await add_ref(sink);(void)co_await com(sink,3,{langid,slot(at_u32)});(void)co_await release(sink);
                        if(!m.load(GuestAddress{slot(at_u32)},32))fail(e_fail);
                    }
                    (void)co_await api("user32.dll","ActivateKeyboardLayout",{*f,0});
                    (void)co_await notify(sinks_of(self,iid_language_profile_sink),4,{});
                }else if(name=="GetLanguageList"){
                    need(arg(1)!=0 && arg(2)!=0,e_invalidarg);put_pointer(arg(1),0);store32(arg(2),0);
                    std::vector<std::uint64_t> layouts;(void)co_await keyboard_layouts(layouts);
                    std::vector<std::uint16_t> list;
                    for(const auto h:layouts)if(std::find(list.begin(),list.end(),static_cast<std::uint16_t>(h))==list.end())list.push_back(static_cast<std::uint16_t>(h));
                    for(const auto& p:s.profiles)if(p.enabled && std::find(list.begin(),list.end(),p.langid)==list.end())list.push_back(p.langid);
                    if(!list.empty()){
                        const auto buffer=(co_await api("ole32.dll","CoTaskMemAlloc",{list.size()*2}))&mask;need(buffer!=0,e_outofmemory);
                        for(std::size_t i=0;i<list.size();++i)m.store(GuestAddress{buffer+i*2},16,list[i]);
                        put_pointer(arg(1),buffer);store32(arg(2),static_cast<std::uint32_t>(list.size()));
                    }
                }else if(name=="EnumLanguageProfiles"){
                    out(arg(2));const auto langid=static_cast<std::uint16_t>(arg(1));
                    const auto* tip=active_tip(thread_block);
                    std::vector<std::vector<std::uint8_t>> records;
                    // TF_LANGUAGEPROFILE：clsid、langid(+16)、catid(+20)、fActive(+36)、guidProfile(+40)
                    for(const auto& p:s.profiles)if(p.langid==langid){
                        std::vector<std::uint8_t> r(56,0);
                        std::copy(p.clsid.begin(),p.clsid.end(),r.begin());r[16]=static_cast<std::uint8_t>(p.langid);r[17]=static_cast<std::uint8_t>(p.langid>>8);
                        std::copy(category_tip_keyboard.begin(),category_tip_keyboard.end(),r.begin()+20);
                        r[36]=tip && tip->clsid==p.clsid && tip->profile==p.profile?1:0;
                        std::copy(p.profile.begin(),p.profile.end(),r.begin()+40);records.push_back(std::move(r));
                    }
                    make_record_enum(iid_enum_language_profiles,56,std::move(records),arg(2));
                }else if(name=="EnableLanguageProfile" || name=="EnableLanguageProfileByDefault"){
                    auto* p=find_profile(read_guid(arg(1)),static_cast<std::uint16_t>(arg(2)),read_guid(arg(3)));need(p!=nullptr,e_invalidarg);
                    (name=="EnableLanguageProfile"?p->enabled:p->by_default)=u32(4)!=0;
                }else if(name=="IsEnabledLanguageProfile"){
                    need(arg(4)!=0,e_invalidarg);
                    const auto* p=find_profile(read_guid(arg(1)),static_cast<std::uint16_t>(arg(2)),read_guid(arg(3)));need(p!=nullptr,e_invalidarg);
                    store32(arg(4),p->enabled?1U:0U);
                }else if(name=="SubstituteKeyboardLayout"){
                    need(find_profile(read_guid(arg(1)),static_cast<std::uint16_t>(arg(2)),read_guid(arg(3)))!=nullptr,e_invalidarg);
                }else if(name=="ActivateProfile"){
                    const auto type=u32(1);
                    if(type==2){ // TF_PROFILETYPE_KEYBOARDLAYOUT
                        need(arg(5)!=0,e_invalidarg);
                        if(thread_block)(void)co_await deactivate_tip(thread_block);
                        const auto hr=co_await api("user32.dll","ActivateKeyboardLayout",{arg(5)&mask,0});need(hr!=0,e_invalidarg);
                        if(thread_block){
                            if(const auto error=code_of([&]{ensure();m.fill(GuestAddress{slot(at_big)},0,32);}))fail(error);
                            (void)co_await notify(sinks_of(thread_block,iid_profile_activation_sink),3,{2,arg(2)&0xffffU,slot(at_big),slot(at_big),slot(at_big+16),arg(5)&mask,1});
                        }
                    }else{
                        need(type==1,e_invalidarg);
                        auto* p=find_profile(read_guid(arg(3)),static_cast<std::uint16_t>(arg(2)),read_guid(arg(4)));need(p!=nullptr && p->enabled,e_invalidarg);
                        need(thread_block!=0,e_unexpected);
                        const auto copy=*p;result=co_await activate_tip(thread_block,copy);
                    }
                }else if(name=="DeactivateProfile"){
                    if(u32(1)==1 && thread_block){
                        const auto* tip=active_tip(thread_block);
                        need(tip && tip->clsid==read_guid(arg(3)),e_invalidarg);
                        (void)co_await deactivate_tip(thread_block);
                    }else need(u32(1)==2,e_invalidarg);
                }else if(name=="GetProfile"){
                    need(arg(6)!=0,e_invalidarg);
                    std::vector<std::uint8_t> record;
                    if(u32(1)==2){
                        std::vector<std::uint64_t> layouts;(void)co_await keyboard_layouts(layouts);
                        const auto hkl=arg(5)&mask;need(std::find(layouts.begin(),layouts.end(),hkl)!=layouts.end(),s_false);
                        const auto current=co_await current_layout();
                        record=profile_record(2,static_cast<std::uint16_t>(hkl),Guid{},Guid{},hkl,2U|(current==hkl?1U:0U));
                    }else{
                        const auto* p=find_profile(read_guid(arg(3)),static_cast<std::uint16_t>(arg(2)),read_guid(arg(4)));need(p!=nullptr,s_false);
                        const auto* tip=active_tip(thread_block);
                        record=profile_record(1,p->langid,p->clsid,p->profile,0,(p->enabled?2U:0U)|(tip && tip->clsid==p->clsid && tip->profile==p->profile?1U:0U));
                    }
                    m.write(GuestAddress{arg(6)},record);
                }else if(name=="EnumProfiles"){
                    out(arg(2));const auto langid=static_cast<std::uint16_t>(arg(1));
                    std::vector<std::uint64_t> layouts;(void)co_await keyboard_layouts(layouts);
                    const auto current=co_await current_layout();
                    const auto* tip=active_tip(thread_block);
                    std::vector<std::vector<std::uint8_t>> records;std::size_t element=0;
                    for(const auto h:layouts)if(!langid || (h&0xffffU)==langid){
                        records.push_back(profile_record(2,static_cast<std::uint16_t>(h),Guid{},Guid{},h,2U|(h==current && !tip?1U:0U)));element=records.back().size();
                    }
                    for(const auto& p:s.profiles)if(!langid || p.langid==langid){
                        records.push_back(profile_record(1,p.langid,p.clsid,p.profile,0,(p.enabled?2U:0U)|(tip && tip->clsid==p.clsid && tip->profile==p.profile?1U:0U)));
                        element=records.back().size();
                    }
                    if(!element)element=profile_record(2,0,Guid{},Guid{},0,0).size();
                    make_record_enum(iid_enum_profiles,element,std::move(records),arg(2));
                }else if(name=="ReleaseInputProcessor"){
                    const auto clsid=read_guid(arg(1));
                    if(const auto* tip=active_tip(thread_block);tip && tip->clsid==clsid)(void)co_await deactivate_tip(thread_block);
                    else result=s_false;
                }else{ // GetActiveProfile(catid, &profile)
                    need(arg(2)!=0,e_invalidarg);const auto catid=read_guid(arg(1));
                    need(catid==category_tip_keyboard,e_invalidarg);
                    if(const auto* tip=active_tip(thread_block))m.write(GuestAddress{arg(2)},profile_record(1,tip->langid,tip->clsid,tip->profile,0,3));
                    else{const auto h=co_await current_layout();m.write(GuestAddress{arg(2)},profile_record(2,static_cast<std::uint16_t>(h),Guid{},Guid{},h,3));}
                }
            }else if(kind==Kind::LangBarMgr){
                const auto current_id=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetCurrentThreadId",{}));
                const auto this_thread=[&](std::uint32_t id){return id==0 || id==current_id;};
                if(name=="AdviseEventSink"){
                    need(arg(1)!=0 && arg(4)!=0,e_invalidarg);
                    std::uint64_t sink=0;(void)co_await query(arg(1),guid(0x18a4e900,0xe0ae,0x11d2,{0xaf,0xdd,0x00,0x10,0x5a,0x27,0x99,0xb5}),sink);
                    need(sink!=0,e_invalidarg);
                    const auto cookie=new_cookie();s.langbar_sinks[cookie]={sink,current_thread};store32(arg(4),cookie);
                }else if(name=="UnAdviseEventSink"){
                    const auto f=s.langbar_sinks.find(u32(1));need(f!=s.langbar_sinks.end(),e_invalidarg);
                    const auto sink=f->second.first;s.langbar_sinks.erase(f);(void)co_await release(sink);
                }else if(name=="GetThreadMarshalInterface"){
                    out(arg(4));need(this_thread(u32(1)),e_fail);
                    // dwType：0 執行緒管理員、1 語言列項目管理員、2 設定檔
                    std::uint64_t block=0;
                    if(u32(2)==0)block=thread_mgr();
                    else if(u32(2)==1){
                        if(const auto f=s.item_mgrs.find(current_thread);f!=s.item_mgrs.end() && find(f->second,Kind::LangBarItemMgr))block=f->second;
                        else{Object o;o.kind=Kind::LangBarItemMgr;o.window_thread=current_thread;o.refs=0;block=create(std::move(o));s.item_mgrs[current_thread]=block;}
                    }else if(u32(2)==2){Object o;o.kind=Kind::Profiles;o.refs=0;block=create(std::move(o));}
                    else fail(e_invalidarg);
                    hold(block);const auto error=code_of([&]{give(block,arg(3),arg(4));});(void)co_await drop(block);if(error)fail(error);
                }else if(name=="GetThreadLangBarItemMgr"){
                    out(arg(2));need(arg(3)!=0,e_invalidarg);need(this_thread(u32(1)),e_fail);
                    if(const auto f=s.item_mgrs.find(current_thread);f!=s.item_mgrs.end() && find(f->second,Kind::LangBarItemMgr))give_slot(f->second,0,arg(2));
                    else{Object o;o.kind=Kind::LangBarItemMgr;o.window_thread=current_thread;s.item_mgrs[current_thread]=hand_out(std::move(o),0,arg(2));}
                    store32(arg(3),current_id);
                }else if(name=="GetInputProcessorProfiles"){
                    out(arg(2));need(arg(3)!=0,e_invalidarg);need(this_thread(u32(1)),e_fail);
                    Object o;o.kind=Kind::Profiles;hand_out(std::move(o),0,arg(2));store32(arg(3),current_id);
                }else if(name=="RestoreLastFocus"){
                    if(arg(1))store32(arg(1),0);result=s_false;
                }else if(name=="SetModalInput"){
                    // 模式輸入：沒有語言列視窗搶走輸入，記錄即可。
                    if(arg(1)){std::uint64_t sink=0;(void)co_await query(arg(1),guid(0x18a4e900,0xe0ae,0x11d2,{0xaf,0xdd,0x00,0x10,0x5a,0x27,0x99,0xb5}),sink);need(sink!=0,e_invalidarg);(void)co_await release(sink);}
                }else if(name=="ShowFloating"){
                    s.floating=u32(1);
                    std::vector<std::uint64_t> list;for(const auto& [c,p]:s.langbar_sinks)list.push_back(p.first);
                    (void)co_await notify(list,7,{u32(1)});
                }else{need(arg(1)!=0,e_invalidarg);store32(arg(1),s.floating);}
            }else if(kind==Kind::LangBarItemMgr){
                auto* o=&s.objects.at(self);
                // ITfLangBarItem::GetInfo(TF_LANGBARITEMINFO*)：clsidService、guidItem(+16)、dwStyle(+32)、ulSort(+36)、szDescription[32](+40)。
                const auto info_of=[&](std::uint64_t item,Guid& id)->Task{
                    if(const auto error=code_of([&]{ensure();m.fill(GuestAddress{slot(at_big)},0,104);}))co_return std::uint64_t{error};
                    const auto hr=co_await com(item,3,{slot(at_big)});
                    if(failed(hr))co_return hr;
                    m.read(GuestAddress{slot(at_big+16)},id);co_return std::uint64_t{0};
                };
                if(name=="EnumItems"){
                    out(arg(1));std::vector<std::uint64_t> list;for(const auto& [g,p]:o->items)list.push_back(p);
                    const auto hr=co_await make_enum(iid_enum_langbar_items,list,arg(1));if(hr)fail(static_cast<std::uint32_t>(hr));
                }else if(name=="GetItem"){
                    out(arg(2));const auto g=read_guid(arg(1));
                    const auto f=std::find_if(o->items.begin(),o->items.end(),[&](const auto& item){return item.first==g;});
                    need(f!=o->items.end(),e_invalidarg);const auto item=f->second;(void)co_await add_ref(item);put_pointer(arg(2),item);
                }else if(name=="AddItem"){
                    need(arg(1)!=0,e_invalidarg);Guid id{};const auto hr=co_await info_of(arg(1),id);if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    o=find(self,Kind::LangBarItemMgr);need(o!=nullptr,e_unexpected);
                    for(const auto& item:o->items)need(item.first!=id,tf_e_already_exists);
                    (void)co_await add_ref(arg(1));
                    if(auto* x=find(self,Kind::LangBarItemMgr))x->items.emplace_back(id,arg(1));else (void)co_await release(arg(1));
                }else if(name=="RemoveItem"){
                    need(arg(1)!=0,e_invalidarg);
                    const auto f=std::find_if(o->items.begin(),o->items.end(),[&](const auto& item){return item.second==arg(1);});
                    need(f!=o->items.end(),e_invalidarg);const auto item=f->second;const auto id=f->first;o->items.erase(f);
                    std::vector<std::uint64_t> sinks;
                    std::erase_if(o->sinks,[&](const Sink& sink){if(sink.iid==id){sinks.push_back(sink.unknown);return true;}return false;});
                    (void)co_await release_all(sinks);(void)co_await release(item);
                }else if(name=="AdviseItemSink" || name=="AdviseItemsSink"){
                    const bool many=name=="AdviseItemsSink";
                    const auto count=many?u32(1):1U;need(count<=256,e_invalidarg);
                    const auto sinks_at=many?arg(2):arg(1),guids_at=many?arg(3):arg(3),cookies_at=many?arg(4):arg(2);
                    need(sinks_at!=0 && guids_at!=0 && cookies_at!=0,e_invalidarg);
                    for(std::uint32_t i=0;i<count;++i){
                        const auto g=read_guid(guids_at+std::uint64_t{i}*16);
                        const auto source=many?get_pointer(sinks_at+std::uint64_t{i}*unit):sinks_at;
                        auto* x=find(self,Kind::LangBarItemMgr);need(x!=nullptr,e_unexpected);
                        need(std::any_of(x->items.begin(),x->items.end(),[&](const auto& item){return item.first==g;}),e_invalidarg);
                        std::uint64_t sink=0;(void)co_await query(source,guid(0x57dbe1a0,0xde25,0x11d2,{0xaf,0xdd,0x00,0x10,0x5a,0x27,0x99,0xb5}),sink);
                        need(sink!=0,e_invalidarg);
                        const auto cookie=new_cookie();
                        x=find(self,Kind::LangBarItemMgr);if(!x){(void)co_await release(sink);fail(e_unexpected);}
                        x->sinks.push_back({cookie,g,sink});store32(cookies_at+std::uint64_t{i}*4,cookie);
                    }
                }else if(name=="UnadviseItemSink" || name=="UnadviseItemsSink"){
                    const bool many=name=="UnadviseItemsSink";const auto count=many?u32(1):1U;need(count<=256,e_invalidarg);
                    need(!many || arg(2)!=0,e_invalidarg);
                    for(std::uint32_t i=0;i<count;++i){
                        const auto cookie=many?static_cast<std::uint32_t>(m.load(GuestAddress{arg(2)+std::uint64_t{i}*4},32)):u32(1);
                        auto* x=find(self,Kind::LangBarItemMgr);need(x!=nullptr,e_unexpected);
                        const auto f=std::find_if(x->sinks.begin(),x->sinks.end(),[&](const Sink& sink){return sink.cookie==cookie;});
                        need(f!=x->sinks.end(),e_invalidarg);const auto sink=f->unknown;x->sinks.erase(f);(void)co_await release(sink);
                    }
                }else if(name=="GetItemFloatingRect"){
                    need(arg(3)!=0,e_invalidarg);m.fill(GuestAddress{arg(3)},0,16);result=e_fail; // 沒有語言列浮動視窗
                }else if(name=="GetItemsStatus"){
                    const auto count=u32(1);need(count<=256 && arg(2)!=0 && arg(3)!=0,e_invalidarg);
                    for(std::uint32_t i=0;i<count;++i){
                        const auto g=read_guid(arg(2)+std::uint64_t{i}*16);
                        auto* x=find(self,Kind::LangBarItemMgr);need(x!=nullptr,e_unexpected);
                        const auto f=std::find_if(x->items.begin(),x->items.end(),[&](const auto& item){return item.first==g;});
                        need(f!=x->items.end(),e_invalidarg);
                        const auto item=f->second;(void)co_await com(item,4,{arg(3)+std::uint64_t{i}*4}); // ITfLangBarItem::GetStatus
                    }
                }else if(name=="GetItemNum"){need(arg(1)!=0,e_invalidarg);store32(arg(1),static_cast<std::uint32_t>(o->items.size()));}
                else{ // GetItems(count, ppItem, pInfo, pdwStatus, pcFetched)
                    const auto count=u32(1);need(arg(2)!=0,e_invalidarg);
                    const auto list=o->items;std::uint32_t fetched=0;
                    for(std::uint32_t i=0;i<count && i<list.size();++i){
                        const auto item=list[i].second;(void)co_await add_ref(item);put_pointer(arg(2)+std::uint64_t{i}*unit,item);
                        if(arg(3))(void)co_await com(item,3,{arg(3)+std::uint64_t{i}*104});
                        if(arg(4))(void)co_await com(item,4,{arg(4)+std::uint64_t{i}*4});
                        ++fetched;
                    }
                    if(arg(5))store32(arg(5),fetched);
                    if(fetched<count)result=s_false;
                }
            }else if(kind==Kind::CategoryMgr){
                if(name=="RegisterCategory" || name=="UnregisterCategory"){
                    const Category c{read_guid(arg(1)),read_guid(arg(2)),read_guid(arg(3))};
                    const auto same=[&](const Category& x){return x.clsid==c.clsid && x.category==c.category && x.item==c.item;};
                    if(name=="RegisterCategory"){if(std::none_of(s.categories.begin(),s.categories.end(),same))s.categories.push_back(c);}
                    else{const auto before=s.categories.size();std::erase_if(s.categories,same);need(s.categories.size()!=before,e_fail);}
                }else if(name=="EnumCategoriesInItem" || name=="EnumItemsInCategory"){
                    out(arg(2));const auto g=read_guid(arg(1));const bool items=name=="EnumItemsInCategory";
                    std::vector<std::vector<std::uint8_t>> records;std::set<Guid> seen;
                    for(const auto& c:s.categories)if((items?c.category:c.item)==g){const auto v=items?c.item:c.category;if(seen.insert(v).second)records.push_back(guid_record(v));}
                    make_record_enum(iid_enum_guid,16,std::move(records),arg(2));
                }else if(name=="FindClosestCategory"){
                    need(arg(2)!=0,e_invalidarg);const auto g=read_guid(arg(1));write_guid(arg(2),Guid{});
                    need(arg(3)!=0 || u32(4)==0,e_invalidarg);
                    std::vector<Guid> wanted;
                    for(std::uint32_t i=0;i<u32(4) && i<1024;++i){const auto p=get_pointer(arg(3)+std::uint64_t{i}*unit);need(p!=0,e_invalidarg);wanted.push_back(read_guid(p));}
                    for(const auto& c:s.categories)if(c.item==g && (wanted.empty() || std::find(wanted.begin(),wanted.end(),c.category)!=wanted.end())){write_guid(arg(2),c.category);break;}
                }else if(name=="RegisterGUIDDescription"){
                    need(arg(3)!=0 || u32(4)==0,e_invalidarg);
                    s.descriptions[{read_guid(arg(1)),read_guid(arg(2))}]=u32(4)?read_utf16(m,GuestAddress{arg(3)},std::min<std::uint32_t>(u32(4),4096)):std::u16string{};
                }else if(name=="UnregisterGUIDDescription"){need(s.descriptions.erase({read_guid(arg(1)),read_guid(arg(2))})>0,e_fail);}
                else if(name=="GetGUIDDescription"){
                    need(arg(2)!=0,e_invalidarg);put_pointer(arg(2),0);const auto g=read_guid(arg(1));
                    std::optional<std::u16string> text;for(const auto& [k2,v]:s.descriptions)if(k2.second==g){text=v;break;}
                    need(text.has_value(),e_fail);
                    const auto value=co_await bstr(*text);need(value!=0,e_outofmemory);put_pointer(arg(2),value);
                }else if(name=="RegisterGUIDDWORD"){s.dwords[{read_guid(arg(1)),read_guid(arg(2))}]=u32(3);}
                else if(name=="UnregisterGUIDDWORD"){need(s.dwords.erase({read_guid(arg(1)),read_guid(arg(2))})>0,e_fail);}
                else if(name=="GetGUIDDWORD"){
                    need(arg(2)!=0,e_invalidarg);store32(arg(2),0);const auto g=read_guid(arg(1));
                    bool found=false;for(const auto& [k2,v]:s.dwords)if(k2.second==g){store32(arg(2),v);found=true;break;}
                    need(found,e_fail);
                }else if(name=="RegisterGUID"){
                    need(arg(2)!=0,e_invalidarg);const auto g=read_guid(arg(1));
                    auto f=std::find(s.atoms.begin(),s.atoms.end(),g);
                    if(f==s.atoms.end()){need(s.atoms.size()<65535,e_outofmemory);s.atoms.push_back(g);f=s.atoms.end()-1;}
                    store32(arg(2),static_cast<std::uint32_t>(f-s.atoms.begin())+1U);
                }else if(name=="GetGUID"){
                    need(arg(2)!=0,e_invalidarg);const auto atom=u32(1);
                    if(atom && atom<=s.atoms.size())write_guid(arg(2),s.atoms[atom-1]);else{write_guid(arg(2),Guid{});fail(e_invalidarg);}
                }else{ // IsEqualTfGuidAtom
                    need(arg(3)!=0,e_invalidarg);const auto atom=u32(1);const auto g=read_guid(arg(2));
                    need(atom && atom<=s.atoms.size(),e_invalidarg);store32(arg(3),s.atoms[atom-1]==g?1U:0U);
                }
            }else if(kind==Kind::DisplayAttributeMgr){
                // 顯示屬性提供者：GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER 類別的項目（ITfDisplayAttributeProvider）。
                std::vector<Guid> providers;for(const auto& c:s.categories)if(c.category==category_display_attribute_provider)providers.push_back(c.item);
                const auto open_provider=[&](const Guid& clsid,std::uint64_t& provider)->Task{
                    provider=0;
                    if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},clsid);m.write(GuestAddress{slot(at_big)},iid_display_attribute_provider);put_pointer(slot(at_out),0);}))co_return std::uint64_t{error};
                    const auto hr=co_await api("ole32.dll","CoCreateInstance",{slot(at_guid),0,1,slot(at_big),slot(at_out)});
                    if(!failed(hr))provider=get_pointer(slot(at_out));
                    co_return hr&0xffffffffULL;
                };
                if(name=="OnUpdateInfo"){
                    // 通知執行緒管理員的 UI 元素接收器之外，TSF 會要求內容重新整理顯示屬性：這裡通知各內容的版面接收器。
                    result=0;
                }else if(name=="EnumDisplayAttributeInfo"){
                    out(arg(1));std::vector<std::uint64_t> infos;
                    for(const auto& clsid:providers){
                        std::uint64_t provider=0;if(failed(co_await open_provider(clsid,provider)) || !provider)continue;
                        if(const auto error=code_of([&]{ensure();put_pointer(slot(at_out),0);})){(void)co_await release(provider);fail(error);}
                        if(!failed(co_await com(provider,3,{slot(at_out)}))){
                            const auto enumerator=get_pointer(slot(at_out));
                            for(int guard_count=0;guard_count<4096;++guard_count){
                                if(code_of([&]{put_pointer(slot(at_out),0);store32(slot(at_u32),0);}))break;
                                const auto hr=co_await com(enumerator,4,{1,slot(at_out),slot(at_u32)});
                                const auto info=get_pointer(slot(at_out));
                                if(hr!=0 || !info){if(info)(void)co_await release(info);break;}
                                infos.push_back(info);
                            }
                            (void)co_await release(enumerator);
                        }
                        (void)co_await release(provider);
                    }
                    const auto hr=co_await make_enum(iid_enum_display_attributes,infos,arg(1));
                    (void)co_await release_all(infos);
                    if(hr)fail(static_cast<std::uint32_t>(hr));
                }else{ // GetDisplayAttributeInfo(guid, &info, &clsidOwner)
                    out(arg(2));const auto g=read_guid(arg(1));
                    if(arg(3))write_guid(arg(3),Guid{});
                    bool found=false;
                    for(const auto& clsid:providers){
                        std::uint64_t provider=0;if(failed(co_await open_provider(clsid,provider)) || !provider)continue;
                        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},g);put_pointer(slot(at_out),0);})){(void)co_await release(provider);fail(error);}
                        const auto hr=co_await com(provider,4,{slot(at_guid),slot(at_out)});
                        const auto info=get_pointer(slot(at_out));
                        (void)co_await release(provider);
                        if(!failed(hr) && info){put_pointer(arg(2),info);if(arg(3))write_guid(arg(3),clsid);found=true;break;}
                        if(info)(void)co_await release(info);
                    }
                    need(found,e_invalidarg);
                }
            }else if(kind==Kind::Enum){
                auto& e=s.objects.at(self).enumeration;
                const auto total=e.interfaces?e.pointers.size():e.records.size();
                if(name=="Clone"){
                    out(arg(1));
                    if(e.interfaces){
                        auto pointers=e.pointers;const auto position=e.position;const auto iid=e.iid;
                        const auto hr=co_await make_enum(iid,pointers,arg(1));if(hr)fail(static_cast<std::uint32_t>(hr));
                        if(auto* c=find(owner_of(get_pointer(arg(1)),Kind::Enum),Kind::Enum))c->enumeration.position=position;
                    }else{
                        // VARIANT 紀錄要深複製，避免兩個列舉共用同一份值。
                        auto copy=e;copy.variants.clear();
                        const auto sources=e.variants;
                        std::vector<std::uint64_t> made;
                        for(const auto v:sources){
                            const auto p=variant_alloc();made.push_back(p);
                            const auto hr=co_await variant_copy(p,v);
                            if(failed(hr)){for(const auto x:made)(void)co_await variant_free(x);fail(static_cast<std::uint32_t>(hr));}
                        }
                        copy.variants=made;
                        const auto slot_index=enum_slot(copy.iid);
                        Object o;o.kind=Kind::Enum;o.enumeration=std::move(copy);
                        if(const auto error=code_of([&]{hand_out(std::move(o),slot_index,arg(1));})){for(const auto x:made)(void)co_await variant_free(x);fail(error);}
                    }
                }else if(name=="Next"){
                    const auto count=u32(1);need(arg(2)!=0,e_invalidarg);need(count<=1 || arg(3)!=0,e_invalidarg);
                    std::uint32_t fetched=0;
                    std::vector<std::uint64_t> handed;std::vector<std::pair<std::uint64_t,std::uint64_t>> values;
                    while(fetched<count && e.position<total){
                        if(e.interfaces){const auto p=e.pointers[e.position];handed.push_back(p);put_pointer(arg(2)+std::uint64_t{fetched}*unit,p);}
                        else{
                            const auto at=arg(2)+std::uint64_t{fetched}*e.element;
                            m.write(GuestAddress{at},e.records[e.position]);
                            if(e.position<e.variants.size())values.emplace_back(at+e.variant_offset,e.variants[e.position]);
                        }
                        ++e.position;++fetched;
                    }
                    if(arg(3))store32(arg(3),fetched);
                    for(const auto p:handed)(void)co_await add_ref(p);
                    for(const auto& [to,from]:values)(void)co_await variant_copy(to,from);
                    result=fetched==count?0U:s_false;
                }else if(name=="Reset")e.position=0;
                else{const auto skip=u32(1);const auto left=total-e.position;e.position+=std::min<std::size_t>(skip,left);result=skip<=left?0U:s_false;}
            }else if(kind==Kind::Factory){
                if(name=="CreateInstance"){
                    out(arg(3));need(arg(1)==0,class_e_noaggregation);
                    const auto block=acquire(s.objects.at(self).clsid);
                    const auto error=code_of([&]{give(block,arg(2),arg(3));});(void)co_await drop(block);if(error)fail(error);
                }
            }else{
#include "msctf_context.inc"
            }
        }
    }
    catch(const Failure& f){result=f.code;}
    catch(const MemoryFault&){result=e_pointer;}
    catch(const std::bad_alloc&){result=e_outofmemory;}
    catch(const std::exception&){result=e_fail;}
    call.return_to(gs,result);
    co_return std::nullopt;
    });
}
}
