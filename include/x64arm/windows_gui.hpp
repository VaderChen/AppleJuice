#pragma once
#include "x64arm/kmt_allocation_placement.hpp"
#include "x64arm/windows_popup_position.hpp"
#include "x64arm/kmt_command_context.hpp"
#include "x64arm/windows_printing.hpp"
#include "x64arm/windows_gui_drag.hpp"
#include "x64arm/windows_ole_drag.hpp"
#include "x64arm/guest_callback.hpp"
#include "x64arm/gui_icon.hpp"
#include "x64arm/desktop_notifications.hpp"
#include "x64arm/native_shell.hpp"
#include "x64arm/native_winhelp.hpp"
#include <cstdint>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include "x64arm/windows_region.hpp"
#include "x64arm/native_font_data.hpp"
#include "x64arm/windows_fonts.hpp"
#include "x64arm/windows_keyboard.hpp"

namespace x64arm {
class SharedEvent;
class RasterSurface;
struct RetainedFileMapping;
struct KmtResidentPages;
struct GpuVaAllocation;
inline constexpr std::uint64_t gui_message_parent=UINT64_MAX-2;

// 鍵集合每次改變都取得全域唯一版本；只改值不換版本。相同版本代表相同鍵集合，
// 供 GDI 資源計數快取判斷 DC 表是否變動。未包裝的變更介面刻意刪除，避免繞過版本。
template<class Key,class Value> class KeyVersionedMap : public std::map<Key,Value> {
    using Base=std::map<Key,Value>;
    static std::uint64_t next_version() noexcept {static std::atomic<std::uint64_t> counter{1};return counter.fetch_add(1,std::memory_order_relaxed);}
    std::uint64_t version_{next_version()};
public:
    KeyVersionedMap()=default;
    KeyVersionedMap(const KeyVersionedMap&)=default;
    KeyVersionedMap& operator=(const KeyVersionedMap&)=default;
    KeyVersionedMap(KeyVersionedMap&& other) noexcept:Base(std::move(other)),version_(other.version_){other.version_=next_version();}
    KeyVersionedMap& operator=(KeyVersionedMap&& other) noexcept {Base::operator=(std::move(other));version_=other.version_;other.version_=next_version();return *this;}
    std::uint64_t key_version() const noexcept {return version_;}
    Value& operator[](const Key& key){auto [at,inserted]=Base::try_emplace(key);if(inserted)version_=next_version();return at->second;}
    template<class... Args> std::pair<typename Base::iterator,bool> emplace(Args&&... args){auto result=Base::emplace(std::forward<Args>(args)...);if(result.second)version_=next_version();return result;}
    template<class... Args> std::pair<typename Base::iterator,bool> try_emplace(const Key& key,Args&&... args){auto result=Base::try_emplace(key,std::forward<Args>(args)...);if(result.second)version_=next_version();return result;}
    typename Base::size_type erase(const Key& key){const auto count=Base::erase(key);if(count)version_=next_version();return count;}
    typename Base::iterator erase(typename Base::iterator at){version_=next_version();return Base::erase(at);}
    typename Base::iterator erase(typename Base::const_iterator at){version_=next_version();return Base::erase(at);}
    void clear() noexcept {if(!Base::empty())version_=next_version();Base::clear();}
    template<class... Args> void insert(Args&&...)=delete;
    template<class... Args> void insert_or_assign(Args&&...)=delete;
    template<class... Args> void emplace_hint(Args&&...)=delete;
    template<class... Args> void extract(Args&&...)=delete;
    template<class... Args> void merge(Args&&...)=delete;
    void swap(KeyVersionedMap&)=delete;
};

class RasterSurface;
class SharedJob;
struct ConsoleBuffer;
struct GuiImeCandidateList {
    std::vector<std::u16string> text;
    std::uint32_t style{},selection{},page_start{},page_size{};
    bool operator==(const GuiImeCandidateList&) const=default;
};
struct GuiImeData {
    std::u16string text{},reading{},result{},result_reading{},original{};
    std::vector<std::uint8_t> attributes{},reading_attributes{};
    std::vector<std::uint32_t> clauses{},reading_clauses{},result_clauses{},result_reading_clauses{};
    std::vector<GuiImeCandidateList> candidate_lists;
    std::uint32_t cursor{},delta{};bool composing{},has_result{},native_edit{};
    bool operator==(const GuiImeData&) const=default;
};
struct GuiMessage {
    std::uint64_t window{}, wparam{}, lparam{};
    std::uint32_t message{};
    std::u16string text{};
    std::uint32_t modifiers{};
    std::vector<std::uint32_t> indices{};
    std::uint64_t thread{};
    std::array<std::int32_t,2> point{};bool has_point{};
    // 只供宿主佇列排序：posted、native input、generated paint、timer。
    std::uint8_t queue_priority{};bool queue_seen{};
    std::uint32_t queued_time{};std::array<std::int32_t,2> queued_cursor{};
    bool injected{};std::optional<std::uint64_t> input_extra{};
    std::optional<std::array<std::uint8_t,256>> keyboard_snapshot{};
    std::optional<GuiImeData> ime{};std::uint64_t ime_context{};
    std::uint64_t pointer_packet{};
    std::optional<desktop::Event> status_icon{};
    bool screen_point{}; // 原生／注入輸入保留事件當時的完整螢幕座標。
    std::uint64_t input_order{}; // 命中／啟用回呼完成後，仍保留輸入到達的先後。
    bool mouse_no_coalesce{}; // MOUSEEVENTF_MOVE_NOCOALESCE：此筆移動不可被後續座標取代。
    std::optional<std::uint32_t> mouse_time{}; // 原生事件發生時間；雙擊不能以批次取出時間判斷。
    // INPUT_MESSAGE_SOURCE（裝置 IMDT_*、來源 IMO_*）；0 時由佇列類別推得，原生鍵盤／滑鼠為硬體。
    std::uint8_t source_device{},source_origin{};
    std::uint64_t ansi_lparam{}; // 已封送的文字訊息可提供 ANSI 取得介面專用位址。
    // 視窗掛勾對輸入訊息的處理階段：0 尚未處理、1 等待低階掛勾（hook_value 為入列時間）、2 掛勾執行中（hook_value 為等待續行的模態視窗）、
    // 3 已通過 WH_KEYBOARD／WH_MOUSE。階段 1 與 2 的訊息還不能取出。
    std::uint8_t hook_stage{};bool hook_wait{};std::uint64_t hook_value{};
    bool operator==(const GuiMessage&) const = default;
};
inline std::uint32_t gui_queue_category(const GuiMessage& message){
    if(message.pointer_packet)return 0x1000;
    if(message.queue_priority==1 && (message.message==0xff || message.message==0xfe))return 0x400;
    if(message.message==0x312 && message.keyboard_snapshot)return 0x80;
    if(message.queue_priority==2)return 0x20;
    if(message.queue_priority==3)return 0x10;
    if(message.queue_priority==1){if(message.message>=0x100 && message.message<=0x109)return 1;if(message.message==0x200)return 2;if(message.message>=0x201 && message.message<=0x20e)return 4;}
    return 0x108; // 明確 PostMessage 包含 QS_POSTMESSAGE 與 QS_ALLPOSTMESSAGE。
}
struct GuiFont {
    std::u16string face{};std::int32_t height{-13},width{},weight{400};
    std::uint8_t pitch_family{},charset{};bool italic{},underline{},strikeout{};
    std::shared_ptr<const void> native; // 已實現的私有字型；不依賴宿主名稱註冊。
    bool operator==(const GuiFont&) const = default;
};
struct NativeTextRun {
    GuiFont font;std::u16string text;std::int32_t x{},top{};unsigned glyphs{};
    bool operator==(const NativeTextRun&) const=default;
};
struct NativeTextShape {
    std::vector<NativeTextRun> runs;std::vector<std::int32_t> leading,trailing;
    std::vector<std::uint8_t> attributes;std::int32_t width{},height{},ascent{};bool missing{};
    bool operator==(const NativeTextShape&) const=default;
};
struct GuiScriptAnalysis {
    NativeTextShape shape;std::uint64_t dc{};std::uint32_t flags{};
    bool operator==(const GuiScriptAnalysis&) const=default;
};
struct GuiFontMetrics {
    std::int32_t height{16},ascent{13},descent{3},external_leading{},average_width{7},maximum_width{7};bool fixed_pitch{};
    bool operator==(const GuiFontMetrics&) const = default;
};
using GuiTransform=std::array<double,6>;
inline constexpr GuiTransform gui_identity{1,0,0,1,0,0};
struct GuiDraw {
    GuiTransform transform{gui_identity};bool device_coordinates{},drag_insert_overlay{};
    enum class Kind { Fill, Text, Line, Rectangle, Icon, Ellipse } kind{};
    std::int32_t x{}, y{}, right{}, bottom{};
    std::uint32_t color{};
    std::int32_t pen_width{1},hatch{-1};
    std::uint32_t rop2{13};
    bool filled{};std::uint32_t fill_color{},pattern_background{0xffffff};bool pattern_opaque{};
    std::uint64_t pattern_brush{};std::array<std::int32_t,2> brush_origin{};std::uint32_t pattern_color{};bool pattern_monochrome{};
    std::u16string text;
    std::uint32_t cell_width{};
    bool clipped{};std::array<std::int32_t,4> clip{};
    std::vector<std::array<std::int32_t,4>> excluded{};
    std::vector<std::int32_t> advances{},advances_y{};
    bool glyph_indices{},rtl_reading{};
    std::vector<std::uint8_t> image{};std::uint32_t system_icon{};
    GuiFont font{};
    bool operator==(const GuiDraw&) const = default;
};
struct GuiClass {
    std::uint64_t procedure{}, instance{}, background{};
    std::uint16_t atom{};
    std::uint32_t extra_size{};
    std::uint64_t cursor{},icon{},small_icon{};std::uint32_t style{};
    std::u16string menu_name{};std::uint16_t menu_ordinal{};
    bool unicode{true};
    std::uint32_t class_extra_size{};
    std::vector<std::uint8_t> extra{};
    std::array<std::uint64_t,2> name_buffers{},menu_buffers{};
    std::vector<std::uint64_t> retired_buffers{};
    bool operator==(const GuiClass&) const = default;
};
struct GuiItem {
    std::uint64_t handle{}, parent{}, data{};
    std::u16string text{};
    std::uint32_t state{};
    std::vector<std::u16string> subitems{};
    std::set<std::uint32_t> callback_subitems{}, resolved_subitems{};
    std::int32_t image{-2};
    std::uint8_t listbox_height{}; // 可變列高的清單項目，零表示使用控制項的列高。
    std::set<std::uint32_t> stored_subitems{};
    std::int32_t selected_image{-2},overlay{},indent{};
    // TreeView 的 callback 原值與本次顯示資料分開，未設 DI_SETITEM 時仍須再查詢。
    std::int32_t tree_children{};
    std::array<std::int32_t,3> tree_display{-2,-2,0};
    std::uint64_t revision{};
    bool operator==(const GuiItem&) const = default;
};
inline bool gui_list_text_callback(const GuiItem& item,std::uint32_t subitem){return !item.stored_subitems.contains(subitem) || item.callback_subitems.contains(subitem) || item.callback_subitems.contains(UINT32_MAX);}
struct GuiHeaderFilter {
    std::uint32_t type{0x8000U};
    std::u16string text;
    std::int32_t number{};
    std::array<std::uint16_t,8> date{};
    bool operator==(const GuiHeaderFilter&) const = default;
};
struct GuiListColumn {
    std::u16string text{};
    std::int32_t width{120},format{},subitem{};
    // Header 與 ListView 共用欄位契約；索引與顯示順序分開，重入以身分／版本核對。
    std::uint64_t identity{},revision{},data{},bitmap{};
    std::int32_t image{-1},order{-1};std::uint32_t state{};
    bool text_callback{},image_callback{};
    GuiHeaderFilter filter;
    std::u16string filter_display;
    bool operator==(const GuiListColumn&) const = default;
};
struct GuiHeaderControl {
    std::vector<std::array<std::int32_t,4>> rectangles;
    std::array<std::int32_t,4> overflow_rectangle{};
    std::int32_t overflow_item{-1};bool overflow_pressed{};
    std::vector<GuiIcon> bitmap_images;
    std::array<std::uint64_t,2> image_lists{};
    std::uint64_t inherited_font{};
    std::int32_t focus{-1},hot_divider{-1},bitmap_margin{6};
    std::uint64_t pressed{};std::int32_t origin{},original_width{},tracking_width{},drag_order{-1};
    bool tracking{},dragging{};
    std::uint64_t filter_editor{},filter_item{},filter_generation{},filter_deadline{};
    std::uint32_t filter_timeout{1000};
    GuiHeaderFilter filter_original;
    bool filter_editing{};
    bool operator==(const GuiHeaderControl&) const = default;
};
struct GuiImageList {
    std::int32_t width{},height{};
    std::uint32_t flags{};
    std::uint16_t capacity{1},initial_capacity{1};
    std::vector<GuiIcon> images{};
    std::uint32_t background{0xffffffffU};
    std::uint16_t growth_v5{4},growth_v6{4};
    // ImageList_GetImageInfo 回傳的內部影像／遮罩條帶點陣圖；每次查詢依目前影像重建。
    std::uint64_t image_bitmap{},mask_bitmap{};
    // ImageList_SetOverlayImage：覆蓋遮罩 1～15 對應的影像索引（-1 未設定）。
    std::array<std::int32_t,15> overlays{-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
    // 索引色清單保留實際色表與影像索引。GuiIcon 的像素是繪圖所用的投影。
    std::vector<std::uint32_t> palette{};
    std::vector<std::vector<std::uint8_t>> color_indices{};
    bool palette_set{};
    struct ItemState {
        std::uint32_t original_width{},original_height{};
        bool standby{},accessed{};
        bool operator==(const ItemState&) const = default;
    };
    std::map<std::size_t,ItemState> item_states{};
    bool track_access{};
    static constexpr std::uint32_t max_serialized_slots=65535;
    static std::uint16_t slot_count(std::size_t requested) noexcept {
        return static_cast<std::uint16_t>(std::min<std::size_t>(requested,max_serialized_slots));
    }
    void initialize_capacity(std::uint32_t initial,std::int32_t grow) noexcept {
        capacity=initial_capacity=slot_count(static_cast<std::size_t>(initial)+1);
        const auto requested=static_cast<std::uint32_t>(std::clamp(grow,1,65530));
        growth_v5=static_cast<std::uint16_t>((requested+3U)&~3U);
        growth_v6=static_cast<std::uint16_t>((requested+5U)&~3U);
    }
    void account_for_append(std::size_t added) noexcept {
        if(images.size()<capacity)return;
        const auto expanded=capacity+std::max<std::size_t>(added,growth_v5)+1;
        capacity=slot_count(std::max(expanded,images.size()+1));
    }
    void erase_image(std::size_t index) {
        using Offset=std::vector<GuiIcon>::difference_type;
        images.erase(images.begin()+static_cast<Offset>(index));
        if(index<color_indices.size())color_indices.erase(color_indices.begin()+static_cast<Offset>(index));
        item_states.erase(index);
        for(auto next=item_states.upper_bound(index);next!=item_states.end();){
            auto item=item_states.extract(next++);
            --item.key();
            item_states.insert(std::move(item));
        }
        for(auto& overlay:overlays){
            if(overlay==static_cast<std::int32_t>(index))overlay=-1;
            else if(overlay>static_cast<std::int32_t>(index))--overlay;
        }
    }
    bool has_image(std::size_t index) const {
        return index<images.size() && images[index].width && images[index].height;
    }
    bool image_is_standby(std::size_t index) const {
        const auto found=item_states.find(index);
        return found!=item_states.end() && found->second.standby;
    }
    void touch_image(std::size_t index) {
        if(track_access || image_is_standby(index)){
            auto& item=item_states[index];
            item.standby=false;
            item.accessed=true;
        }
    }
    bool prepare_image_draw(std::size_t index,std::uint32_t style) {
        const auto slot=(style>>8)&15U;
        const auto overlay=slot?overlays[slot-1]:-1;
        const auto overlay_index=static_cast<std::size_t>(overlay);
        if(!has_image(index))return false;
        if((style&0x8000U) && (image_is_standby(index) ||
           (overlay>=0 && (!has_image(overlay_index) || image_is_standby(overlay_index)))))return false;
        touch_image(index);
        if(has_image(overlay_index))touch_image(overlay_index);
        return true;
    }
    void copy_item_state(std::size_t target,const GuiImageList& source,std::size_t index) {
        if(const auto found=source.item_states.find(index);found!=source.item_states.end())
            item_states.insert_or_assign(target,found->second);
        else item_states.erase(target);
    }
    bool operator==(const GuiImageList&) const = default;
};
// comctl32 MRU 清單（CreateMRUListW）：值名從 a 到 }，共 29 個資料格，order 是由新到舊的格位字母（即登錄值 MRUList）。
struct GuiMruList {
    std::uint64_t key{},compare{};std::uint32_t max{},flags{};
    std::array<std::vector<std::uint8_t>,29> slots{};std::u16string order{};bool dirty{},ansi_compare{};std::uint32_t changed_slots{};
    bool operator==(const GuiMruList&) const = default;
};
// ImageList 拖曳（ImageList_BeginDrag～EndDrag）：拖曳影像清單、熱點、目前位置；顯示時保存被覆蓋的畫面以便隱藏或移動時還原。
struct GuiImageDrag {
    std::uint64_t list{},lock{},saved_dc{},saved_bitmap{},saved_previous{};
    std::int32_t hotspot_x{},hotspot_y{},x{},y{},saved_x{},saved_y{};std::uint32_t saved_width{},saved_height{};
    std::int32_t client_x{},client_y{}; // 鎖定視窗工作區原點相對於視窗左上角的位移（DragEnter 時取得）。
    bool entered{},shown{},saved{},shell_update_lock{};
    std::uint32_t shell_thread{}; // 建立 Shell 拖曳影像的 Windows 執行緒 ID。
    bool operator==(const GuiImageDrag&) const = default;
};
struct GuiToolbarButton {
    std::int32_t image{-2},command{};
    std::uint8_t state{4},style{};
    std::uint64_t data{};
    std::u16string text{};
    std::uint64_t string_value{UINT64_MAX};
    std::uint32_t width{};
    std::array<std::int32_t,4> rectangle{};
    bool operator==(const GuiToolbarButton&) const = default;
};
struct GuiStatusPart {
    std::u16string text{};
    std::int32_t edge{-1};std::uint32_t flags{};
    std::uint64_t identity{},data{},icon_handle{};
    GuiIcon icon{};std::u16string tooltip{};
    bool operator==(const GuiStatusPart&) const = default;
};
struct GuiRebarBand {
    std::uint64_t child{},data{},bitmap{};
    std::uint32_t style{},id{},width{},layout_width{},min_width{},min_height{},height{},max_height{},integral{},ideal{},header{},foreground{},background{};
    std::int32_t image{-1},x{},y{};std::u16string text{};
    bool operator==(const GuiRebarBand&) const = default;
};
struct GuiAtom {
    std::u16string name;
    std::uint32_t references{};
    bool operator==(const GuiAtom&) const = default;
};
// 字串 atom 在指定表格中查找或加入（加入時增加參考計數；名稱不分大小寫）。找不到且不加入回 0；表格滿或計數溢位時 error＝8。
// 本機／全域 atom（kernel32、user32）與 ntdll 的 Rtl*AtomTable 共用。
std::uint16_t gui_atom_table_add(std::map<std::uint16_t,GuiAtom>& atoms,std::map<std::u16string,std::uint16_t>& names,std::u16string text,bool add,std::uint32_t& error);
struct GuiProperty {
    std::uint64_t value{};
    bool owns_atom{};
    bool string_name{};
    std::shared_ptr<SharedJob> atom_job;
    bool operator==(const GuiProperty&) const = default;
};
struct GuiPropertyPage {
    std::uint64_t descriptor{},instance{},resource{},procedure{},window{},handle{},callback{},ref_parent{};
    std::uint32_t flags{},width{},height{},phase{};std::u16string title{},header_title{},header_subtitle{};bool dirty{},wide{true},used{},sheet_owned{};
    bool operator==(const GuiPropertyPage&)const=default;
};
// PropertySheet 的執行狀態：pages 依分頁順序，selected 為作用中頁（無作用頁時為 SIZE_MAX）。
// phase 是等待中的回呼種類、action 是進行中的流程；flags 保留 PROPSHEETHEADER 的 dwFlags。
struct GuiPropertySheet {
    std::vector<GuiPropertyPage> pages{};
    std::vector<std::uint64_t> scratch{};
    std::u16string title{};
    std::uint64_t notification{},callback{},instance{},owner{},icon{},tab{},result{},templ{},removed{},query_wparam{},query_lparam{};
    std::size_t selected{SIZE_MAX},target{},index{},steps{},start{};
    std::uint32_t phase{},action{},flags{},style{},ex_style{},restart{},width{},height{},wizard_buttons{3};
    std::int32_t direction{};
    bool wide{true},saved{},closed{},close_button{},premature{};
    bool operator==(const GuiPropertySheet&)const=default;
};
struct GuiDialogLayout {std::uint32_t width{},height{},base_x{8},base_y{16};std::u16string title;std::optional<GuiFont> font;};
// CredUIPromptForWindowsCredentials：對話框結束時寫回打包緩衝區、大小與「記住」狀態。
struct GuiCredentialPrompt {
    std::uint64_t output{},output_size{},save{};std::uint32_t flags{};
    std::optional<std::uint32_t> result;
    // 舊版 API 寫回呼叫者的 A／W 字串；新版 API 仍輸出 CoTaskMem 認證封裝。
    bool legacy{},wide{true},initial_save{};
    std::uint64_t user_output{},password_output{};
    std::uint32_t user_capacity{},password_capacity{};
    std::u16string target;
    std::string user_sid;
    bool operator==(const GuiCredentialPrompt&) const = default;
};
struct GuiCredentialConfirmation {
    std::string name,user_sid;
    std::vector<std::uint8_t> sealed;
    bool persist{};
    bool operator==(const GuiCredentialConfirmation&) const = default;
};
// CryptUIDlgCertMgr：清單項目對應的 DER；「檢視」時在同一對話框顯示詳細內容。
struct GuiCertificateManager {
    std::vector<std::vector<std::uint8_t>> certificates;
    // CryptUIDlgSelectCertificateFromStore：select 時對話框回傳所選項目的索引＋1（取消為 0），CERT_CONTEXT 參照由呼叫端協程持有；
    // contexts 保留給相容用途，選取模式不使用；resolved 防止重複處理。
    std::vector<std::uint64_t> contexts;bool select{},resolved{};
    bool operator==(const GuiCertificateManager&) const = default;
};
struct GuiShellDelete {
    std::vector<std::string> paths;
    std::uint64_t aborted_address{};
    std::uint32_t flags{};
    std::optional<std::uint32_t> result;
    bool operator==(const GuiShellDelete&) const = default;
};
struct GuiStoredVariant {
    std::uint16_t type{};
    std::array<std::uint8_t,16> scalar{};
    std::vector<std::uint8_t> payload;
    bool operator==(const GuiStoredVariant&) const = default;
};
// GETPROPERTYSTOREFLAGS 的有效位元（GPS_DEFAULT～GPS_VOLATILEPROPERTIESONLY，新版 SDK 的 GPS_MASK_VALID）。
inline constexpr std::uint32_t gps_mask_valid=0x3fffU;
struct GuiPropertyStore {
    std::uint64_t window{};std::uint32_t references{1};
    // PSCreateMemoryPropertyStore 的獨立記憶體屬性集；視窗屬性集仍存於 GuiWindow。
    bool memory{};std::map<std::array<std::uint8_t,20>,GuiStoredVariant> properties;
    // SHGetPropertyStoreFromParsingName 的檔案屬性集：read_only 為唯讀；file 非空時為 GPS_READWRITE，Commit 依 dirty（位元 0～2：建立、存取、
    // 修改時間；位元 3：檔案屬性）寫回該檔案。
    bool read_only{};std::u16string file;std::uint8_t dirty{};
    bool operator==(const GuiPropertyStore&) const = default;
};
struct GuiShellItem {
    std::u16string path;
    std::uint32_t references{1};
    // IShellItem2::GetPropertyStore(GPS_TEMPORARY) 的暫時屬性集（gui_.shell_property_stores 的物件，項目持有一個參照）。
    std::uint64_t temporary_store{};
    bool operator==(const GuiShellItem&) const = default;
};
struct GuiShellItemArray {
    std::vector<std::u16string> paths;
    std::uint32_t references{1};
    bool operator==(const GuiShellItemArray&) const = default;
};
struct GuiShellItemEnumerator {
    std::vector<std::u16string> paths;
    std::size_t cursor{};
    std::uint32_t references{1};
    bool operator==(const GuiShellItemEnumerator&) const = default;
};
struct GuiShellItemOperation {
    bool binding{};
    std::uint64_t item{},scratch{},output{};
    std::uint32_t hint{};
    bool operator==(const GuiShellItemOperation&) const = default;
};
struct GuiMdiClient {
    std::uint64_t window_menu{},active{};
    std::uint32_t first_child{};
    std::vector<std::uint64_t> children{};
    std::u16string frame_title{};
    bool maximized{};
    std::array<std::int32_t,2> scroll{};
    bool operator==(const GuiMdiClient&) const = default;
};
struct GuiLinkItem {
    std::u16string id,url;
    std::uint32_t start{},length{},state{2};
    bool operator==(const GuiLinkItem&) const = default;
};
struct GuiLinkRun {
    std::uint32_t start{},length{};std::int32_t link{-1};
    std::array<std::int32_t,4> rectangle{};
    bool operator==(const GuiLinkRun&) const = default;
};
struct GuiLinkLayout {
    std::vector<GuiLinkRun> runs;
    std::uint32_t width{},height{};
    bool operator==(const GuiLinkLayout&) const = default;
};
inline constexpr std::size_t gui_control_notification_bytes=4352; // 含完整 NMLINK 的 WCHAR URL 陣列。
struct GuiTabItem {
    std::uint64_t identity{};
    std::u16string text;
    std::vector<std::uint8_t> data;
    std::int32_t image{-1};
    std::uint32_t state{};
    bool rtl{};
    bool operator==(const GuiTabItem&) const = default;
};
struct GuiTabControl {
    std::vector<GuiTabItem> items;
    std::vector<std::array<std::int32_t,4>> rectangles;
    std::array<std::int32_t,4> display{};
    std::uint64_t image_list{},tooltips{},revision{};
    std::uint32_t extra_bytes{UINT32_MAX},extended_style{},rows{};
    std::int32_t focus{-1},pressed{-1},minimum_width{-1},item_width{},item_height{},padding_x{6},padding_y{3};
    std::int64_t scroll{};
    bool focused{};
    bool operator==(const GuiTabControl&) const = default;
};
struct GuiTooltipTool {
    std::uint64_t identity{},owner{},id{},instance{},text_pointer{},data{};
    std::uint32_t flags{};
    std::array<std::int32_t,4> rectangle{};
    std::u16string text;
    bool callback{},wide{true};
    bool operator==(const GuiTooltipTool&) const = default;
};
struct GuiTooltip {
    std::vector<GuiTooltipTool> tools;
    std::vector<std::u16string> lines;
    std::u16string title;
    std::uint64_t current{},shown{},timer{},revision{},icon{};
    std::array<std::int32_t,2> point{};
    std::array<std::int32_t,4> margin{};
    std::array<std::uint32_t,4> delays{0,100,5000,500};
    std::int32_t maximum_width{-1};
    std::uint32_t background{0xe1ffff},color{},line_height{16},title_height{};
    bool active{true},tracking{},suppressed{},reshow{},rtl{};
    bool operator==(const GuiTooltip&) const = default;
};
using GuiSystemTime = std::array<std::uint16_t,8>;
struct GuiDateNotice {
    std::int32_t code{};std::uint32_t flags{};GuiSystemTime first{},last{};
    std::uint32_t old_view{},new_view{};
    std::uint64_t revision{};
    bool operator==(const GuiDateNotice&) const = default;
};
struct GuiDateCell {
    GuiSystemTime date{};std::array<std::int32_t,4> rect{};
    std::u16string text;std::int32_t action{};bool selected{},trailing{},today{},disabled{},bold{};
    GuiSystemTime end{};std::int32_t calendar{},row{-1},column{-1};
    char16_t format_symbol{};std::uint32_t format_length{};
    bool operator==(const GuiDateCell&) const = default;
};
struct GuiDateCallbackField {
    std::u16string format,text;std::array<std::int32_t,2> maximum{};
    bool operator==(const GuiDateCallbackField&) const = default;
};
struct GuiCalendarLocale {
    std::u16string short_date,long_date,time;
    std::array<std::u16string,12> months,short_months,genitive_months,short_genitive_months;
    std::array<std::u16string,7> weekdays,short_weekdays,narrow_weekdays;
    std::array<std::u16string,2> designators;
    std::uint32_t first_day{6},first_week{};
    bool operator==(const GuiCalendarLocale&) const = default;
};
struct GuiCalendar {
    GuiSystemTime value{},last{},today{},minimum{},maximum{},anchor{};
    std::uint32_t range_flags{},maximum_selection{7},month_delta{},first_day{6},month_style{};
    std::uint32_t view{},border{4};bool border_explicit{};
    std::uint32_t minimum_width{196},minimum_height{190},calendar_count{1},grid_columns{1};
    std::uint64_t month_window{},month_font{},picker_owner{},edit_window{},updown_window{};
    std::uint64_t picker_revision{},edit_generation{};
    std::int32_t display_year{},display_month{},field{3},pressed{-1};
    std::int32_t input_field{-1};std::uint32_t input_value{},input_digits{};GuiSystemTime input_previous{};
    bool picker{},none{},open{},open_request{},close_request{},dragging{},first_day_explicit{};
    bool editing{},edit_request{},commit_request{},cancel_request{};
    std::u16string format,short_format,long_format,time_format;
    std::shared_ptr<const GuiCalendarLocale> locale;
    std::u16string name_input;
    std::u16string callback_schema;std::vector<GuiDateCallbackField> callback_fields;
    std::uint64_t callback_revision{};std::uint32_t callback_depth{},callback_key{};
    bool callback_query_dirty{},callback_text_dirty{};
    std::array<std::uint32_t,6> colors{0xffffff,0,0xd77800,0xffffff,0xffffff,0x808080};
    std::vector<GuiDateCell> cells;std::vector<GuiDateNotice> notices;
    std::vector<std::uint32_t> day_states;std::int32_t day_state_month{-1};std::uint64_t day_state_revision{};
    bool operator==(const GuiCalendar&) const = default;
};
struct GuiWindow {
    std::map<std::u16string,std::uint64_t> posted_directory_patterns;
    std::shared_ptr<ConsoleBuffer> console;
    std::map<std::array<std::uint8_t,20>,GuiStoredVariant> shell_properties;
    // SetInputScope／SetInputScopes／SetInputScopeXML 記在視窗上，隨視窗銷毀。
    std::vector<std::uint32_t> input_scopes;
    std::u16string input_scope_xml;
    std::optional<GuiShellDelete> shell_delete;
    std::optional<GuiCredentialPrompt> credential_prompt;
    std::optional<GuiCertificateManager> certificate_manager;
    std::map<std::pair<std::uint64_t,std::uint16_t>,GuiProperty> properties;
    std::optional<std::u16string> theme_application,theme_classes;
    bool dark_mode_allowed{};
    std::uint32_t display_affinity{};
    // DwmExtendFrameIntoClientArea 的負邊界（整片玻璃）：客戶區依內容 alpha 合成，未繪製處透明。
    bool dwm_glass{};
    // 帶 WS_EX_COMPOSITED 的頂層視窗由其他程序送入影格（Chromium 透明視窗）時，同樣依影格 alpha 合成。
    bool remote_alpha{};
    std::optional<std::u16string> shutdown_reason;
    std::uint32_t layered_stride{};
    std::vector<std::uint32_t> layered_pixels; // 預乘 alpha 的客體 COLORREF；供分層視窗及 headless 讀回。
    bool layered_initialized{};std::uint8_t layered_alpha{255};std::uint32_t layered_color{};
    // SetWindowLong 的 frame style 在 SWP_FRAMECHANGED 前仍採舊 nonclient 幾何。
    std::optional<std::array<std::uint32_t,4>> frame_insets;
    std::uint64_t thread{1},desktop_object{2};
    std::uint64_t procedure{}, instance{}, user_data{}, create_data{}, class_atom{};
    bool unicode{true};
    bool shell_desktop{};
    std::optional<GuiMdiClient> mdi{};
    bool mdi_child{},mdi_ready{},mdi_active{};
    std::optional<std::uint32_t> touch_flags;
    std::optional<std::pair<std::uint32_t,std::uint32_t>> session_notification; // flags／訂閱引用次數。
    std::uint32_t width{}, height{}, style{}, ex_style{}, text_color{}, background_mode{2};
    std::u16string title;
    std::u16string link_text;
    std::vector<GuiLinkItem> links;
    GuiLinkLayout link_layout;
    bool links_initialized{};std::int32_t link_pressed{-1};
    std::vector<GuiDraw> drawing;
    bool visible{}, invalid{true}, destroying{}, initial_size_pending{};
    // CreateWindowEx 帶 WS_VISIBLE：建立期間（WM_NCCREATE～WM_SIZE／WM_MOVE）樣式不含 WS_VISIBLE，之後才顯示，與 Windows 相同。
    bool show_after_create{};
    // ShowOwnedPopups(FALSE) 經 WM_SHOWWINDOW 隱藏的擁有者彈出視窗，等待 SW_PARENTOPENING 恢復。
    bool owned_popup_hidden{};
    bool paint_frame{},paint_erase{},internal_paint{};
    // erasing：正在執行 WM_ERASEBKGND；background_raster：GDI 表面目前只有清除背景時畫的內容；
    // graphics_target：畫面由 3D／影片圖層呈現（見 WindowsServices::claim_graphics_view）。
    bool erasing{},background_raster{},graphics_target{};
    // invalid 且未指定區域表示整個工作區，沿用系統／控制項的全區失效流程。
    std::optional<GuiRegion> update_region;
    std::optional<GuiRegion> window_region;
    std::u16string class_name{};
    std::uint64_t parent{}, owner{}, id{}, dialog_proc{}, font{0xb011},last_active_popup{};
    std::int32_t x{}, y{}, selection{-1};
    std::uint32_t edit_start{},edit_end{},rich_event_mask{};bool edit_modified{};
    std::optional<std::u16string> edit_undo{};
    std::uint32_t check{}, text_limit{32767};
    std::uint64_t dpi_context{UINT64_MAX};
    bool nonclient_dpi_scaling{};
    std::uint32_t dpi_hosting{}; // 建立時建立執行緒的 DPI_HOSTING_BEHAVIOR（GetWindowDpiHostingBehavior）
    std::uint32_t context_help_id{}; // SetWindowContextHelpId
    // SetGestureConfig：手勢 ID →（想要, 封鎖）；未設定的 ID 沿用預設。
    std::map<std::uint32_t,std::pair<std::uint32_t,std::uint32_t>> gesture_config{};
    std::map<std::uint32_t,std::uint32_t> feedback{}; // SetWindowFeedbackSetting：FEEDBACK_TYPE → BOOL
    std::uint16_t password_character{u'*'};
    std::uint32_t dialog_base_x{8},dialog_base_y{16};bool owned_font{};GuiFont control_font{};
    std::uint64_t spin_buddy{};
    std::int32_t spin_min{},spin_max{100},spin_position{};std::uint32_t spin_base{10};
    std::int32_t progress_min{},progress_max{100},progress_position{},progress_step{10};
    std::int32_t track_min{},track_max{100},track_position{},track_line{1},track_page{},track_tick_frequency{1};
    std::vector<std::int32_t> track_ticks{};
    bool track_ticks_cleared{};
    std::uint32_t progress_state{1};bool progress_marquee{};
    std::uint32_t progress_bar_color{0xff000000U},progress_background_color{0xff000000U};
    bool enabled{true}, redraw{true}, builtin{}, dialog{}, modal{}, ended{};
    bool modal_owner_was_enabled{true};
    bool button_pressed{},button_armed{};
    std::uint64_t dialog_result{}, default_id{}, icon{},resource_icon{},window_icon{},window_small_icon{},generated_small_icon{};
    std::uint64_t modal_deadline{}; // MessageBoxTimeout：到期（clock ticks）時以 MB_TIMEDOUT（32000）結束模態迴圈；0 為不限時。
    GuiIcon application_icon{};
    std::vector<std::uint8_t> extra{};
    std::vector<GuiItem> items{};
    std::uint64_t tree_revision{};
    std::optional<GuiTabControl> tab;
    std::optional<GuiTooltip> tooltip;
    std::vector<GuiListColumn> columns{};
    std::optional<GuiHeaderControl> header;
    std::optional<GuiCalendar> calendar;
    std::uint64_t list_header{},header_list{};
    std::uint32_t list_extended_style{},list_callback_mask{};
    std::uint32_t list_background{0xffffffU}; // LVM_SETBKCOLOR；0xffffffff（CLR_NONE）表示不清除、露出父視窗。
    std::uint32_t list_top_index{};
    std::array<std::uint64_t,3> list_image_lists{};
    std::vector<GuiIcon> list_icons{};
    bool list_unicode{true};
    bool list_drag_scrolled{};
    std::uint16_t listbox_height{}; // 尚未設定字型或列高時，沿用預設 16 像素。
    std::uint32_t list_drag_scroll_time{};
    std::uint64_t menu{};
    std::vector<GuiToolbarButton> toolbar_buttons{};
    std::vector<std::u16string> toolbar_strings{};
    std::uint32_t toolbar_struct_size{32},toolbar_button_width{28},toolbar_button_height{26},toolbar_bitmap_width{16},toolbar_bitmap_height{16};
    std::uint32_t toolbar_requested_width{},toolbar_requested_height{},toolbar_min_width{},toolbar_max_width{4096},toolbar_text_rows{1};
    std::uint32_t toolbar_content_width{},toolbar_content_height{};
    GuiFont toolbar_font{};
    std::vector<GuiStatusPart> status_parts{};
    bool status_simple{};GuiStatusPart status_simple_part{};
    std::uint32_t status_min_height{},status_background{0xffffffffU};
    std::uint32_t show_command{1};bool restore_maximized{}, placement_restore_maximized{};
    std::array<std::int32_t,2> min_position{-1,-1}, max_position{-1,-1};
    std::optional<std::array<std::int32_t,4>> normal_rect;
    std::vector<GuiRebarBand> rebar_bands{};
    std::u16string control_class{};
    std::uint64_t combo_control{},edit_control{},combo_owner{},list_control{},combo_list_owner{};
    std::uint64_t calendar_owner{},header_owner{};
    std::uint32_t combo_drop_height{100};
    bool combo_dropped{};
    std::uint32_t combo_extended_style{};
    bool combo_edit_changed{};
    GuiItem combo_edit_item{};
    GuiMessage modal_message{};
    std::uint64_t modal_message_buffer{};
    // InitializeFlatSB 後的 WSB_PROP_* 屬性（位元 0～11 依序）；comctl32 v6 的 flat scroll bar 以標準捲軸呈現。
    std::optional<std::array<std::int64_t,12>> flat_scroll;
    bool operator==(const GuiWindow&) const = default;
};
struct GuiWindowCreation {
    std::uint64_t handle{};GuiWindow window{};bool wide{true};
    std::uint64_t parameter{};std::optional<std::uint64_t> class_pointer{},name_pointer{};
    std::vector<std::uint8_t> parameter_bytes{};
    bool owned_menu{};
    bool operator==(const GuiWindowCreation&) const = default;
};
struct GuiCreationOperation {
    std::vector<GuiWindowCreation> pending;
    std::vector<std::uint64_t> completed,scratch;
    std::size_t index{},abort_end{};bool skip_failed_child{};
    std::uint64_t init_parameter{},cbt_data{},nc_data{},thread{};
    bool operator==(const GuiCreationOperation&) const = default;
};
inline const std::u16string& gui_control_class(const GuiWindow& window){
    const auto& name=window.control_class.empty()?window.class_name:window.control_class;
    // Rich Edit 的基本輸入、選取、捲動與原生呈現沿用共用 Edit 流程。
    static const std::u16string edit=u"edit";
    return name==u"richedit" || name==u"richedit20a" || name==u"richedit20w"?edit:name;
}
inline std::uint32_t listbox_base_height(const GuiWindow& window){
    return window.listbox_height?window.listbox_height:16U;
}
inline std::uint32_t listbox_item_height(const GuiWindow& window,std::size_t index){
    if((window.style&0x20U) && index<window.items.size() && window.items[index].listbox_height)
        return window.items[index].listbox_height;
    return listbox_base_height(window);
}
inline std::array<std::int32_t,4> gui_status_rectangle(const GuiWindow& window,std::size_t part){
    auto left=part && part!=255?window.status_parts[part-1].edge:0;
    auto right=part==255 || window.status_parts[part].edge<0?static_cast<std::int32_t>(window.width):window.status_parts[part].edge;
    if(window.ex_style&0x400000U){const auto width=static_cast<std::int32_t>(window.width);const auto previous=left;left=width-right;right=width-previous;}
    return {left,0,right,static_cast<std::int32_t>(window.height)};
}
struct GuiControlNotification {
    std::uint64_t window{},item{};
    std::uint32_t subitem{};
    bool display{},wide{};
    bool operator==(const GuiControlNotification&) const = default;
};
struct GuiBitmap {
    std::uint32_t width{},height{};std::vector<std::uint32_t> pixels{};std::uint64_t resource_id{};
    // DIB bits 屬於客體配置；pixels 保存最近同步的 COLORREF/alpha，不暴露宿主指標。
    std::uint64_t dib_address{};std::uint32_t stride{};std::uint16_t bits_per_pixel{32};std::int32_t signed_height{};bool dib_upload_pending{},raw_alpha{};
    std::array<std::int32_t,2> dimension{}; // SetBitmapDimensionEx 的 0.1 mm 尺寸
    std::uint64_t dib_view{},dib_section{};std::uint32_t dib_offset{};bool dib_external{}; // dib_external：位元由呼叫端擁有（D3DKMTCreateDCFromMemory），刪除時不釋放
    std::uint32_t dib_compression{};std::array<std::uint32_t,4> dib_masks{0xff0000,0xff00,0xff,0xff000000};
    std::vector<std::uint32_t> dib_palette{}; // COLORREF；RGBQUAD 與邏輯調色盤在 API 邊界轉換。
    bool operator==(const GuiBitmap&) const = default;
};
struct GuiCaret {
    std::uint64_t window{},bitmap{},generation{},deadline{UINT64_MAX};
    std::int32_t x{},y{};
    std::uint32_t width{1},height{1},hidden{1},painting{},interval{500};
    bool drawn{};
    GuiBitmap mask;
    bool operator==(const GuiCaret&) const = default;
};
struct GuiMouseClick {
    std::uint64_t window{},detail{};
    std::uint32_t message{},time{};
    std::int32_t hit{};
    std::array<std::int32_t,2> point{};
    bool released{},valid{};
    bool operator==(const GuiMouseClick&) const = default;
};
GuiBitmap decode_dib_bitmap(std::span<const std::uint8_t> bytes);
GuiBitmap decode_dib_bitmap(std::span<const std::uint8_t> bytes,bool preserve_alpha);
GuiIcon image_list_bitmap_icon(const GuiImageList&,const GuiBitmap&,const GuiBitmap* mask,
                               std::uint32_t left,std::uint32_t top,std::optional<std::uint32_t> transparent);
struct GuiPathPoint {double x{},y{};std::uint8_t type{};bool operator==(const GuiPathPoint&)const=default;};
struct GuiPath {unsigned state{};bool new_figure{true};std::vector<GuiPathPoint> points;bool operator==(const GuiPath&)const=default;};
struct GuiDc {
    GuiPath path;unsigned poly_fill_mode{1},arc_direction{1};float miter_limit{10};
    std::uint32_t graphics_mode{1},map_mode{1};GuiTransform world{gui_identity};
    std::array<std::int32_t,2> window_origin{},viewport_origin{},window_extent{1,1},viewport_extent{1,1};
    std::optional<GuiRegion> application_clip,meta_clip;
    // GetDCEx 取得的系統裁剪與其擁有的客體區域，獨立於 BeginPaint 及 SaveDC。
    std::optional<GuiRegion> acquisition_clip;
    std::uint64_t acquisition_region{};
    // BeginPaint 的系統裁剪；應用程式的 SelectClipRgn／RestoreDC 不得擴張它。
    std::optional<GuiRegion> paint_clip;
    bool display{},information{};
    // NT 的列印份數交換槽屬於 DC 本身，初值為尚未設定，獨立於 DEVMODE 與 SaveDC 層級。
    std::uint32_t copy_count{UINT32_MAX};
    std::uint64_t bitmap{},font{0xb011},pen{0xb007},brush{0xb000},palette{0xb00f},palette_generation{};std::uint32_t color{},background{0xffffff},mode{2},alignment{};
    std::int32_t x{},y{};
    std::uint32_t dc_pen_color{},dc_brush_color{0xffffff},rop2{13};
    std::uint32_t stretch_mode{1};std::array<std::int32_t,2> brush_origin{};
    bool clipped{};std::array<std::int32_t,4> clip{};
    std::vector<std::array<std::int32_t,4>> excluded{};
    // 有框視窗的 GetWindowDC：外框由原生視窗繪製，視窗座標以 viewport 原點平移到工作區表面。
    bool window_frame{};
    // SetBoundsRect／GetBoundsRect 的裝置座標累積矩形；未啟用時不追蹤。
    bool bounds_enabled{};std::array<std::int32_t,4> bounds{};
    // SetLayout／GetLayout 的版面旗標；目前只接受由左至右版面。
    std::uint32_t layout{};
    // SetTextCharacterExtra（邏輯單位，加在每個字元之後）、SetRelAbs、SetMapperFlags、SetICMMode、SetColorAdjustment 的 DC 狀態。
    std::int32_t char_extra{};std::uint32_t rel_abs{1},mapper_flags{},icm_mode{1};
    std::u16string icm_profile; // SetICMProfile 選入的輸出設定檔完整路徑；空字串沿用預設顯示設定檔。
    // SetTextJustification：斷字字元（空白）分攤的額外寬度與斷字數；SetColorSpace 選入的色彩空間（0 為預設 sRGB）。
    std::int32_t break_extra{},break_count{};std::uint64_t color_space{};
    std::array<std::int32_t,4> virtual_resolution{}; // SetVirtualResolution：像素寬高與毫米寬高；全 0 表示使用實體裝置值。
    std::array<std::uint16_t,12> color_adjustment{24,0,0,10000,10000,10000,0,10000,0,0,0,0};
    bool operator==(const GuiDc&) const = default;
};
// TextOut／ExtTextOut（未給 lpDx）與 GetTextExtentPoint 共用的逐字額外位移：每個字元加 SetTextCharacterExtra 的間距，
// 空白（TrueType 的斷字字元）再分攤 SetTextJustification 的寬度，除不盡的餘數依序給前面的斷字字元。
inline std::vector<std::int32_t> gui_text_spacing(const GuiDc& dc,std::u16string_view text){
    std::vector<std::int32_t> extra(text.size(),dc.char_extra);
    if(dc.break_count>0){
        const auto base=dc.break_extra/dc.break_count,remainder=dc.break_extra%dc.break_count;std::int32_t seen=0;
        for(std::size_t i=0;i<text.size();++i)if(text[i]==u' '){extra[i]+=base+(seen<remainder?(remainder>0?1:0):(seen< -remainder?-1:0));++seen;}
    }
    return extra;
}
struct GuiMouseTracking {
    std::uint64_t window{},deadline{};std::uint32_t flags{},hover_time{};std::array<std::int32_t,2> anchor{};
    bool operator==(const GuiMouseTracking&)const=default;
};
struct GuiMdiMove {
    enum class Stage { Enter, Message, Apply, Dispatch, Finish } stage{Stage::Enter};
    std::uint64_t window{},message_buffer{},capture{},thread{};
    std::array<std::int32_t,4> original{},rectangle{};
    std::array<std::int32_t,2> anchor{};
    std::uint32_t edge{};
    bool sizing{},cancel{};
    bool operator==(const GuiMdiMove&) const = default;
};
// 訊息種類獨立於 UINT_PTR，保留客體可用的完整計時器 ID。
struct GuiTimerKey {
    std::uint64_t window{},id{};
    std::uint32_t message{0x113};
    auto operator<=>(const GuiTimerKey&) const = default;
};
struct GuiTimer {std::uint64_t deadline{},interval{},procedure{},thread{},coalescing_tolerance{};bool operator==(const GuiTimer&) const = default;};
struct GuiThemeData {std::u16string class_name;std::uint64_t window{};std::uint32_t dpi{96},flags{};
    // GetThemeBitmap(GBF_DIRECT) 的點陣圖屬於主題 handle：(part, state, 屬性) → HBITMAP，CloseThemeData 時刪除。
    std::map<std::array<std::int32_t,3>,std::uint64_t> bitmaps{};bool operator==(const GuiThemeData&)const=default;};
struct GuiThemeMetrics {
    std::array<std::int32_t,2> minimum{},intrinsic{};
    std::array<std::int32_t,4> content{};
    std::uint32_t text_color{},background_color{};bool transparent{},fixed_size{};
};
struct GuiThemeText {std::uint64_t dc{};GuiDc saved{};std::optional<std::array<std::uint32_t,2>> window_text{};bool allow_zero{};bool operator==(const GuiThemeText&)const=default;};
struct GuiGrayString {
    std::uint64_t dc{},temporary_dc{},bitmap{},brush{},thread{};
    std::int32_t count{},x{},y{},width{},height{};
    std::uint64_t source_dc{},scratch{};
    std::uint32_t draw_state_flags{};
    bool draw_state{};
    bool operator==(const GuiGrayString&) const = default;
};
struct GuiMenuItem {std::uint64_t id{};std::uint32_t flags{};std::u16string text{};std::uint64_t data{},bitmap{},checked_bitmap{},unchecked_bitmap{};std::uint32_t command{UINT32_MAX};std::uint64_t mdi_owner{};bool operator==(const GuiMenuItem&) const = default;};
struct GuiMenuInfo {std::uint32_t style{},help_id{},max_height{};std::uint64_t data{},background{};bool operator==(const GuiMenuInfo&) const = default;};
struct GuiMenuSelection {std::uint64_t command{},menu{};std::uint32_t position{};};
struct GuiMenuHighlight {std::uint64_t menu{};std::uint32_t position{};bool mouse{};};
struct GuiPopupItem {std::uint64_t id{};std::uint32_t flags{};std::u16string text{};std::vector<GuiPopupItem> children{};std::uint64_t menu{};std::uint32_t position{};GuiIcon bitmap{},checked_bitmap{},unchecked_bitmap{};bool custom_checkmarks{};bool operator==(const GuiPopupItem&) const = default;};
struct GuiMenuTrack {std::array<std::int32_t,4> exclude{};std::uint64_t menu{},owner{},selection{},thread{};std::uint32_t flags{};std::int32_t x{},y{};std::vector<std::uint64_t> initialized{};bool selected{},active{true},cancelled{},idle_notified{};std::uint64_t root_menu{},selected_menu{};std::uint32_t root_index{},selected_position{};bool main_bar{};void cancel(){cancelled=true;selected=false;}bool operator==(const GuiMenuTrack&) const = default;};
struct GuiSentMessage {
    GuiMessage message{};
    std::uint64_t sender{},receiver{},sender_stack{},sender_rip{},result{},resume_modal{};
    std::uint64_t deadline{UINT64_MAX},result_pointer{};std::uint32_t timeout_flags{};
    std::uint32_t error{};bool wide{},active{},done{},timed{},abandoned{};
    enum class Kind { Synchronous, Notify, Callback } kind{Kind::Synchronous};
    std::uint64_t callback{},callback_data{},power_owner{},device_owner{};bool resume_wait{};
    std::uint64_t power_notification{};
    std::optional<GuestCallback> rpc{};
    std::uint64_t rpc_error_pointer{},proxy_operation{};
    std::uint64_t remote_birth{},remote_sequence{};std::uint32_t remote_process{};bool remote_server{},remote_replied{};
    std::uint8_t source_device{},source_origin{}; // 寄送端送出時的目前輸入來源（GetCIMSSM）。
    bool operator==(const GuiSentMessage&) const = default;
};
struct GuiSendCallback {
    std::uint64_t thread{},procedure{},window{},data{},result{};std::uint32_t message{};
    bool operator==(const GuiSendCallback&) const = default;
};
struct GuiAsyncSend {
    GuiMessage message{};std::vector<std::uint64_t> windows{};std::size_t index{};
    std::uint64_t thread{},callback{},data{};bool wide{};
    GuiSentMessage::Kind kind{GuiSentMessage::Kind::Notify};
    bool operator==(const GuiAsyncSend&) const = default;
};
struct GuiSocketWatch {std::uint64_t window{},event_handle{},generation{};std::uint32_t recorded{};std::array<std::uint32_t,10> errors{};std::uint32_t message{},events{},armed{};bool connecting{},connected{};bool operator==(const GuiSocketWatch&) const = default;std::uint64_t pump_ticks{},pump_activity{};};
struct GuiGlobalMemory {
    std::uint64_t address{},size{};std::uint32_t flags{},locks{};bool clipboard_owned{};
    bool operator==(const GuiGlobalMemory&) const = default;
};
class AviPreviewClip;
struct GuiCommonDialog {
    enum class Kind { Font, Colour, OpenFile, SaveFile, Busy } kind{};
    std::uint64_t request{};std::uint32_t flags{};bool wide{};
    std::uint64_t hook{},blocking_task{},dialog_output{};bool owner_enabled{true};
    std::u16string directory{}, extension{}, overwrite_path{};
    std::vector<std::u16string> filters{};
    std::uint64_t preview_timer{};
    std::u16string preview_path{};
    std::shared_ptr<AviPreviewClip> preview{};
    bool operator==(const GuiCommonDialog&) const = default;
};
struct GuiShellOpenWith {
    std::shared_ptr<HostFile> file;std::string uri;
    std::vector<shell::Application> applications;bool execute{},owner_enabled{};
    bool operator==(const GuiShellOpenWith&) const = default;
};
struct GuiAppBar {
    std::uint32_t callback{},edge{};std::array<std::int32_t,4> rectangle{};
    bool positioned{},autohide{},active{};
    bool operator==(const GuiAppBar&) const = default;
};
struct GuiShellBrowse {
    std::uint64_t request{},callback{},callback_data{},selection_pidl{};
    std::uint32_t flags{};bool wide{};
    std::u16string directory{},root{},status{};
    bool operator==(const GuiShellBrowse&) const = default;
};
struct GuiTooltipOperation {
    enum class Kind { Text, Show, Pop, Relay } kind{};
    GuiTooltipTool tool;
    std::optional<GuiTooltipTool> previous;
    std::vector<std::uint64_t> targets;
    std::uint64_t revision{},return_value{};
    std::array<std::int32_t,2> position{};
    bool return_fixed{},was_visible{};
    bool operator==(const GuiTooltipOperation&) const = default;
};
struct GuiControlOperation {
    GuiMessage message{};std::uint64_t thread{},buffer{},item{},callback{},parameter{};
    bool wide{},sort{},sort_indices{},pending{};std::uint32_t subitem{};
    std::vector<std::uint64_t> identities{};std::vector<std::uint32_t> order{},output{};
    std::size_t width{1},start{},left{},right{},left_end{},right_end{},out{};
    bool combo_end{},owner_draw{},button_click{},tab_select{},tree_select{},tree_delete{},edit_paste{},clipboard_opened{};
    std::vector<GuiItem> removed_items;
    std::uint32_t phase{};
    std::u16string text{};
    std::optional<GuiTooltipOperation> tooltip;
    struct Style {
        std::int32_t index{};std::uint32_t previous{};
        bool committed{};
        bool operator==(const Style&) const = default;
    };
    std::optional<Style> style;
    struct Enable {
        bool enabled{},previous{};
        bool operator==(const Enable&) const = default;
    };
    std::optional<Enable> enable;
    struct Header {
        enum class Kind { Set, Click, Track, Drag, Display, Format, Filter, Paint } kind{};
        GuiListColumn candidate{};std::uint32_t mask{};
        std::int32_t index{-1},button{},code{},order{-1};
        std::uint64_t revision{};bool committed{};
        std::uint32_t stage{};std::uint64_t generation{},return_value{},filter_buffer{};
        struct Notice {std::int32_t code{},index{-1};std::uint64_t identity{};bool operator==(const Notice&) const = default;};
        std::vector<Notice> notices;
        std::size_t next{};
        bool edit{},cancel{},close{};
        std::shared_ptr<RasterSurface> paint_surface;
        std::uint64_t paint_dc{},paint_bitmap{},previous_dc_object{};
        std::array<std::int32_t,4> paint_rectangle{};
        std::uint32_t paint_flags{},item_flags{},previous_text_color{},previous_background_mode{};
        bool previous_dc_object_present{},custom_paint{},drag_image{};
        bool operator==(const Header&) const = default;
    };
    std::optional<Header> header;
    struct Tree {
        enum class Kind { Expand, Display } kind{};
        std::uint32_t stage{},mask{},action{},previous_state{};
        std::uint64_t return_value{1};
        bool native{},pending{},notify{};
        bool operator==(const Tree&) const = default;
    };
    std::optional<Tree> tree;
    struct Calendar {
        std::vector<GuiDateNotice> notices;std::uint64_t return_value{},popup{};
        std::uint64_t resize_window{};std::uint32_t resize_width{},resize_height{};
        std::uint64_t text_buffer{},revision{},edit_generation{};
        std::uint64_t locale_buffer{},locale_revision{};
        bool edit{},commit{},cancel{};
        bool callbacks{},callback_active{},callback_query{},callback_query_done{},callback_wide{};
        std::uint64_t callback_revision{},callback_value_revision{};
        std::size_t callback_next{};std::uint32_t callback_key{},callback_field{};
        std::uint32_t stage{};std::size_t next{};bool open{},close{};
        bool operator==(const Calendar&) const = default;
    };
    std::optional<Calendar> calendar;
    bool operator==(const GuiControlOperation&) const = default;
};
struct GuiDropTarget {std::uint64_t object{},thread{},generation{};bool operator==(const GuiDropTarget&) const = default;};
struct GuiWinEventHook {
    std::uint64_t procedure{},owner{},thread{};std::uint32_t minimum{},maximum{},flags{},process{}; // process 為 0 時收取所有程序的事件。
    bool operator==(const GuiWinEventHook&) const=default;
};
// 桌面事件的比對基準：與上次輪詢的狀態不同時才對掛勾發出通知。
struct GuiEventWindow {
    std::uint64_t thread{};std::uint32_t process{};bool visible{},minimized{},cloaked{};
    std::array<std::int32_t,4> bounds{};unsigned order{}; // order：疊放順序，0 為最上層
    bool operator==(const GuiEventWindow&) const=default;
};
struct GuiEventTracking {
    std::map<std::uint64_t,GuiEventWindow> windows;
    std::uint64_t foreground{},deadline{};std::uint32_t foreground_process{},changes{};bool primed{};
    bool operator==(const GuiEventTracking&) const=default;
};
struct GuiWinEvent {
    std::uint64_t hook{},window{},thread{};std::uint32_t event{},object{},child{},time{};
    bool operator==(const GuiWinEvent&) const=default;
};
struct GuiHook {
    std::int32_t type{};
    std::uint64_t procedure{},module{},thread{},owner{};bool wide{true};
    bool operator==(const GuiHook&) const = default;
};
struct GuiCbtAction {
    std::string symbol{};unsigned arguments{};std::uint64_t thread{},data{},veto_result{};
    bool focus_activation{};
    std::vector<std::uint64_t> scratch{};std::array<std::uint32_t,4> rectangle{};
    bool operator==(const GuiCbtAction&) const=default;
};
struct GuiImmContext {
    bool operator==(const GuiImmContext&) const = default;
    std::uint64_t thread{};bool default_context{},open{};
    std::uint32_t conversion{},sentence{};GuiImeData data{};
    std::array<std::uint8_t,28> composition{};
    std::array<std::uint8_t,92> font{};
    // ImmSetStatusWindowPos 設定的狀態視窗位置（INIT_STATUSWNDPOS）。
    std::optional<std::array<std::int32_t,2>> status_position;
    std::map<std::uint32_t,std::array<std::uint8_t,32>> candidates;
    std::uint64_t storage{};std::uint32_t locks{};
    std::array<std::uint64_t,5> buffers{};
    std::vector<std::uint8_t> snapshot;
    // ImmWINNLSEnableIME 停用的預設內容（CLIENTIMC_DISABLEIME）；ImmLockClientImc 的 CLIENTIMC 區塊與鎖定數。
    bool winnls_disabled{};std::uint64_t client{};std::uint32_t client_locks{};
};
// IME 熱鍵（ImmGetHotKey／ImmSimulateHotKey）：修飾鍵、虛擬鍵與 IME_HOTKEY_DSWITCH 的目標配置。
struct GuiImeHotKey {
    bool operator==(const GuiImeHotKey&) const = default;
    std::uint32_t modifiers{},key{};std::uint64_t layout{};
};
struct GuiImmBuffer {
    bool operator==(const GuiImmBuffer&) const = default;
    std::uint64_t storage{},context{};std::uint32_t size{},locks{},kind{};
    std::vector<std::uint8_t> snapshot;
};
struct GuiMetafile {
    std::vector<std::uint8_t> bytes;
    std::vector<GuiDraw> draws;
    std::optional<GuiRect> frame,bounds;
    std::u16string description;
    std::uint32_t records{};
    bool imported{};
    // WMF 錄製 DC（CreateMetaFile）：bytes 為 WMF 記錄；file 非空時為磁碟 metafile 的路徑，CloseMetaFile 時寫出。
    bool wmf{};std::u16string file;
    bool operator==(const GuiMetafile&) const = default;
};
struct GuiClipboardFormat {
    std::uint32_t format{},aspect{1},tymed{};
    std::int32_t index{-1};
    std::vector<std::uint8_t> device;
    bool operator==(const GuiClipboardFormat&) const = default;
};
struct GuiClipboardEntry {
    GuiClipboardFormat format;
    std::uint32_t type{};
    std::vector<std::uint8_t> bytes;
    std::optional<GuiBitmap> bitmap;
    std::optional<GuiMetafile> metafile;
    bool operator==(const GuiClipboardEntry&) const = default;
};
struct GuiClipboardObject {
    std::uint32_t references{1};
    // URLMon 的非空 FORMATETC 快照直接存於客體物件尾端，ptd 由呼叫者持有。
    std::uint32_t borrowed_format_count{};
    std::uint64_t provider{},thread{};
    std::vector<GuiClipboardEntry> entries;
    std::size_t cursor{};
    bool enumerator{};
    bool operator==(const GuiClipboardObject&) const = default;
};
struct GuiClipboardOperation {
    enum class Kind { Set,Get,Flush,Render,Read,Empty };
    enum class Stage { Start,Acquire,Enumerate,Next,FreeDevice,ReleaseEnumerator,Window,
        Medium,StreamStat,StreamTell,StreamSeek,StreamRead,StreamRestore,
        StorageLock,StorageCreate,StorageCopy,StorageCommit,StorageGlobal,ReleaseMedium,
        ReadStream,ReadLock,ReadStorage,ReadCopy,Cleanup,Done };
    Kind kind{};Stage stage{};
    std::uint64_t thread{},station{},generation{},source{},source_thread{},provider{},enumerator{},buffer{},output{},window{};
    std::uint64_t medium{},lock_bytes{},storage{},global{},position{},length{},offset{};
    std::uint32_t status{},requested{},type{};
    std::size_t index{};
    bool acquired{},medium_owned{},transferred{},position_valid{},here{};
    std::vector<GuiClipboardEntry> entries;
    std::vector<std::pair<std::uint32_t,std::uint64_t>> resources;
    std::vector<std::pair<std::uint64_t,std::uint64_t>> releases;
    std::map<std::uint32_t,std::pair<std::uint32_t,std::uint64_t>> prepared;
    bool operator==(const GuiClipboardOperation&) const = default;
};
enum class ClipboardNoticeAction { Poll, Mutation, Publish, Viewer, AddViewer, RemoveViewer, Open, Close };
struct GuiClipboardNoticeState {
    std::uint64_t viewer{},publication{},native_sequence{},open_birth{},open_thread{},open_window{};
    std::uint32_t sequence{1},open_process{};
    bool native_known{},pending_publication{};
    std::uint32_t writer_process{};
    std::uint64_t owner_window{};
    bool operator==(const GuiClipboardNoticeState&) const = default;
};
struct GuiClipboardNoticeResult {
    GuiClipboardNoticeState state;
    std::uint64_t previous{},forward{};
    std::uint32_t error{};bool notify{};
};
struct GuiStationNamespace {
    std::map<std::uint16_t,GuiAtom> global_atoms;
    std::map<std::u16string,std::uint16_t> global_atom_names;
    std::map<std::uint32_t,std::uint64_t> clipboard{};
    std::map<std::u16string,std::uint32_t> clipboard_formats{};
    std::map<std::uint32_t,std::u16string> clipboard_format_names;
    std::vector<std::uint32_t> clipboard_order;
    std::map<std::uint32_t,std::uint32_t> clipboard_types;
    std::uint64_t clipboard_ole_object{},clipboard_ole_thread{},clipboard_ole_generation{};
    std::vector<GuiClipboardEntry> clipboard_ole_entries;
    std::set<std::uint64_t> clipboard_listeners,clipboard_viewers;
    GuiClipboardNoticeState clipboard_notices;
    std::uint64_t clipboard_seen_publication{};
    std::uint32_t clipboard_sequence{1};std::optional<std::uint64_t> clipboard_native_sequence;
    std::uint64_t clipboard_poll_deadline{},scheduler_poll_deadline{};
    std::uint64_t network_activity{}; // 會改變 socket 狀態的 Winsock 呼叫次數；WSAEnumNetworkEvents 的單一 socket 抽取節流據此作廢。
    std::uint64_t network_pump_ticks{}; // 上次全量抽取 socket 監看的單調時鐘（100 ns），見 pump_gui_network。
    bool clipboard_stale{},clipboard_dirty{};
    std::uint64_t clipboard_open_thread{},clipboard_open_window{},clipboard_owner{};
    std::uint32_t clipboard_next_format{0xc000};std::optional<std::u16string> clipboard_native_text{};
    bool operator==(const GuiStationNamespace&) const = default;
};
struct GuiUserObject {
    std::u16string name;
    std::uint64_t station{}; // 0 為 window station；desktop 指向 station object。
    std::uint32_t flags{};
    bool initial{};
    std::vector<std::uint8_t> security_descriptor{};
    std::array<std::uint64_t,2> manager_windows{}; // Progman、Taskman
    bool operator==(const GuiUserObject&) const = default;
};
struct GuiUserHandle {
    std::uint64_t object{};
    std::uint32_t access{};
    bool operator==(const GuiUserHandle&) const = default;
};
struct GuiHotKey {
    std::uint64_t window{},thread{},desktop{};std::uint32_t id{},modifiers{},key{};bool pressed{};
    std::uint64_t target_window{};
    bool operator==(const GuiHotKey&)const=default;
};
struct GuiPrintDialog {
    std::uint64_t request{},general{},callback_unknown{},callback{},site{},services{},result{},notification{};
    std::uint32_t flags{},minimum{},maximum{},range_capacity{},phase{},action{},selected{},target{};
    std::size_t index{};bool wide{true},owner_enabled{true},applied{},closing{};
    PrinterSettings settings{};
    std::vector<std::pair<std::uint32_t,std::uint32_t>> ranges{};
    std::vector<GuiPropertyPage> pages{};
    std::vector<std::uint64_t> scratch{};
    GuiMessage pending{};
    bool operator==(const GuiPrintDialog&)const=default;
};
struct GuiPageSetup {
    std::uint64_t request{},window{},hook{},paint_hook{},source{},instance{},owner{},locale_buffer{},paint_buffer{},paint_dc{},preview{};
    std::uint32_t flags{},paint_stage{};bool wide{},painting{};
    PrinterSettings settings{};
    std::array<std::int32_t,4> margins{},minimum{};
    std::vector<PrinterSettings> forms;
    std::vector<std::uint64_t> scratch;
    bool operator==(const GuiPageSetup&)const=default;
};
// PrintDlg（經典 PRINTDLG）：列印與列印設定對話方塊共用同一份狀態；print_window／setup_window 為目前開啟中的對話方塊，
// opening_setup 表示下一個 WM_INITDIALOG 屬於列印設定。
struct GuiClassicPrint {
    std::uint64_t request{},owner{},instance{},print_hook{},setup_hook{},setup_source{},print_window{},setup_window{};
    std::uint32_t flags{},from{},to{},minimum{},maximum{};
    bool wide{true},opening_setup{};
    PrinterSettings settings{};
    std::vector<PrinterSettings> forms{};
    bool operator==(const GuiClassicPrint&)const=default;
};
// FindText／ReplaceText：非模態尋找／取代對話方塊；window 於 WM_INITDIALOG 記下，WM_NCDESTROY 時移除。
struct GuiFindReplace {
    std::uint64_t request{},owner{},hook{},window{};
    bool wide{true},replace{};
    bool operator==(const GuiFindReplace&)const=default;
};
// IFileDialogCustomize 的自訂控制項：kind 依 GuiFileDialogControl::Kind；state 為 CDCONTROLSTATEF；group 為所屬視覺群組的控制項 ID。
struct GuiFileDialogControlItem {
    std::uint32_t id{},state{3};std::u16string label{};
    bool operator==(const GuiFileDialogControlItem&)const=default;
};
struct GuiFileDialogControl {
    enum Kind : std::uint8_t {Menu,PushButton,ComboBox,RadioButtonList,CheckButton,EditBox,Separator,Text,VisualGroup,OpenDropDown};
    std::uint32_t id{},state{3},selected{},group{};
    std::uint8_t kind{};bool checked{},has_selection{},grouped{};
    std::u16string label{},text{};
    std::vector<GuiFileDialogControlItem> items{};
    bool operator==(const GuiFileDialogControl&)const=default;
};
// IFileOpenDialog／IFileSaveDialog：物件狀態；events 為 Advise 的 cookie → IFileDialogEvents（已 AddRef）。
// 物件在客體占兩個指標：第一個是 IFileDialog 系列 vtable，第二個是 IFileDialogCustomize vtable（同一參考計數）。
struct GuiFileDialog {
    std::uint32_t references{1},options{},type_index{1},next_cookie{1},close_result{};
    bool save{},showing{},closed{},append_default{true},has_client{};
    std::vector<std::pair<std::u16string,std::u16string>> types{};
    std::u16string title{},ok_label{},file_name_label{},file_name{},default_extension{},folder{},default_folder{};
    std::vector<std::u16string> results{},places{};
    std::map<std::uint32_t,std::uint64_t> events{};
    std::array<std::uint8_t,16> client{};
    std::uint64_t properties{},collected{};
    std::vector<GuiFileDialogControl> controls{};
    std::uint32_t active_group{},prominent{};bool has_group{},has_prominent{};
    bool operator==(const GuiFileDialog&)const=default;
};
struct GuiFileDialogFactory {
    bool save{};std::uint32_t references{1};
    bool operator==(const GuiFileDialogFactory&)const=default;
};
struct GuiPrintServices {
    std::uint32_t references{1};std::uint64_t window{};bool wide{true};
    bool operator==(const GuiPrintServices&)const=default;
};
// 宿主輸入先回呼客體命中／啟用契約，再進入一般訊息佇列。
struct GuiMouseInput {
    enum class Stage { Hit, Activate, Commit } stage{Stage::Hit};
    GuiMessage message;
    std::uint64_t thread{},root{},modal{};
    std::int32_t hit{1};bool active{},wait_message{},eat{},native_activation{};
    std::vector<std::uint64_t> tested;
    bool operator==(const GuiMouseInput&)const=default;
};
struct GuiMoveSize {
    enum class Stage { Initialize, Read, Rect, Position, Dispatch, Restore, Release, Exit, Quit } stage{Stage::Initialize};
    std::uint64_t window{},thread{},buffer{},capture_generation{};
    std::array<std::int32_t,4> original{};
    std::array<std::int32_t,2> start{},point{};
    std::optional<std::array<std::int32_t,2>> nested_point;
    bool nested_end{};
    unsigned edge{};bool keyboard{},cancel{},quit{};std::uint32_t quit_code{};
    bool operator==(const GuiMoveSize&)const=default;
};
struct GuiWindowPosition {
    std::uint64_t window{},after{},data{};
    std::int32_t x{},y{};
    std::uint32_t width{},height{},flags{};
    std::optional<std::array<std::uint32_t,4>> frame;
    bool calculated{},changed{};
    bool operator==(const GuiWindowPosition&) const = default;
};
struct GuiWindowPositionBatch {
    std::uint64_t thread{},parent{};
    std::vector<GuiWindowPosition> items;
    bool operator==(const GuiWindowPositionBatch&) const = default;
};
struct GuiWindowPositionOperation {
    std::uint64_t thread{},activate{};
    std::vector<GuiWindowPosition> items;
    std::vector<std::uint64_t> scratch;
    std::size_t index{};
    unsigned phase{};
    bool applied{}; // 幾何與顯示狀態已由呼叫端套用，只送 WM_WINDOWPOSCHANGING／CHANGED。
    bool operator==(const GuiWindowPositionOperation&) const = default;
};
// comctl32 視窗子類別鏈（SetWindowSubclass）：entries 由下而上，最後一筆最先收到訊息。
struct GuiSubclassEntry {std::uint64_t procedure{},id{},reference{};bool operator==(const GuiSubclassEntry&) const = default;};
struct GuiSubclassChain {
    // original 是以 Unicode 視角取得的原程序（ANSI 程序為轉換 handle），供 CallWindowProcW；restore 與 restore_unicode 用來還原 GWLP_WNDPROC。
    std::uint64_t original{},restore{};bool restore_unicode{true};
    std::vector<GuiSubclassEntry> entries;
    bool operator==(const GuiSubclassChain&) const = default;
};
// 執行中的子類別程序（每執行緒巢狀）；DefSubclassProc 依此找下一層。
struct GuiSubclassFrame {std::uint64_t thread{},window{},procedure{},id{};std::size_t index{};bool operator==(const GuiSubclassFrame&) const = default;};
// RegisterShellHookWindow 上次比對時的工作列視窗：標題、所在螢幕與桌面（銷毀後仍需桌面判斷收件者）。
// joySetCapture 的擷取狀態：視窗、期限、是否只在變化時送、上次回報的位置與按鍵。
struct GuiJoystickCapture {std::uint64_t window{},interval{},deadline{};std::uint32_t x{},y{},z{},buttons{};bool changed{};bool operator==(const GuiJoystickCapture&) const=default;};
struct GuiShellHookWindow {std::u16string title;std::uint64_t monitor{},desktop{};bool operator==(const GuiShellHookWindow&) const=default;};
struct GuiState : GuiStationNamespace {
    std::uint32_t process_default_layout{};
    std::map<std::uint64_t,GuiSubclassChain> subclasses;
    std::vector<GuiSubclassFrame> subclass_frames;
    // 沙盒顯示模式：寬、高、色深、更新率；不更動宿主或其他程序的桌面。
    std::optional<std::array<std::uint32_t,4>> display_mode,display_registry_mode;
    // 最多五筆待確認認證；僅保存綁定虛擬 SID 的加密資料，不保留額外明文密碼。
    std::vector<GuiCredentialConfirmation> credential_confirmations;
    std::shared_ptr<const GuiCalendarLocale> calendar_locale;
    std::uint64_t calendar_locale_revision{};
    std::map<std::uint64_t,GuiClipboardObject> clipboard_objects;
    std::map<std::uint64_t,GuiClipboardOperation> clipboard_operations;
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::uint64_t> clipboard_windows;
    std::uint64_t clipboard_data_vtable{},clipboard_enum_vtable{};
    std::map<std::uint64_t,GuiWindowPositionBatch> deferred_positions;
    std::map<std::uint64_t,GuiWindowPositionOperation> position_operations;
    desktop::Icons status_icons;
    desktop::Attention attention;
    std::set<std::uint64_t> native_attention_windows;
    std::set<std::uint64_t> shell_hook_windows;
    std::map<std::uint64_t,GuiShellHookWindow> shell_hook_tracked;
    std::uint64_t shell_hook_active{};
    std::array<std::optional<GuiJoystickCapture>,2> joystick_captures{};
    std::array<std::uint32_t,16> joystick_thresholds{};
    std::optional<std::uint32_t> desktop_notification_state;
    std::map<std::uint64_t,GuiUserObject> user_objects;
    std::map<std::uint64_t,GuiUserHandle> user_handles;
    std::map<std::uint64_t,GuiStationNamespace> station_namespaces;
    std::uint64_t station_handle{},initial_desktop_handle{},next_user_object{3},input_desktop{2};
    bool foreground_locked{};
    std::uint32_t foreground_grant{};

    std::map<std::uint64_t,GuiScriptAnalysis> script_analyses;
    std::map<std::uint64_t,GuiFont> script_caches;
    std::uint64_t script_properties{}; // ScriptGetProperties 的程序共用表（客體 heap）
    std::map<std::uint64_t,GuiMetafile> emf_recorders,metafiles;

    std::array<std::uint64_t,2> resource_peaks{};
    // 只計算目前虛擬程序真正持有的 handle；共用 stock 物件沒有配置於這些容器。
    // 兩張 DC 表的鍵集合未變時沿用上次的聯集大小；每次 API 前後都會觀察峰值。
    // 快取只是計算捷徑，不屬於 GUI 狀態；狀態比較時一律視為相等。
    struct DcUnionCache {std::uint64_t versions[2]{};std::size_t count{};bool operator==(const DcUnionCache&) const noexcept {return true;}};
    mutable DcUnionCache dc_union_cache_{};
    std::array<std::uint64_t,2> resource_counts() const noexcept {
        auto dc_count=contexts.size()+dc_objects.size();
        if(dc_union_cache_.versions[0]==contexts.key_version() && dc_union_cache_.versions[1]==dc_objects.key_version())dc_count=dc_union_cache_.count;
        else if(!contexts.empty() && !dc_objects.empty()) {
            // 兩表同為排序樹；大小接近時合併走訪，避免每個 DC 都從樹根搜尋。
            // 大小懸殊則搜尋較小集合，避免少量 DC 導致掃過整張大表。
            const auto small=std::min(contexts.size(),dc_objects.size()),large=std::max(contexts.size(),dc_objects.size());
            if(small<large/static_cast<std::size_t>(std::bit_width(large))) {
                if(contexts.size()<dc_objects.size()) {
                    for(const auto& [handle,dc]:contexts){(void)dc;if(dc_objects.contains(handle))--dc_count;}
                } else {
                    for(const auto& [handle,font]:dc_objects){(void)font;if(contexts.contains(handle))--dc_count;}
                }
            } else {
                auto dc=contexts.begin();auto selected=dc_objects.begin();
                while(dc!=contexts.end() && selected!=dc_objects.end()) {
                    if(dc->first<selected->first)++dc;
                    else if(selected->first<dc->first)++selected;
                    else {--dc_count;++dc;++selected;}
                }
            }
        }
        dc_union_cache_.versions[0]=contexts.key_version();dc_union_cache_.versions[1]=dc_objects.key_version();dc_union_cache_.count=dc_count;
        return {dc_count+metafiles.size()+regions.size()+brushes.size()+pens.size()+bitmaps.size()+fonts.size()+palettes.size(),
            windows.size()+icons.size()+accelerators.size()+menus.size()+hooks.size()+event_hooks.size()+input_contexts.size()};
    }
    void observe_resources() noexcept {
        // 未去重的總數是嚴格上界；不可能創新高時，不必走訪任何 DC。
        const auto gdi_upper=contexts.size()+dc_objects.size()+metafiles.size()+regions.size()+brushes.size()+pens.size()+bitmaps.size()+fonts.size()+palettes.size();
        const auto users=windows.size()+icons.size()+accelerators.size()+menus.size()+hooks.size()+event_hooks.size()+input_contexts.size();
        if(gdi_upper>resource_peaks[0])resource_peaks[0]=std::max(resource_peaks[0],resource_counts()[0]);
        resource_peaks[1]=std::max(resource_peaks[1],static_cast<std::uint64_t>(users));
    }

    std::map<std::uint64_t,GuiImmContext> input_contexts;
    std::map<std::uint64_t,GuiImmBuffer> input_buffers;
    std::map<std::uint64_t,std::uint64_t> input_defaults,input_associations;
    // ImmDisableIME：停用 IME 的執行緒，或整個程序（-1）。
    std::set<std::uint64_t> input_disabled_threads;bool input_disabled_process{};
    std::map<std::uint64_t,std::uint64_t> input_windows,input_window_targets;
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::uint32_t> input_borrows;
    // IME 熱鍵表（首次使用時依已安裝語言預設，再套用 HKCU\Control Panel\Input Method\Hot Keys）。
    std::map<std::uint32_t,GuiImeHotKey> ime_hotkeys;bool ime_hotkeys_loaded{};
    // Cicero（TSF）相容狀態：引擎不經 TSF，只保存呼叫端設定讓查詢入口回報一致結果。
    std::set<std::uint64_t> ctf_started_threads,tsf_disabled_threads;bool tsf_disabled_process{};
    std::map<std::uint64_t,std::uint32_t> ctf_coinit_skip;std::uint32_t ctf_compat_flags{};
    std::map<std::uint64_t,GuiWinEventHook> event_hooks;
    std::vector<GuiWinEvent> event_queue;
    GuiEventTracking event_tracking;
    std::map<std::uint64_t,GuiPropertyStore> shell_property_stores;
    // LockWindowUpdate 全桌面只鎖定一個視窗樹；鎖定期間不提交原生畫面，解除時整樹失效重繪。
    std::uint64_t update_lock{};
    // ActivateKeyboardLayout 為各執行緒選定的 HKL；未選定時沿用宿主目前輸入法。
    std::map<std::uint64_t,std::uint64_t> thread_keyboard_layouts;
    std::vector<std::pair<std::uint64_t,std::uint32_t>> loaded_keyboard_layouts; // HKL 與載入時的 KLID
    std::uint64_t process_keyboard_layout{};
    std::map<std::uint64_t,GuiShellItem> shell_items;
    std::map<std::uint64_t,GuiShellItemEnumerator> shell_item_enumerators;
    std::map<std::uint64_t,GuiShellItemArray> shell_item_arrays;std::uint64_t shell_item_array_vtable{};
    // IShellFolder（路徑空字串＝桌面）：物件為 [IShellFolder vtable][IPersistFolder2 vtable]，兩個介面共用參照數；IEnumIDList 列舉子項目名稱。
    struct ShellFolder {std::u16string path;std::uint32_t references{1};bool operator==(const ShellFolder&) const = default;};
    struct ShellIdListEnum {std::u16string folder;std::vector<std::u16string> names;std::size_t cursor{};std::uint32_t references{1};bool operator==(const ShellIdListEnum&) const = default;};
    std::map<std::uint64_t,ShellFolder> shell_folders;std::map<std::uint64_t,ShellIdListEnum> shell_idlist_enums;
    std::uint64_t shell_folder_vtable{},shell_persist_vtable{},shell_idlist_enum_vtable{};
    std::map<std::uint64_t,GuiShellItemOperation> shell_item_operations;
    std::uint64_t shell_item_vtable{},shell_item_enum_vtable{};
    std::uint64_t shell_property_vtable{},task_allocator{};
    std::uint32_t task_allocator_references{};
    std::set<std::uint64_t> task_allocations;
    bool dpi_aware{},dpi_context_set{};
    std::uint64_t dpi_context{UINT64_MAX};
    std::u16string explicit_app_user_model_id;
    // 虛擬 desktop 的 global atoms；跨宿主 process 的桌面命名空間尚未共享。
    std::uint32_t theme_app_properties{7},preferred_theme_mode{};
    bool theme_enabled{true};
    std::map<std::uint64_t,GuiThemeData> themes{};
    std::map<std::uint64_t,std::uint64_t> window_themes{};
    std::map<std::uint64_t,std::uint32_t> dialog_textures{}; // EnableThemeDialogTexture 的 ETDT_* 旗標。
    std::map<std::uint64_t,GuiThemeText> theme_text_operations{};
    std::map<std::uint64_t,GuiCbtAction> cbt_actions;
    std::map<std::uint64_t,std::pair<std::uint64_t,std::string>> cbt_replay;
    std::map<std::uint64_t,GuiCreationOperation> creation_operations;
    std::map<std::uint64_t,GuiPropertySheet> property_sheets;
    std::map<std::uint64_t,GuiPropertyPage> property_pages;
    std::map<std::uint64_t,GuiPrintDialog> print_dialogs;
    std::map<std::uint64_t,GuiPageSetup> page_setups;
    std::map<std::uint64_t,GuiClassicPrint> classic_prints;
    std::map<std::uint64_t,GuiFindReplace> find_replaces;
    std::map<std::uint64_t,GuiFileDialog> file_dialogs;
    std::map<std::uint64_t,GuiFileDialogFactory> file_dialog_factories;
    // SetClientGuid 的資料：每個用戶端 GUID 上次確定的資料夾（程序存續期間）。
    std::map<std::array<std::uint8_t,16>,std::u16string> file_dialog_folders;
    std::uint64_t file_open_dialog_vtable{},file_save_dialog_vtable{},file_dialog_factory_vtable{},file_dialog_customize_vtable{};std::uint32_t file_dialog_locks{};
    std::map<std::uint64_t,GuiPrintServices> print_services;
    std::uint64_t print_services_vtable{};
    std::vector<std::uint64_t> z_order;
    std::map<std::uint64_t,GuiHook> hooks;
    std::map<std::u16string, GuiClass> classes;
    std::map<std::u16string, GuiClass> system_classes;
    std::map<std::uint64_t, GuiWindow> windows;
    std::map<std::uint64_t,GuiRegion> regions;
    // Windows 3.x 相容 metafile（HMETAFILE）；內容為 METAHEADER 開頭的完整記錄。
    std::map<std::uint64_t,std::vector<std::uint8_t>> windows_metafiles;
    struct TemporarySystemPaint {
        std::uint64_t pen,brush;
        bool operator==(const TemporarySystemPaint&) const = default;
    };
    std::map<std::uint64_t,std::vector<TemporarySystemPaint>> temporary_system_paint;
    std::map<std::uint64_t, std::uint32_t> brushes;
    struct Palette {std::vector<std::uint32_t> entries;std::uint64_t generation{1};bool operator==(const Palette&)const=default;};
    std::map<std::uint64_t,Palette> palettes;
    // 查詢 HBITMAP 前，圖樣由筆刷私有。發布後同一物件移入 bitmaps，兩個入口共用像素。
    std::map<std::uint64_t,GuiBitmap> brush_patterns;
    std::map<std::uint64_t,std::uint64_t> brush_bitmap_handles;
    static constexpr std::uint32_t bitmap_pattern_usage=UINT32_MAX;
    // 第一欄為 DIB 的 iUsage 或 bitmap_pattern_usage，第二欄為 GetObject 所見的原始來源。
    std::map<std::uint64_t,std::array<std::uint64_t,2>> brush_pattern_descriptions;
    const GuiBitmap* brush_pattern(std::uint64_t brush) const {
        if(const auto item=brush_patterns.find(brush);item!=brush_patterns.end())return &item->second;
        const auto published=brush_bitmap_handles.find(brush);
        return published==brush_bitmap_handles.end()?nullptr:&bitmaps.at(published->second);
    }
    bool brush_owns_bitmap(std::uint64_t bitmap) const {
        return std::any_of(brush_bitmap_handles.begin(),brush_bitmap_handles.end(),
                           [bitmap](const auto& entry){return entry.second==bitmap;});
    }
    std::uint32_t brush_pattern_usage(std::uint64_t brush) const {
        const auto item=brush_pattern_descriptions.find(brush);
        return item==brush_pattern_descriptions.end()?bitmap_pattern_usage:static_cast<std::uint32_t>(item->second[0]);
    }
    std::map<std::uint64_t,std::vector<std::uint8_t>> color_spaces;           // CreateColorSpace 的 LOGCOLORSPACEW（檔名以 UTF-16 保存）
    std::uint64_t default_color_space{};
    std::map<std::uint64_t, std::uint32_t> pens;
    struct PenDefinition {
        std::uint32_t style{},width{},brush_style{},count{};
        std::uint64_t client_hatch{},pattern_brush{};
        std::array<std::uint32_t,16> entries{};
        bool extended{};
        bool operator==(const PenDefinition&) const = default;
    };
    std::map<std::uint64_t,PenDefinition> pen_definitions;
    std::map<std::uint64_t,std::int32_t> pen_widths,brush_hatches;
    std::vector<GuiMessage> queue;
    std::set<std::uint64_t> message_threads;
    std::set<std::uint64_t> exiting_message_threads;
    // Shell 登記的 Program Manager／工作管理員視窗，以及舊式 IME（WINNLSEnableIME）的啟用狀態。
    bool legacy_ime_enabled{true};
    std::uint64_t next_window{0x10000}, next_object{0xc000}, next_atom{0xc000}, next_input_order{1};
    std::uint64_t dispatched{}, paints{}, destroyed{};
    std::map<std::uint64_t,GuiSocketWatch> socket_watches{};
    std::map<std::uint64_t,GuiMouseTracking> mouse_tracking;
    std::map<std::uint64_t,GuiDragDetection> drag_detections;
    std::map<std::uint64_t,GuiMouseInput> mouse_inputs;
    std::map<std::uint64_t,GuiMoveSize> move_sizes;
    std::uint64_t capture_generation{},escape_presses{};
    std::map<std::uint64_t,OleDragOperation> ole_drags;
    std::map<std::uint32_t,std::uint64_t> ole_drag_cursors;
    std::int32_t mouse_drag_width{4},mouse_drag_height{4};
    std::uint32_t mouse_hover_width{4},mouse_hover_height{4},mouse_hover_time{400};
    // SPI_GET／SETSCREENSAVEACTIVE、TIMEOUT、SECURE；沙箱不執行螢幕保護程式（SPI_GETSCREENSAVERRUNNING 永遠 FALSE）。
    std::uint32_t screen_save_timeout{600};bool screen_save_active{},screen_save_secure{};
    std::array<std::uint32_t,4> minimized_metrics{154,0,0,8}; // 寬度、水平與垂直間距、排列旗標。
    bool drag_full_windows{true},minimize_animation{true};
    std::uint64_t ui_preferences{0x1280000010ULL}; // UserPreferencesMask 的預設位元。
    bool font_smoothing{true};
    bool ghosting_disabled{};
    std::uint32_t font_smoothing_type{2},font_smoothing_contrast{1400},font_smoothing_orientation{1};
    std::array<std::uint8_t,256> async_keyboard{};
    std::array<std::uint8_t,256> input_keyboard{},injected_keys{},injected_di_keys{};
    std::array<std::uint8_t,8> injected_di_buttons{};
    std::vector<GuiHotKey> hotkeys;
    std::map<std::uint64_t,GuiKeyboardTranslation> keyboard_translation;
    std::uint64_t last_input_ticks{};
    std::map<std::uint64_t,GuiCaret> carets;
    std::map<std::uint64_t,GuiMouseClick> mouse_clicks;
    std::uint64_t caret_generation{},cursor{0xd000+32512};
    std::uint64_t cursor_animation_start{};std::uint32_t cursor_animation_step{};
    std::map<std::uint32_t,GuiIcon> system_cursors{}; // SetSystemCursor 取代的系統游標（OCR_*）；SPI_SETCURSORS 還原。
    std::map<std::pair<std::uint64_t,std::uint32_t>,std::uint64_t> cursor_frames{}; // GetCursorFrameInfo 的幀控制代碼（共用；原游標銷毀時回收）。
    std::vector<std::array<std::int64_t,4>> mouse_move_points{}; // GetMouseMovePointsEx：最近 64 筆 {x, y, time, extra}，新的在後。
    std::int32_t cursor_count{};
    std::uint64_t focus{}, active{}, capture{}, next_item{0x200000}, desktop{0x100};
    KeyVersionedMap<std::uint64_t,std::uint64_t> dc_objects{};
    std::map<std::uint64_t,std::vector<GuiDc>> saved_contexts;
    KeyVersionedMap<std::uint64_t,GuiDc> contexts{};
    std::map<std::uint64_t,GuiGrayString> gray_strings;
    std::map<std::uint64_t,GuiBitmap> bitmaps{};
    std::map<std::uint64_t,GuiIcon> icons{};
    GuiIcon default_application_icon{};bool application_icon_loaded{};
    std::map<std::uint64_t,GuiImageList> image_lists{};
    std::uint64_t shell_large_image_list{},shell_small_image_list{};
    // SHGetImageList 的其他尺寸（48、256 等）：與大小清單共用同一組索引。
    std::map<std::uint32_t,std::uint64_t> shell_sized_image_lists{};
    // SHGetImageList 已替 shell 保留一個 IImageList 參考的清單（應用程式 Release 不會銷毀系統影像清單）。
    std::set<std::uint64_t> shell_pinned_image_lists{};
    // OleSetMenuDescriptor：框架視窗 → 目前開啟的頂層選單是否屬於就地啟動的物件。
    std::map<std::uint64_t,bool> ole_menu_object{};
    // Shell_GetCachedImageIndex：「小寫路徑|索引」→ 系統影像清單索引；SHCreateFileExtractIconW 的 IExtractIconW 物件。
    std::map<std::u16string,std::uint32_t> shell_cached_icons;
    // configurable：SHCreateDefaultExtractIcon 的物件，IDefaultExtractIconInit 在物件位址、IExtractIconW 在其後一個指標；
    // icons 依序為一般、開啟（GIL_OPENICON）、捷徑（GIL_FORSHORTCUT）、SetKey 機碼的 DefaultIcon、預設（SetDefaultIcon），flags 為 SetFlags 的 GIL_*。
    struct ShellExtractIcon {std::u16string path;std::uint32_t attributes{},references{1};
        bool configurable{};std::uint32_t flags{};std::array<std::optional<std::pair<std::u16string,std::int32_t>>,5> icons{};
        bool operator==(const ShellExtractIcon&) const = default;};
    std::map<std::uint64_t,ShellExtractIcon> shell_extract_icons;std::uint64_t shell_extract_icon_vtable{},shell_default_extract_icon_vtable{};
    std::map<std::uint64_t,std::vector<std::array<std::uint16_t,3>>> accelerators{};
    std::map<GuiTimerKey,GuiTimer> timers{};
    std::uint64_t timer_deadline(std::uint64_t earliest,std::uint64_t tolerance,GuiTimerKey ignored)const {
        if(!tolerance)return earliest;
        const auto latest=tolerance>UINT64_MAX-earliest?UINT64_MAX:earliest+tolerance;
        auto result=latest;bool found=false;
        for(const auto& [key,timer]:timers)if(key!=ignored && timer.deadline>=earliest && timer.deadline<=result){result=timer.deadline;found=true;}
        return found?result:earliest;
    }
    std::map<std::uint64_t,std::vector<GuiMenuItem>> menus{};
    std::map<std::uint64_t,GuiMenuInfo> menu_info{};
    std::map<std::uint64_t,std::uint64_t> system_menus{};
    std::map<std::uint64_t,GuiMenuTrack> menu_tracks{};
    std::map<std::uint64_t,GuiSentMessage> sent_messages{};
    std::map<std::uint64_t,std::vector<GuiMessage>> clipboard_notifications;
    std::vector<GuiSendCallback> send_callbacks{};
    std::map<std::uint64_t,GuiAsyncSend> async_sends{};
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::uint64_t> message_wait_deadlines{};
    std::map<std::pair<std::uint64_t,std::uint32_t>,std::array<std::uint8_t,28>> scroll_info{};
    // EnableScrollBar 的 ESB_* 箭頭停用狀態，鍵與 scroll_info 相同（視窗、SB_HORZ／SB_VERT／SB_CTL）。
    std::map<std::pair<std::uint64_t,std::uint32_t>,std::uint32_t> scroll_arrows{};
    // msctls_netaddress 視窗的 NCM_SETALLOWTYPE 類型遮罩（預設 NET_STRING_ANY_ADDRESS）。
    std::map<std::uint64_t,std::uint32_t> net_address_types{};
    std::map<std::uint64_t,GuiMdiMove> mdi_moves{};
    std::optional<std::array<std::int32_t,4>> cursor_clip;
    std::set<std::pair<std::uint64_t,std::uint64_t>> input_attachments;
    std::map<std::uint64_t,std::vector<std::uint8_t>> fonts{};
    std::map<std::uint64_t,std::vector<NativeFontFace>> memory_fonts;
    std::map<std::pair<std::string,std::uint32_t>,std::vector<std::uint64_t>> file_fonts;
    // GetFontRealizationInfo 的實現 ID（索引＋1）→ face；GetFontFileData 使用的 sfnt 於首次查詢時建立。
    struct RealizedFont {NativeFontFace face;NativeFontBytes file;bool operator==(const RealizedFont&)const=default;};
    std::vector<RealizedFont> realized_fonts;std::uint32_t font_cache_number{};
    std::uint32_t display_uniqueness{1}; // GdiEntry13（DdQueryDisplaySettingsUniqueness）：顯示模式每變更一次加一。
    std::uint16_t comctl_mui_language{}; // InitMUILanguage／GetMUILanguage（LANG_NEUTRAL 起始）。
    std::uint32_t orientation_preference{}; // SetDisplayAutoRotationPreferences（ORIENTATION_PREFERENCE_NONE 起始）。
    std::map<std::uint64_t,GuiMruList> mru_lists{};
    GuiImageDrag image_drag{};
    // HIMAGELIST_QueryInterface 的 IImageList 包裝：每個清單一個 COM 物件（客體記憶體只存 vtable 指標）；references 含建立者的參照，
    // ImageList_Destroy 只釋放建立者那一份，最後一個 Release 才銷毀清單。
    struct ImageListCom {
        std::uint64_t object{},callback{};
        std::uint32_t references{};
        bool extended{};
        bool operator==(const ImageListCom&) const = default;
    };
    std::map<std::uint64_t,ImageListCom> image_list_com{};std::uint64_t image_list_vtable{};
    bool eudc_enabled{true};
    std::map<std::uint64_t,std::shared_ptr<const void>> font_natives;
    std::map<std::uint64_t,std::uint32_t> com_initializations{};
    // CoLockObjectExternal 的外部強鎖計數；第一次鎖定 AddRef，最後解鎖 Release。
    std::map<std::uint64_t,std::uint32_t> com_external_locks{};
    // uxtheme 緩衝繪製：記憶體 DC 承接繪製，EndBufferedPaint 依 BLENDFUNCTION 或 SRCCOPY 寫回目標。
    struct BufferedPaint {std::uint64_t target{},dc{},bitmap{},previous{},bits{};std::array<std::int32_t,4> rect{},exclude{};std::uint32_t format{},blend{};bool excluded{},blended{};bool operator==(const BufferedPaint&)const=default;};
    std::map<std::uint64_t,BufferedPaint> buffered_paints{};std::uint32_t buffered_paint_inits{};
    // uxtheme 緩衝動畫：from／to 兩個緩衝；EndBufferedAnimation 後依時間在 BufferedPaintRenderAnimation 混合兩者，結束時畫 to 並釋放。
    struct BufferedAnimation {std::uint64_t window{},target{};BufferedPaint from{},to{};std::uint32_t style{},duration{};std::uint64_t started{};bool has_from{},running{};bool operator==(const BufferedAnimation&)const=default;};
    std::map<std::uint64_t,BufferedAnimation> buffered_animations{};
    // D3DKMT 配接器 handle（同一個虛擬顯示配接器可被開啟多次）。
    std::set<std::uint64_t> directdraw_objects;
    std::set<std::uint32_t> kmt_adapters{};std::uint32_t next_kmt_adapter{0x40000040U};
    // D3DKMT 裝置：所屬介面卡與佇列上限；VidPn 來源 0 的擁有者裝置與擁有類型（D3DKMT_VIDPNSOURCEOWNER_TYPE）。
    struct KmtOffer {std::uint32_t priority{},flags{};bool backed{};bool operator==(const KmtOffer&)const=default;};
    struct KmtHardwareQueue {
        std::shared_ptr<void> native;
        std::uint64_t mapping{};
        std::uint32_t progress{},flags{};
        bool operator==(const KmtHardwareQueue&)const=default;
    };
    struct KmtContext {
        std::shared_ptr<void> native;
        std::uint64_t mapping{},mapping_size{};
        bool hardware{},in_process_priority{};
        std::int32_t scheduling_priority{};
        std::map<std::uint32_t,KmtHardwareQueue> queues{};
        bool operator==(const KmtContext&)const=default;
    };
    struct KmtDevice {
        std::uint32_t adapter{},present_limit{},flip_limit{};
        std::map<std::uint64_t,KmtOffer> offers{};
        std::map<std::uint32_t,KmtContext> contexts{};
        std::shared_ptr<std::atomic<bool>> gpu_failed{};
        struct Residency {
            std::shared_ptr<const KmtResidentPages> pages;
            std::uint32_t references{};
            bool operator==(const Residency&)const=default;
        };
        std::map<std::uint64_t,Residency> residency{};
        bool operator==(const KmtDevice&)const=default;
    };
    std::uint32_t system_palette_use{1}; // SYSPAL_STATIC
    std::map<std::uint32_t,KmtDevice> kmt_devices{};std::uint32_t next_kmt_device{0x40000c00U},kmt_vidpn_owner{},kmt_vidpn_owner_type{};
    // D3DKMT 同步物件與 keyed mutex（windows_d3dkmt_sync.cpp）：本機 handle 與共用 handle 都指向物件編號；CPU 等待者在條件成立時設定事件。
    struct KmtPagingQueue {std::uint32_t device{},sync{};std::int32_t priority{};bool operator==(const KmtPagingQueue&)const=default;};
    std::map<std::uint32_t,KmtPagingQueue> kmt_paging_queues;
    struct KmtSync {
        std::uint32_t type{},device{};
        std::uint64_t value{},maximum{},cpu_address{};
        std::shared_ptr<SharedEvent> notification;
        std::shared_ptr<void> backing;
        bool queue_owned{},closed{};
        unsigned gpu_refs{};
        std::map<std::uint32_t,std::uint32_t> alias_devices;
        std::uint64_t gpu_address{};
        std::uint64_t* mapped_value{};
        void set_value(std::uint64_t next){
            value=next;
            if(mapped_value)std::atomic_ref(*mapped_value).store(next,std::memory_order_release);
        }
        std::uint32_t handle_device(std::uint32_t handle)const{
            const auto it=alias_devices.find(handle);return it==alias_devices.end()?device:it->second;
        }
        bool operator==(const KmtSync&)const=default;
    };
    struct KmtMutex {std::uint64_t key{},fence{};bool owned{};std::uint32_t owner{};std::vector<std::uint8_t> private_data;bool operator==(const KmtMutex&)const=default;};
    struct KmtWaiter {
        std::vector<std::pair<std::uint64_t,std::uint64_t>> targets;
        bool any{};
        std::uint64_t mutex{},key{},event{};
        std::shared_ptr<SharedEvent> notification;
        KmtQueuePacket packet;
        std::vector<std::uint32_t> queues;
        std::shared_ptr<std::atomic<bool>> gpu_failed;
        bool signal{},rewind{},paging_update{};
        bool operator==(const KmtWaiter&)const=default;
    };
    std::map<std::uint64_t,KmtSync> kmt_sync_objects{};std::map<std::uint32_t,std::uint64_t> kmt_sync_handles{},kmt_sync_shared{};
    std::map<std::uint64_t,KmtMutex> kmt_mutexes{};std::map<std::uint32_t,std::uint64_t> kmt_mutex_handles{},kmt_mutex_shared{};
    std::vector<KmtWaiter> kmt_waiters{};std::uint64_t next_kmt_object{1};std::uint32_t next_kmt_sync{0x40100000U};
    // D3DKMT 配置與資源（windows_d3dkmt_resource.cpp）：配置屬於裝置並可歸入資源；資源保存執行階段、資源與各配置的驅動私有資料。
    // 本機資源 handle → {裝置, 資源物件}；hGlobalShare → 資源物件。全部本機 handle 關閉時資源與其全域共用 handle 一併釋放。
    // 資源的各配置以 allocation_ids 識別；建立者銷毀配置時一併移出資源，開啟者的配置 handle 只是本機參考。
    struct KmtBacking {
        std::uint64_t address{},size{};
        std::shared_ptr<const RetainedFileMapping> section;
        std::shared_ptr<const KmtResidentPages> resource_pin;
        bool repurposed{},decommitted{};
        KmtAllocationPlacement placement;
        std::shared_ptr<GpuVaAllocation> gpu_va_allocation;
        bool operator==(const KmtBacking&)const=default;
    };
    struct KmtResource {std::vector<std::uint8_t> runtime_data,driver_data;std::vector<std::vector<std::uint8_t>> allocations;std::vector<std::uint64_t> allocation_ids;std::map<std::uint64_t,std::shared_ptr<KmtBacking>> backings;std::map<std::uint64_t,std::uint32_t> priorities;bool shared{};bool operator==(const KmtResource&)const=default;};
    struct KmtAllocation {
        std::uint32_t device{};std::uint64_t resource{};std::vector<std::uint8_t> driver_data;
        std::uint64_t entry{};bool owner{};std::uint32_t priority{0x78000000U};std::shared_ptr<KmtBacking> backing{};
        std::uint32_t locks{},lock_flags{};
        std::array<std::uint64_t,2> section_views{}; // 唯讀與可寫映射，最後一次解鎖時釋放。
        bool operator==(const KmtAllocation&)const=default;
    };
    struct KmtResourceHandle {
        std::uint32_t device{},pins{};
        std::uint64_t object{};
        bool operator==(const KmtResourceHandle&)const=default;
    };
    std::map<std::uint64_t,KmtResource> kmt_resources{};
    std::map<std::uint32_t,KmtResourceHandle> kmt_resource_handles{};
    std::map<std::uint32_t,std::uint64_t> kmt_resource_shared{};std::map<std::uint32_t,KmtAllocation> kmt_allocations{};
    std::uint64_t com_main_sta{}; // 依首次 STA 初始化順序識別，非依 thread ID 排序。
    std::map<std::uint64_t,std::uint64_t> com_message_filters{};
    std::map<std::uint64_t,GuiCommonDialog> common_dialogs{};
    std::map<std::uint64_t,GuiShellBrowse> shell_browsers{};
    std::map<std::uint64_t,GuiShellOpenWith> shell_open_with;
    std::map<std::uint64_t,GuiAppBar> appbars;
    std::optional<std::array<std::int32_t,4>> appbar_native_area;
    std::optional<shell::Dock> appbar_native_dock;
    bool appbar_fullscreen{};
    std::map<std::uint64_t,std::u16string> shell_pidls{};
    struct ShellRegistration {
        std::uint64_t window{};std::uint32_t sources{},events{},message{};
        std::u16string root;bool recursive{};
        bool operator==(const ShellRegistration&)const=default;
    };
    struct ShellDelivery {
        std::uint32_t registration{},event{},message{};
        std::uint64_t window{},thread{},array{};
        std::vector<std::uint64_t> allocations;
        bool shared{},consumed{};unsigned active{},locks{};
        bool operator==(const ShellDelivery&)const=default;
    };
    std::uint32_t next_shell_registration{1};
    std::map<std::uint32_t,ShellRegistration> shell_registrations, pending_shell_registrations;
    std::map<std::pair<std::u16string,bool>,std::uint32_t> shell_watch_suspensions;
    std::map<std::uint64_t,ShellDelivery> shell_deliveries;
    std::map<std::uint64_t,std::uint64_t> shell_locks;
    std::uint32_t common_dialog_error{};
    std::map<std::uint64_t,GuiGlobalMemory> global_memory{};
    struct DragInsertion {
        std::uint64_t parent{};
        std::int32_t x{},y{};
        GuiRect bounds{};
        std::shared_ptr<RasterSurface> target,background;
        bool operator==(const DragInsertion&)const=default;
    };
    std::set<std::uint64_t> drag_lists{};
    std::map<std::uint64_t,DragInsertion> drag_insertions{};
    std::array<std::int32_t,2> pointer_position{};
    std::map<std::uint64_t,GuiControlNotification> control_notifications{};
    std::vector<std::uint64_t> control_notification_buffers{};
    struct PowerRegistration {
        std::uint64_t window{};std::array<std::uint8_t,16> guid{};
        std::optional<std::uint32_t> last;
        bool operator==(const PowerRegistration&)const=default;
    };
    struct PowerDelivery {
        std::uint64_t registration{},window{};
        bool operator==(const PowerDelivery&)const=default;
    };
    std::map<std::uint64_t,PowerRegistration> power_registrations;
    std::map<std::uint64_t,PowerDelivery> power_deliveries;
    std::vector<std::uint64_t> power_notification_buffers;
    std::map<std::uint64_t,std::uint32_t> ole_initializations{};
    std::map<std::uint64_t,GuiDropTarget> drop_targets{};
    std::map<std::uint64_t,GuiControlOperation> control_operations{};
    bool operator==(const GuiState&) const = default;
};
struct GuiDisplayMode {
    std::uint32_t width{},height{},refresh_numerator{},refresh_denominator{1};
    // DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE；縮放為 DXGI_MODE_SCALING_UNSPECIFIED：未要求 DXGI_ENUM_MODES_SCALING 的列舉不含縮放變體，
    // 依解析度與更新率分組的程式（RE Engine 的顯示模式清單）不接受「置中」標記的模式。
    std::uint32_t scanline{1},scaling{0};
    std::uint64_t native_id{};
    bool operator==(const GuiDisplayMode&) const = default;
};
// 一台顯示器：rect／work 為 left, top, right, bottom，採 Windows 虛擬桌面座標（主螢幕左上為原點、y 向下）。
struct GuiMonitor {
    std::array<std::int32_t,4> rect{},work{};
    bool primary{};
    std::uint32_t refresh{60};
    bool operator==(const GuiMonitor&) const = default;
};
class NativeGui {
public:
    virtual ~NativeGui() = default;
    virtual void create(std::uint64_t handle, const GuiWindow& window) = 0;
    virtual void show(std::uint64_t handle, bool visible) = 0;
    virtual void reorder(std::uint64_t,std::uint64_t) {}
    virtual void activate(std::uint64_t) {}
    virtual void focus(std::uint64_t) {}
    // UIA provider 事件對應原生輔助使用通知；未提供的 backend 明確回報 false。
    virtual bool accessibility_event(std::uint64_t,std::uint32_t,std::uint32_t) {return false;}
    // UIA notification 對應的朗讀公告；important=true 代表 NotificationProcessing_Important*。
    virtual bool accessibility_announcement(std::uint64_t,std::u16string_view,bool) {return false;}
    // 螢幕排列、解析度或工作區變更的世代；後端收到宿主的螢幕參數變更通知時遞增，螢幕／工作區快取據此立即失效。
    virtual std::uint64_t display_generation(){return 0;}
    virtual std::array<std::int32_t,4> work_area(){return {0,0,1440,900};}
    virtual std::array<std::int32_t,4> screen_area(){return {0,0,1440,900};}
    // 第一筆為主螢幕；預設只回報 screen_area／work_area（work_area 為 x, y, 寬, 高）。
    virtual std::vector<GuiMonitor> monitors(){
        const auto screen=screen_area(),work=work_area();
        return {GuiMonitor{screen,{work[0],work[1],work[0]+work[2],work[1]+work[3]},true}};
    }
    virtual std::vector<GuiDisplayMode> display_modes(){return {};}
    virtual std::optional<GuiDisplayMode> current_display_mode(){return {};}
    // 模式變更限定目前程序；離開全螢幕、銷毀視窗或 backend 時恢復原模式。
    virtual bool display_fullscreen(std::uint64_t,bool,const std::optional<GuiDisplayMode>& = {}){return false;}
    // 本程序以 ChangeDisplaySettings 選定的桌面大小。小於實際桌面時不切換實體顯示器，由後端把視窗依比例放大；等於實際桌面即恢復原狀。
    virtual void desktop_size(std::uint32_t,std::uint32_t) {}
    virtual std::optional<shell::Dock> shell_dock(){return {};}
    virtual std::uint32_t shell_reveal(std::span<const std::shared_ptr<HostFile>>,std::uint32_t){return 50;}
    virtual std::vector<shell::Application> shell_applications(const std::shared_ptr<HostFile>&,std::string_view){return {};}
    virtual std::uint32_t shell_open(const std::shared_ptr<HostFile>&,std::string_view,const shell::Application&){return 50;}
    virtual std::optional<shell::Application> shell_default_application(const std::shared_ptr<HostFile>&,std::string_view){return {};}
    virtual bool set_opacity(std::uint64_t,std::uint8_t) {return false;}
    // 頂層視窗暫緩揭露：hold 只在原生視窗尚未顯示時生效，之後以透明顯示到釋放為止；回傳是否改變狀態。
    virtual bool hold_reveal(std::uint64_t,bool) {return false;}
    // SWP_NOACTIVATE／SW_SHOWNA 等不啟用的顯示：只排入前景，不取得宿主焦點。
    virtual void show_inactive(std::uint64_t handle) {show(handle,true);}
    // 顯示狀態仍為可見，但宿主目前不呈現（所在的 macOS 桌面不是使用中的桌面、應用程式已隱藏，或持續被完全蓋住）的頂層視窗。
    // 只在宿主通知可見性變更後回傳一次完整清單；沒有變更時回傳 nullopt。
    virtual std::optional<std::vector<std::uint64_t>> cloaked_windows() {return std::nullopt;}
    // 自動化測試的視窗在隱藏桌面仍須持續繪製：本程序查詢可見性時一律視為可見，清單只供其他程序判斷遮蔽。
    virtual bool renders_while_hidden() const {return false;}
    // 內容完全透明的頂層視窗不接收滑鼠，點擊交給下方視窗（同 Windows 分層視窗 alpha 為 0 的像素）。
    virtual void set_input_transparent(std::uint64_t,bool) {}
    virtual bool set_region(std::uint64_t,const std::optional<GuiRegion>&) {return false;}
    virtual void present(std::uint64_t handle, const GuiWindow& window) = 0;
    virtual void destroy(std::uint64_t handle) = 0;
    virtual std::vector<GuiMessage> poll(bool wait) = 0;
    virtual bool input_active() const {return true;}
    virtual bool status_icons(const std::map<std::uint64_t,desktop::Icon>&) {return false;}
    virtual std::uint32_t help(const NativeHelpRequest&) {return 50;}
    virtual bool status_focus(std::uint64_t) {return false;}
    virtual bool attention(std::uint64_t,bool,bool) {return false;}
    virtual std::optional<std::uint32_t> notification_state() const {return {};}
    virtual bool ime_mark(std::uint64_t,const GuiImeData&,std::array<std::int32_t,2>) {return false;}
    virtual bool ime_convert(std::uint64_t) {return false;}
    virtual void raw_input_policy(bool,bool,bool) {}
    virtual std::vector<GuiMessage> poll_for(std::uint64_t nanoseconds) {return poll(nanoseconds!=0);}
    // 其他宿主執行緒可呼叫 interrupt_wait() 讓正在 poll_for 阻塞的 GUI 執行緒提早返回（只投遞不交給客體的喚醒事件）；
    // 不支援的後端回傳 false，呼叫端維持原本的短輪詢。
    virtual bool supports_interrupt_wait() const noexcept {return false;}
    virtual void interrupt_wait() noexcept {}
    // 不持服務狀態鎖時先向宿主抽取事件；之後第一次 poll_for(0) 直接回傳已抽到的事件，不再進宿主事件迴圈。
    virtual void prefetch_events() {}
    virtual std::optional<GuiFontMetrics> font_metrics(const GuiFont&) {return std::nullopt;}
    virtual std::optional<std::int32_t> text_width(const GuiFont&,const std::u16string&) {return std::nullopt;}
    virtual std::optional<std::vector<std::int32_t>> text_advances(const GuiFont&,const std::u16string&) {return std::nullopt;}
    virtual std::vector<std::u16string> font_families(bool) {return {};}
    virtual std::optional<std::u16string> clipboard_text() {return std::nullopt;}
    virtual bool set_clipboard_text(const std::u16string&) {return false;}
    virtual std::optional<std::uint64_t> clipboard_sequence() {return std::nullopt;}
    virtual bool clear_clipboard() {return false;}
    virtual std::optional<std::array<std::int32_t,2>> cursor_position() {return std::nullopt;}
    virtual bool set_cursor_position(std::int32_t,std::int32_t) {return false;}
    virtual bool set_cursor(const GuiIcon*,bool) {return false;}
    virtual std::optional<bool> physical_key_state(unsigned) {return std::nullopt;}
    virtual std::optional<std::uint64_t> input_idle_milliseconds() {return std::nullopt;}
    virtual std::optional<GuiMenuSelection> popup_menu(std::uint64_t,const std::vector<GuiPopupItem>&,std::int32_t,std::int32_t,std::uint32_t) {return std::nullopt;}
    // 主執行緒的原生追蹤迴圈每次閒置借用客體訊息泵；false 立即取消追蹤。
    virtual std::optional<GuiMenuSelection> popup_menu(std::uint64_t owner,const std::vector<GuiPopupItem>& items,std::int32_t x,std::int32_t y,std::uint32_t flags,const std::function<bool()>& idle) {
        (void)idle;return popup_menu(owner,items,x,y,flags);
    }
    // 子選單即將顯示／已隱藏時同步通知客體；false 取消整個追蹤。
    virtual std::optional<GuiMenuSelection> popup_menu(std::uint64_t owner,const std::vector<GuiPopupItem>& items,std::int32_t x,std::int32_t y,std::uint32_t flags,const std::function<bool()>& idle,const std::function<bool(std::uint64_t,std::uint32_t,bool)>& popup) {
        (void)popup;return popup_menu(owner,items,x,y,flags,idle);
    }
    // 高亮通知可同步改變選單狀態；false 表示客體取消或項目已失效。
    virtual std::optional<GuiMenuSelection> popup_menu(std::uint64_t owner,const std::vector<GuiPopupItem>& items,std::int32_t x,std::int32_t y,std::uint32_t flags,const std::function<bool()>& idle,const std::function<bool(std::uint64_t,std::uint32_t,bool)>& popup,const std::function<bool(const GuiMenuHighlight&)>& highlight,const GuiPopupPlacement* =nullptr) {
        (void)highlight;return popup_menu(owner,items,x,y,flags,idle,popup);
    }
    virtual void graphics_text(std::uint64_t,const GuiDraw&) {}
    virtual std::optional<GuiThemeMetrics> theme_metrics(std::u16string_view,std::int32_t,std::int32_t,std::uint32_t,std::array<std::int32_t,2>) {return {};}
    virtual std::optional<GuiBitmap> theme_background(std::u16string_view,std::int32_t,std::int32_t,std::uint32_t,std::array<std::int32_t,2>) {return {};}
    virtual std::optional<GuiBitmap> capture_client(std::uint64_t) {return {}; }
    virtual void graphics_surface(std::uint64_t,std::shared_ptr<RasterSurface>) {}
    virtual void* graphics_view(std::uint64_t) {return nullptr;}
    virtual std::optional<std::array<std::uint16_t,768>> gamma_ramp(){return {};}
    virtual bool set_gamma_ramp(std::span<const std::uint16_t,768>){return false;}
    virtual void beep() {}
    virtual void set_menu(std::uint64_t,const std::vector<GuiPopupItem>&) {}
    // 以客體 client 原點為基準的原生選單列／項目矩形；index=-1 表示整列。
    virtual std::optional<std::array<std::int32_t,4>> menu_rectangle(std::uint64_t,std::int32_t) {return std::nullopt;}
    virtual std::optional<std::uint32_t> text_line_count(std::uint64_t) { return std::nullopt; }
    // 嵌入式網頁檢視（WebView2 對應原生網頁引擎）：id 由服務層配置，矩形為父視窗 client 座標。
    // 無原生後端時 create 回傳 false，其餘呼叫不產生作用。command：0 重新載入、1 停止、2 上一頁、3 下一頁。
    virtual bool webview_create(std::uint64_t,std::uint64_t) {return false;}
    virtual void webview_destroy(std::uint64_t) {}
    virtual std::optional<std::array<std::int32_t,2>> list_hit_test(std::uint64_t,std::int32_t,std::int32_t){return {};}
    // 自繪清單（LVS_OWNERDRAWFIXED）：目前可見的列範圍［first,last），以及指定列在控制項客戶區的矩形（左、上、右、下）。
    virtual std::optional<std::array<std::int32_t,2>> list_visible_rows(std::uint64_t){return {};}
    virtual std::optional<std::array<std::int32_t,4>> list_row_rect(std::uint64_t,std::int32_t){return {};}
    virtual bool webview_loading(std::uint64_t) {return false;}
    virtual void webview_visible(std::uint64_t,bool) {}
    virtual void webview_bounds(std::uint64_t,const std::array<std::int32_t,4>&) {}
    virtual void webview_zoom(std::uint64_t,double) {}
    virtual void webview_focus(std::uint64_t) {}
    virtual void webview_navigate(std::uint64_t,const std::u16string&) {}
    virtual void webview_load_html(std::uint64_t,const std::u16string&) {}
    virtual void webview_command(std::uint64_t,unsigned) {}
    virtual void webview_script(std::uint64_t,const std::u16string&) {}
    virtual void webview_user_script(std::uint64_t,const std::u16string&) {}
    virtual void webview_post_message(std::uint64_t,const std::u16string&,bool) {}
    // 頁面以 window.webkit.messageHandlers.x64arm.postMessage(字串) 送回的訊息成為 0x10043 事件（window＝檢視 id、text＝字串）；
    // res: 與 x64arm-file: 網址的請求成為 0x10045 事件（window＝檢視 id、wparam＝請求序號、text＝網址），
    // 服務層以 webview_resource_reply 回覆（status 為 HTTP 狀態碼）；請求已停止或檢視已銷毀時忽略。
    virtual void webview_resource_reply(std::uint64_t,std::uint64_t,std::uint32_t,const std::u16string&,const std::vector<std::uint8_t>&) {}
    // 頁面 alert／confirm／prompt（0x10046 事件）的回覆：ok＝確定，text＝prompt 輸入內容。
    virtual void webview_dialog_reply(std::uint64_t,std::uint64_t,bool,const std::u16string&) {}
    // UTF-16 的行首／行末索引，不含 CRLF；軟換行與實際原生文字排版共用。
    virtual std::optional<std::vector<std::array<std::uint32_t,2>>> text_line_ranges(std::uint64_t) {return std::nullopt;}
    virtual bool reset_gamma_ramp() {return false;}
    virtual bool adjust_fullscreen_gamma(const struct DisplayGammaAdjustment&) {return false;}
    virtual void list_set_top_row(std::uint64_t,std::int32_t) {}
    // HMONITOR 從 1 起算；未連接回傳空值。合成螢幕在其存在期間可繪製。
    virtual std::optional<bool> monitor_awake(std::uint64_t monitor) {
        if(!monitor || monitor>monitors().size())return std::nullopt;
        return true;
    }
    // 桌面通知圖示的客體螢幕矩形（左、上、右、下）。未呈現的圖示沒有矩形。
    virtual std::optional<std::array<std::int32_t,4>> status_icon_rectangle(std::uint64_t)const{return {};}
};
GuiFont gui_font(const GuiState&,std::uint64_t font_handle);
// 字型字元集對應的 ANSI 碼頁（windows_fonts.cpp）；SYMBOL_CHARSET 回 0，代表位元組直接對應字碼。
// Windows NT 的 user32 對高 16 位元為 0 的 HWND 只以低 16 位元（handle 表索引）比對：舊程式以 WORD 保存或傳遞
// （例如 MCI 的 dwCallback）的 HWND 仍指向原視窗。本引擎的視窗 handle 從 0x10000 起算，≤0xFFFF 的值不會是真實視窗；
// 找不到完全相符的視窗時，以低 16 位元唯一相符的現存視窗代替（HWND_BROADCAST 0xFFFF 除外）。
std::uint64_t gui_expand_short_window(const struct GuiState& gui,std::uint64_t handle);
// CreateWindowEx 的 WS_VISIBLE 延到 WM_SIZE／WM_MOVE 之後（預設開啟；X64ARM_CREATE_SHOW_LATE=0 關閉，供對照）。
inline bool gui_create_show_late(){static const bool enabled=[]{const char* value=std::getenv("X64ARM_CREATE_SHOW_LATE");return !value || value[0]!='0';}();return enabled;}
std::uint32_t gdi_charset_code_page(std::uint8_t charset);
// GDI 的 A 版文字（TextOutA、ExtTextOutA 等）：程序 ACP 為 UTF-8 時以 UTF-8 解碼；否則依 DC 字型字元集的碼頁
// （DEFAULT／OEM 為程序 ACP，SYMBOL 逐位元組對應）解碼。sizes 回傳每個 UTF-16 單位對應的來源位元組數（代理字元對的第二單位為 0）。
std::u16string gdi_decode_ansi_text(std::string_view bytes,std::uint8_t charset,std::vector<std::uint8_t>* sizes=nullptr);
std::uint32_t gdi_narrow_character(std::uint32_t code,std::uint8_t charset);
GuiFontMetrics fallback_font_metrics(const GuiFont&);
std::shared_ptr<NativeGui> make_native_gui(const std::filesystem::path& snapshot);
}
