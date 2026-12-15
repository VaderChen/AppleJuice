#include "x64arm/windows_services.hpp"
#include "service_callback_task.hpp"
#include "x64arm/windows_geometry.hpp"
#include "x64arm/unicode.hpp"
#include "builtin_version.hpp"
#include "ansi_codepage.hpp"
#include "oleacc_annotations.hpp"
#include "oleacc_classes.hpp"
#include "uia_identifier_table.hpp"
#include <bit>
#include <algorithm>
#include <exception>
#include <map>
#include <set>
namespace x64arm {
namespace {
// MSAA 角色（ROLE_SYSTEM_*，1～0x40）與狀態位元（STATE_SYSTEM_*）的英文顯示名稱；0 號狀態為 normal。
constexpr std::u16string_view role_names[]{u"",u"title bar",u"menu bar",u"scroll bar",u"grip",u"sound",u"cursor",u"caret",u"alert",u"window",u"client",u"popup menu",u"menu item",
    u"tool tip",u"application",u"document",u"pane",u"chart",u"dialog",u"border",u"grouping",u"separator",u"tool bar",u"status bar",u"table",u"column header",u"row header",
    u"column",u"row",u"cell",u"link",u"help balloon",u"character",u"list",u"list item",u"outline",u"outline item",u"page tab",u"property page",u"indicator",u"graphic",
    u"text",u"editable text",u"push button",u"check box",u"radio button",u"combo box",u"drop down",u"progress bar",u"dial",u"hot key field",u"slider",u"spin box",
    u"diagram",u"animation",u"equation",u"drop down button",u"menu button",u"grid drop down button",u"white space",u"page tab list",u"clock",u"split button",u"IP address",u"outline button"};
constexpr std::u16string_view state_names[]{u"unavailable",u"selected",u"focused",u"pressed",u"checked",u"mixed",u"read only",u"hot tracked",u"default",u"expanded",u"collapsed",
    u"busy",u"floating",u"marqueed",u"animated",u"invisible",u"offscreen",u"sizeable",u"moveable",u"self voicing",u"focusable",u"selectable",u"linked",u"traversed",
    u"multiple selectable",u"extended selectable",u"alert low",u"alert medium",u"alert high",u"protected",u"has popup"};
using Guid=std::array<std::uint8_t,16>;
constexpr Guid accessible_iid{0xe0,0x36,0x87,0x61,0x3d,0x3c,0xcf,0x11,0x81,0x0c,0,0xaa,0,0x38,0x9b,0x71};
constexpr Guid dispatch_iid{0,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},unknown_iid{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr std::uint32_t menu_object=0xfffffffdU,client_object=0xfffffffcU;
constexpr std::uint32_t invalid=0x80070057U,pointer_error=0x80004003U,no_interface=0x80004002U,not_implemented=0x80004001U;
constexpr WindowsServiceDescriptor methods[]{
    {"internal-accessible","IAccessible.QueryInterface",3},{"internal-accessible","IAccessible.AddRef",1},{"internal-accessible","IAccessible.Release",1},
    {"internal-accessible","IAccessible.GetTypeInfoCount",2},{"internal-accessible","IAccessible.GetTypeInfo",4},{"internal-accessible","IAccessible.GetIDsOfNames",6},{"internal-accessible","IAccessible.Invoke",9},
    {"internal-accessible","IAccessible.get_accParent",2},{"internal-accessible","IAccessible.get_accChildCount",2},
    {"internal-accessible","IAccessible.get_accChild",3,0,2},{"internal-accessible","IAccessible.get_accName",3,0,2},{"internal-accessible","IAccessible.get_accValue",3,0,2},
    {"internal-accessible","IAccessible.get_accDescription",3,0,2},{"internal-accessible","IAccessible.get_accRole",3,0,2},{"internal-accessible","IAccessible.get_accState",3,0,2},
    {"internal-accessible","IAccessible.get_accHelp",3,0,2},{"internal-accessible","IAccessible.get_accHelpTopic",4,0,4},{"internal-accessible","IAccessible.get_accKeyboardShortcut",3,0,2},
    {"internal-accessible","IAccessible.get_accFocus",2},{"internal-accessible","IAccessible.get_accSelection",2},{"internal-accessible","IAccessible.get_accDefaultAction",3,0,2},
    {"internal-accessible","IAccessible.accSelect",3,0,4},{"internal-accessible","IAccessible.accLocation",6,0,32},{"internal-accessible","IAccessible.accNavigate",4,0,4},
    {"internal-accessible","IAccessible.accHitTest",4},{"internal-accessible","IAccessible.accDoDefaultAction",2,0,2},{"internal-accessible","IAccessible.put_accName",3,0,2},{"internal-accessible","IAccessible.put_accValue",3,0,2}
};
constexpr Guid enum_variant_iid{4,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr bool accessible_interface(const Guid& iid){
    return iid==accessible_iid || iid==dispatch_iid || iid==unknown_iid || iid==enum_variant_iid || iid==oleacc::identity_iid;
}
constexpr unsigned accessible_offset(const Guid& iid,unsigned unit){
    return iid==oleacc::identity_iid?2U*unit:iid==enum_variant_iid?unit:0U;
}
constexpr WindowsServiceDescriptor enum_methods[]{
    {"internal-accessible","AccEnum.QueryInterface",3},{"internal-accessible","AccEnum.AddRef",1},
    {"internal-accessible","AccEnum.Release",1},{"internal-accessible","AccEnum.Next",4},
    {"internal-accessible","AccEnum.Skip",2},{"internal-accessible","AccEnum.Reset",1},
    {"internal-accessible","AccEnum.Clone",2}
};
constexpr WindowsServiceDescriptor identity_methods[]{
    {"internal-accessible","AccIdentity.QueryInterface",3},{"internal-accessible","AccIdentity.AddRef",1},
    {"internal-accessible","AccIdentity.Release",1},{"internal-accessible","AccIdentity.GetIdentityString",4}
};
constexpr WindowsServiceDescriptor acc_factory_methods[]{
    {"internal-accessible","AccFactory.QueryInterface",3},{"internal-accessible","AccFactory.AddRef",1},
    {"internal-accessible","AccFactory.Release",1},{"internal-accessible","AccFactory.CreateInstance",4},
    {"internal-accessible","AccFactory.LockServer",2}
};
constexpr WindowsServiceDescriptor acc_property_methods[]{
    {"internal-accessible","AccProps.QueryInterface",3},{"internal-accessible","AccProps.AddRef",1},
    {"internal-accessible","AccProps.Release",1},
    {"internal-accessible","AccProps.SetPropValue",5,0,0x18},{"internal-accessible","AccProps.SetPropServer",7},
    {"internal-accessible","AccProps.ClearProps",5},{"internal-accessible","AccProps.SetHwndProp",6,0,0x30},
    {"internal-accessible","AccProps.SetHwndPropStr",6,0,0x10},{"internal-accessible","AccProps.SetHwndPropServer",8},
    {"internal-accessible","AccProps.ClearHwndProps",6},{"internal-accessible","AccProps.ComposeHwndIdentityString",6},
    {"internal-accessible","AccProps.DecomposeHwndIdentityString",6},
    {"internal-accessible","AccProps.SetHmenuProp",5,0,0x18},{"internal-accessible","AccProps.SetHmenuPropStr",5,0,0x8},
    {"internal-accessible","AccProps.SetHmenuPropServer",7},{"internal-accessible","AccProps.ClearHmenuProps",5},
    {"internal-accessible","AccProps.ComposeHmenuIdentityString",5},{"internal-accessible","AccProps.DecomposeHmenuIdentityString",5},
};
struct Object {
    std::uint64_t window{};
    std::uint32_t id{},references{1};
    std::shared_ptr<const std::u16string> proxy_class{};
    std::size_t position{};
};
std::uint32_t client_role(std::u16string_view cls,std::uint32_t style){
    if(cls==u"button"){
        switch(style&15U){
        case 2: case 3: case 5: case 6: return 44; // 核取方塊
        case 4: case 9: return 45; // 選項按鈕
        case 7: return 20; // 群組框
        default: return 43;
        }
    }
    static constexpr std::pair<std::u16string_view,std::uint32_t> roles[]{
        {u"edit",42},{u"static",41},{u"listbox",33},{u"syslistview32",33},
        {u"combobox",46},{u"msctls_statusbar32",23},{u"toolbarwindow32",22},
        {u"systreeview32",35},{u"systabcontrol32",60},{u"msctls_progress32",48},
        {u"msctls_trackbar32",51},{u"msctls_updown32",52},{u"scrollbar",3},
        {u"tooltips_class32",13},{u"msctls_hotkey32",50},{u"sysipaddress32",63}
    };
    for(const auto& [name,role]:roles)if(cls==name)return role;
    return 10; // 一般用戶端區域
}
constexpr Guid uia_simple_iid{0xd1,0x68,0xdd,0xd6,0xfd,0x86,0x32,0x43,0x86,0x66,0x9a,0xbe,0xde,0xa2,0xd2,0x4c};
constexpr WindowsServiceDescriptor uia_methods[]{
    {"internal-accessible","UIA.QueryInterface",3},{"internal-accessible","UIA.AddRef",1},{"internal-accessible","UIA.Release",1},
    {"internal-accessible","UIA.ProviderOptions",2},{"internal-accessible","UIA.GetPatternProvider",3},
    {"internal-accessible","UIA.GetPropertyValue",3},{"internal-accessible","UIA.HostRawElementProvider",2}
};
// HUIANODE（IUnknown）與 IAccessible 轉接的 IRawElementProviderSimple（windows_uia_client.inc）
constexpr WindowsServiceDescriptor uia_node_methods[]{
    {"internal-accessible","UiaNode.QueryInterface",3},{"internal-accessible","UiaNode.AddRef",1},{"internal-accessible","UiaNode.Release",1}
};
// HUIAPATTERNOBJECT 也是 IUnknown 物件（快取陣列以 VT_UNKNOWN 存放，VariantClear／SafeArrayDestroy 經 Release 釋放）
constexpr WindowsServiceDescriptor uia_pattern_methods[]{
    {"internal-accessible","UiaPattern.QueryInterface",3},{"internal-accessible","UiaPattern.AddRef",1},{"internal-accessible","UiaPattern.Release",1}
};
constexpr WindowsServiceDescriptor uia_msaa_methods[]{
    {"internal-accessible","UiaMsaa.QueryInterface",3},{"internal-accessible","UiaMsaa.AddRef",1},{"internal-accessible","UiaMsaa.Release",1},
    {"internal-accessible","UiaMsaa.ProviderOptions",2},{"internal-accessible","UiaMsaa.GetPatternProvider",3,0,0,0x2},
    {"internal-accessible","UiaMsaa.GetPropertyValue",3,0,0,0x2},{"internal-accessible","UiaMsaa.HostRawElementProvider",2}
};
// IAccessible 轉接提供者的 ILegacyIAccessibleProvider（同一物件的第二個介面指標，this 為物件位址＋一個指標寬）
constexpr WindowsServiceDescriptor uia_legacy_methods[]{
    {"internal-accessible","UiaLegacy.QueryInterface",3},{"internal-accessible","UiaLegacy.AddRef",1},{"internal-accessible","UiaLegacy.Release",1},
    {"internal-accessible","UiaLegacy.Select",2,0,0,0x2},{"internal-accessible","UiaLegacy.DoDefaultAction",1},{"internal-accessible","UiaLegacy.SetValue",2},
    {"internal-accessible","UiaLegacy.GetIAccessible",2},{"internal-accessible","UiaLegacy.get_ChildId",2},{"internal-accessible","UiaLegacy.get_Name",2},
    {"internal-accessible","UiaLegacy.get_Value",2},{"internal-accessible","UiaLegacy.get_Description",2},{"internal-accessible","UiaLegacy.get_Role",2},
    {"internal-accessible","UiaLegacy.get_State",2},{"internal-accessible","UiaLegacy.get_Help",2},{"internal-accessible","UiaLegacy.get_KeyboardShortcut",2},
    {"internal-accessible","UiaLegacy.GetSelection",2},{"internal-accessible","UiaLegacy.get_DefaultAction",2}
};
// 控制模式（UIA_*PatternId）的提供者介面 IID，與模式屬性的 getter（介面 vtable 槽位與值型別）；UiaGetPropertyValue 在提供者的
// GetPropertyValue 沒有值時，以 GetPatternProvider 判斷 IsXxxPatternAvailable 並讀取模式屬性。
struct UiaPatternInterface {std::int32_t pattern;Guid iid;};
constexpr UiaPatternInterface uia_pattern_interfaces[]{
    {10001,{0xaf,0x03,0x8b,0xfb,0xdf,0x3b,0xd4,0x48,0xbd,0x36,0x1a,0x65,0x79,0x3b,0xe1,0x68}},
    {10002,{0x80,0x51,0x93,0xc7,0xb3,0x6f,0x01,0x42,0xb1,0x74,0x7d,0xf7,0x3a,0xdb,0xf6,0x4a}},
    {10003,{0xef,0x7a,0xdc,0x36,0xe6,0x33,0x91,0x46,0xaf,0xe1,0x2b,0xe7,0x27,0x4b,0x3d,0x33}},
    {10004,{0x77,0x80,0x8b,0xb3,0xc3,0x1f,0xa5,0x42,0x8c,0xae,0xd4,0x0c,0x22,0x15,0x05,0x5a}},
    {10005,{0xa5,0xd3,0x47,0xd8,0xb0,0xca,0x98,0x4a,0x8c,0x32,0xec,0xb4,0x5c,0x59,0xad,0x24}},
    {10006,{0x87,0x61,0x7d,0xb1,0x07,0x09,0x4b,0x46,0xa1,0x68,0x0e,0xf1,0x7a,0x15,0x72,0xb1}},
    {10007,{0xf1,0x41,0x25,0xd0,0x81,0xfb,0x64,0x4d,0xae,0x32,0xf5,0x20,0xf8,0xa6,0xdb,0xd1}},
    {10008,{0xb1,0xca,0x78,0x62,0x56,0xb5,0x1a,0x4a,0xb4,0xe0,0x41,0x8a,0xcc,0x52,0x32,0x01}},
    {10009,{0x7b,0xf7,0x7d,0x98,0x06,0xdb,0x77,0x4d,0x8f,0x8a,0x86,0xa9,0xc3,0xbb,0x90,0xb9}},
    {10010,{0x08,0xd8,0xca,0x2a,0xd4,0xb2,0x2d,0x45,0xa4,0x07,0x91,0xff,0x1a,0xd1,0x67,0xb2}},
    {10011,{0x2c,0xc7,0x9b,0x15,0xd3,0x4a,0x5e,0x48,0x96,0x37,0xd7,0x05,0x2e,0xdf,0x01,0x46}},
    {10012,{0x95,0x03,0x86,0x9c,0xb3,0x97,0x0a,0x49,0xb5,0x2a,0x85,0x8c,0xc2,0x2a,0xf1,0x66}},
    {10013,{0xa6,0x4f,0x73,0xb9,0x1f,0x77,0x78,0x4d,0x9c,0x90,0x25,0x17,0x99,0x93,0x49,0xcd}},
    {10015,{0xd0,0x0b,0xd0,0x56,0xf4,0xc4,0x3c,0x43,0xa8,0x36,0x1a,0x52,0xa5,0x7e,0x08,0x92}},
    {10016,{0xc4,0xdd,0x29,0x68,0x91,0x4f,0xfa,0x4f,0xb8,0x6f,0xbd,0x3e,0x29,0x87,0xcb,0x4c}},
    {10018,{0x66,0x35,0x4c,0xe4,0x5d,0x91,0x70,0x40,0x99,0xc6,0x04,0x7b,0xff,0x5a,0x08,0xf5}},
    {10023,{0x80,0x7e,0x5c,0xf9,0x63,0xbd,0x01,0x46,0x97,0x82,0x44,0x5e,0xbf,0xf0,0x11,0xfc}},
    {10025,{0x49,0xb6,0xb6,0x19,0xd7,0xf5,0x6d,0x4a,0xbd,0xcb,0x12,0x92,0x52,0xbe,0x58,0x8a}},
    {10027,{0x60,0x46,0xed,0xea,0x3d,0x7b,0x79,0x48,0xa2,0xe6,0x36,0x5c,0xe6,0x03,0xf3,0xd0}},
    {10028,{0x2f,0x74,0x58,0x47,0xc2,0x7a,0x0c,0x46,0xbc,0x48,0x09,0xfc,0x09,0x30,0x8a,0x93}},
    {10030,{0xbb,0xbb,0xa7,0x6a,0xf9,0x7f,0x7d,0x49,0x90,0x4f,0xd2,0x0b,0x89,0x79,0x29,0xd8}},
    {10031,{0xfd,0x2b,0xe8,0xba,0x8a,0x35,0x1c,0x48,0x85,0xa0,0xd8,0xb4,0xd9,0x0a,0x5d,0x61}},
    {10034,{0x75,0x84,0xf6,0x14,0x1c,0xee,0xf6,0x44,0xa8,0x69,0xd2,0x39,0x38,0x1f,0x0f,0xe7}}};
constexpr Guid uia_legacy_iid=uia_pattern_interfaces[15].iid;
// getter 的值型別：double→VT_R8、BOOL→VT_BOOL、int／列舉→VT_I4、BSTR→VT_BSTR、元素→節點（VT_UNKNOWN）、SAFEARRAY（元素、int、BSTR）
enum class UiaValueKind:std::uint8_t {Double,Bool,Int,Text,Element,Elements,Ints,Texts};
struct UiaPatternProperty {std::int32_t property,pattern;std::uint8_t slot;UiaValueKind kind;};
constexpr UiaPatternProperty uia_pattern_properties[]{
    {30045,10002,4,UiaValueKind::Text},{30046,10002,5,UiaValueKind::Bool},                                     // Value
    {30047,10003,4,UiaValueKind::Double},{30048,10003,5,UiaValueKind::Bool},{30049,10003,7,UiaValueKind::Double},{30050,10003,6,UiaValueKind::Double},
    {30051,10003,8,UiaValueKind::Double},{30052,10003,9,UiaValueKind::Double},                                 // RangeValue
    {30053,10004,5,UiaValueKind::Double},{30054,10004,7,UiaValueKind::Double},{30055,10004,6,UiaValueKind::Double},{30056,10004,8,UiaValueKind::Double},
    {30057,10004,9,UiaValueKind::Bool},{30058,10004,10,UiaValueKind::Bool},                                    // Scroll
    {30059,10001,3,UiaValueKind::Elements},{30060,10001,4,UiaValueKind::Bool},{30061,10001,5,UiaValueKind::Bool}, // Selection
    {30062,10006,4,UiaValueKind::Int},{30063,10006,5,UiaValueKind::Int},                                       // Grid
    {30064,10007,3,UiaValueKind::Int},{30065,10007,4,UiaValueKind::Int},{30066,10007,5,UiaValueKind::Int},{30067,10007,6,UiaValueKind::Int},
    {30068,10007,7,UiaValueKind::Element},                                                                      // GridItem
    {30069,10011,4,UiaValueKind::Int},{30070,10005,5,UiaValueKind::Int},                                       // Dock、ExpandCollapse
    {30071,10008,5,UiaValueKind::Int},{30072,10008,6,UiaValueKind::Ints},                                      // MultipleView
    {30073,10009,6,UiaValueKind::Bool},{30074,10009,7,UiaValueKind::Bool},{30075,10009,9,UiaValueKind::Int},{30076,10009,10,UiaValueKind::Int},
    {30077,10009,8,UiaValueKind::Bool},{30078,10009,11,UiaValueKind::Bool},                                    // Window
    {30079,10010,6,UiaValueKind::Bool},{30080,10010,7,UiaValueKind::Element},                                  // SelectionItem
    {30081,10012,3,UiaValueKind::Elements},{30082,10012,4,UiaValueKind::Elements},{30083,10012,5,UiaValueKind::Int}, // Table
    {30084,10013,3,UiaValueKind::Elements},{30085,10013,4,UiaValueKind::Elements},                             // TableItem
    {30086,10015,4,UiaValueKind::Int},                                                                          // Toggle
    {30087,10016,6,UiaValueKind::Bool},{30088,10016,7,UiaValueKind::Bool},{30089,10016,8,UiaValueKind::Bool},  // Transform
    {30091,10018,7,UiaValueKind::Int},{30092,10018,8,UiaValueKind::Text},{30093,10018,9,UiaValueKind::Text},{30094,10018,10,UiaValueKind::Text},
    {30095,10018,11,UiaValueKind::Int},{30096,10018,12,UiaValueKind::Int},{30097,10018,13,UiaValueKind::Text},{30098,10018,14,UiaValueKind::Text},
    {30099,10018,15,UiaValueKind::Elements},{30100,10018,16,UiaValueKind::Text},                               // LegacyIAccessible
    {30113,10023,3,UiaValueKind::Int},{30114,10023,4,UiaValueKind::Text},{30115,10023,5,UiaValueKind::Text},{30116,10023,6,UiaValueKind::Text},
    {30117,10023,7,UiaValueKind::Element},                                                                      // Annotation
    {30120,10025,3,UiaValueKind::Int},{30121,10025,4,UiaValueKind::Text},{30122,10025,5,UiaValueKind::Int},{30123,10025,6,UiaValueKind::Text},
    {30124,10025,7,UiaValueKind::Text},{30125,10025,8,UiaValueKind::Int},{30126,10025,9,UiaValueKind::Text},   // Styles
    {30129,10027,3,UiaValueKind::Text},{30130,10027,4,UiaValueKind::Elements},{30131,10027,5,UiaValueKind::Ints}, // SpreadsheetItem
    {30133,10028,10,UiaValueKind::Bool},{30145,10028,11,UiaValueKind::Double},{30146,10028,12,UiaValueKind::Double},{30147,10028,13,UiaValueKind::Double}, // Transform2
    {30138,10030,3,UiaValueKind::Bool},{30139,10030,4,UiaValueKind::Text},{30140,10030,5,UiaValueKind::Texts},{30144,10030,6,UiaValueKind::Elements}, // Drag
    {30142,10031,3,UiaValueKind::Text},{30143,10031,4,UiaValueKind::Texts},                                    // DropTarget
    {30169,10034,6,UiaValueKind::Element},{30170,10034,7,UiaValueKind::Element},{30171,10034,8,UiaValueKind::Element},{30172,10034,9,UiaValueKind::Int}}; // Selection2
// IsXxxPatternAvailable 屬性 → 模式
constexpr std::pair<std::int32_t,std::int32_t> uia_pattern_availability[]{
    {30027,10011},{30028,10005},{30029,10007},{30030,10006},{30031,10000},{30032,10008},{30033,10003},{30034,10004},{30035,10017},{30036,10010},
    {30037,10001},{30038,10012},{30039,10013},{30040,10014},{30041,10015},{30042,10016},{30043,10002},{30044,10009},{30090,10018},{30108,10019},
    {30109,10020},{30110,10021},{30112,10022},{30118,10023},{30119,10024},{30127,10025},{30128,10026},{30132,10027},{30134,10028},{30136,10029},
    {30137,10030},{30141,10031},{30149,10032},{30151,10033},{30168,10034}};
// MSAA 角色（ROLE_SYSTEM_*）→ UIA 控制類型（UIA_*ControlTypeId）；沒有對應的角色為 Custom。
std::uint32_t uia_control_type(std::uint32_t role){
    static constexpr std::pair<std::uint32_t,std::uint32_t> types[]{
        {43,50000},{44,50002},{46,50003},{47,50003},{42,50004},{30,50005},{40,50006},{34,50007},{33,50008},{11,50009},{2,50010},{12,50011},
        {48,50012},{45,50013},{3,50014},{51,50015},{52,50016},{23,50017},{60,50018},{37,50019},{41,50020},{22,50021},{13,50022},{35,50023},
        {36,50024},{20,50026},{39,50027},{29,50029},{15,50030},{62,50031},{56,50031},{9,50032},{18,50032},{10,50033},{16,50033},{25,50035},
        {24,50036},{1,50037},{21,50038}};
    for(const auto& [from,to]:types)if(from==role)return to;
    return 50025;
}
}
struct AccessibleState {
    struct Transfer {std::uint64_t object{},wparam{};};
    std::map<std::uint64_t,Object> objects;
    std::map<std::uint64_t,Transfer> transfers;
    std::uint64_t table{},next_transfer{0x20000000};
    std::map<std::uint64_t,Object> uia_objects;
    std::array<std::uint64_t,2> uia_reserved{};
    std::uint64_t uia_table{};
    struct UiaProvider {std::uint64_t window{},token{};};
    std::map<std::uint64_t,UiaProvider> uia_providers;
    std::map<std::uint64_t,std::uint32_t> property_factories;
    std::uint64_t property_object{},property_table{},property_factory_table{};
    std::uint32_t property_refs{},property_locks{};
    std::map<oleacc::Key,oleacc::Annotation> annotations;
    // UIA 用戶端（windows_uia_client.inc）：HUIANODE 與其提供者、模式／文字範圍代碼、提供者回呼、IAccessible 轉接提供者
    struct UiaNode {std::vector<std::uint64_t> providers;std::uint64_t window{};std::uint32_t references{1};};
    std::map<std::uint64_t,UiaNode> uia_nodes;
    std::uint64_t uia_node_table{},uia_provider_callback{};
    struct UiaPattern {std::uint64_t provider{};std::uint32_t references{1};};
    std::map<std::uint64_t,UiaPattern> uia_patterns;
    std::map<std::uint64_t,std::uint64_t> uia_text_ranges;
    std::uint64_t uia_pattern_table{};
    // 條件與快取要求的主機端表示（windows_uia_client.inc 解析；事件登錄保存解析後的副本）
    struct UiaValue {std::uint16_t type{};std::int64_t integer{};double real{};std::u16string text;std::vector<std::int64_t> integers;std::vector<double> reals;std::uint64_t pointer{};};
    struct UiaCondition {std::uint32_t type{},flags{};std::int32_t property{};UiaValue value;std::vector<std::size_t> children;};
    struct UiaRequest {std::uint64_t view{};std::uint32_t scope{},mode{};std::vector<std::int32_t> properties,patterns;};
    // UiaAddEvent 的登錄（HUIAEVENT → 節點的一份參考、回呼、事件、範圍、屬性、快取要求與視圖條件、UiaEventAddWindow 加入的視窗）
    // serial 為登錄的世代編號：代碼（客體 heap 位址）釋放後可能被新登錄重用，送出時以 (代碼, serial) 確認仍是同一份登錄
    struct UiaEvent {std::uint64_t node{},callback{};std::int32_t event{};std::uint32_t scope{};std::vector<std::int32_t> properties;UiaRequest request;
        std::vector<UiaCondition> view;std::set<std::uint64_t> windows;std::uint64_t serial{};};
    std::map<std::uint64_t,UiaEvent> uia_events;
    std::uint64_t uia_registration_serial{};
    // UiaRaise* 排入、等待 UiaEvent.Deliver 送出的事件（引發當下由提供者建立的來源節點一份參考與深複製的事件資料；
    // WindowClosed 的 runtime_id 亦在引發當下取得）
    struct UiaPendingEvent {std::uint64_t node{},values{},array{},changes{};std::int32_t event{},property{},count{};std::uint32_t detail{};double percent{};
        std::vector<std::int32_t> runtime_id;};
    std::map<std::uint64_t,UiaPendingEvent> uia_pending_events;
    std::uint64_t uia_event_serial{};
    // 轉接提供者：IAccessible（一份參考）、子項 ID、所屬視窗；root 為是否為該視窗 OBJID_CLIENT 的根物件（-1 未判斷）
    struct UiaMsaa {std::uint64_t accessible{},window{};std::uint32_t child{},references{1};std::int8_t root{-1};};
    std::map<std::uint64_t,UiaMsaa> uia_msaa;
    std::uint64_t uia_msaa_table{},uia_legacy_table{};
};
std::span<const WindowsServiceDescriptor> accessible_service_descriptors(){
    static const auto descriptors=[] {std::vector<WindowsServiceDescriptor> list{{"oleacc.dll","CreateStdAccessibleObject",4},{"oleacc.dll","AccessibleObjectFromWindow",4},{"oleacc.dll","AccessibleChildren",5},{"oleacc.dll","WindowFromAccessibleObject",2},{"oleacc.dll","LresultFromObject",3},{"oleacc.dll","ObjectFromLresult",4},
        {"oleacc.dll","CreateStdAccessibleProxyA",5},{"oleacc.dll","CreateStdAccessibleProxyW",5},
        {"oleacc.dll","DllGetClassObject",3},
        {"internal-accessible","AccProps.Reap",0},
        {"oleacc.dll","GetRoleTextA",3},{"oleacc.dll","GetRoleTextW",3},{"oleacc.dll","GetStateTextA",3},{"oleacc.dll","GetStateTextW",3},
        {"oleacc.dll","GetOleaccVersionInfo",2},{"oleacc.dll","GetProcessHandleFromHwnd",1},{"oleacc.dll","AccessibleObjectFromEvent",5,0,0,0x6},{"oleacc.dll","AccessibleObjectFromPoint",3,0x1},
        {"uiautomationcore.dll","UiaGetReservedMixedAttributeValue",1},{"uiautomationcore.dll","UiaGetReservedNotSupportedValue",1},
        {"uiautomationcore.dll","UiaHostProviderFromHwnd",2},{"uiautomationcore.dll","UiaReturnRawElementProvider",4},
        {"uiautomationcore.dll","UiaRaiseAutomationEvent",2},{"uiautomationcore.dll","UiaRaiseAsyncContentLoadedEvent",3,4},{"uiautomationcore.dll","UiaRaiseTextEditTextChangedEvent",3},{"uiautomationcore.dll","UiaRaiseChangesEvent",3},{"uiautomationcore.dll","UiaRaiseAutomationPropertyChangedEvent",4,0,12},
        {"uiautomationcore.dll","UiaRaiseStructureChangedEvent",4},{"uiautomationcore.dll","UiaRaiseNotificationEvent",5},{"uiautomationcore.dll","UiaClientsAreListening",0},{"uiautomationcore.dll","UiaDisconnectProvider",1},{"uiautomationcore.dll","UiaDisconnectAllProviders",0}};
        list.insert(list.end(),{
            {"uiautomationcore.dll","UiaLookupId",2,0,0,0x1},{"uiautomationcore.dll","UiaRegisterProviderCallback",1},
            {"uiautomationcore.dll","UiaNodeFromProvider",2},{"uiautomationcore.dll","UiaNodeFromHandle",2},{"uiautomationcore.dll","UiaGetRootNode",1},
            {"uiautomationcore.dll","UiaNodeRelease",1},{"uiautomationcore.dll","UiaHUiaNodeFromVariant",2},{"uiautomationcore.dll","UiaHasServerSideProvider",1},
            {"uiautomationcore.dll","UiaGetPropertyValue",3,0,0,0x2},{"uiautomationcore.dll","UiaGetRuntimeId",2},
            {"uiautomationcore.dll","UiaPatternRelease",1},{"uiautomationcore.dll","UiaTextRangeRelease",1},
            {"uiautomationcore.dll","UiaProviderFromIAccessible",4,0,0,0x6},
            {"uiautomationcore.dll","UiaGetUpdatedCache",6,0,0,0x4},{"uiautomationcore.dll","UiaNavigate",6,0,0,0x2},
            {"uiautomationcore.dll","UiaFind",6},{"uiautomationcore.dll","UiaNodeFromFocus",3},
        {"uiautomationcore.dll","UiaAddEvent",8,0,0,0x2a},{"uiautomationcore.dll","UiaRemoveEvent",1},{"uiautomationcore.dll","UiaEventAddWindow",2},
        {"uiautomationcore.dll","UiaEventRemoveWindow",2},{"internal-accessible","UiaEvent.Deliver",1}});
        for(const auto group:{std::span(methods, std::size(methods)),std::span(enum_methods, std::size(enum_methods)),
                              std::span(identity_methods, std::size(identity_methods)),std::span(uia_methods, std::size(uia_methods)),
                              std::span(acc_factory_methods, std::size(acc_factory_methods)),std::span(acc_property_methods, std::size(acc_property_methods)),
                              std::span(uia_node_methods, std::size(uia_node_methods)),std::span(uia_msaa_methods, std::size(uia_msaa_methods)),
                              std::span(uia_legacy_methods, std::size(uia_legacy_methods)),std::span(uia_pattern_methods, std::size(uia_pattern_methods))})
            list.insert(list.end(),group.begin(),group.end());
        return list;}();return descriptors;
}
std::uint64_t WindowsServices::create_accessible(GuestMemory& memory,std::uint64_t window,std::uint32_t id){
    if(!accessible_)accessible_=std::make_shared<AccessibleState>();auto& bridge=*accessible_;const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
    if(bridge.objects.size()>=65536)throw std::bad_alloc{};
    if(!bridge.table){
        const auto table=runtime_allocate(memory,{},(std::size(methods)+std::size(enum_methods)+std::size(identity_methods))*unit);
        auto slot=table;
        for(const auto entries:{std::span<const WindowsServiceDescriptor>(methods),std::span<const WindowsServiceDescriptor>(enum_methods),
                                std::span<const WindowsServiceDescriptor>(identity_methods)}){
            for(const auto& entry:entries){
                memory.store(GuestAddress{slot},bits,resolve(entry.family,entry.symbol).value);
                slot+=unit;
            }
        }
        bridge.table=table;
    }
    const auto at=allocate_heap(memory,3*unit);
    if(!at)throw std::bad_alloc{};
    memory.store(GuestAddress{at},bits,bridge.table);
    memory.store(GuestAddress{at+unit},bits,bridge.table+std::size(methods)*unit);
    memory.store(GuestAddress{at+2*unit},bits,bridge.table+(std::size(methods)+std::size(enum_methods))*unit);
    bridge.objects.emplace(at,Object{window,id,1});
    return at;
}
std::optional<std::uint32_t> WindowsServices::resume_accessible(GuestState& state,GuestMemory& memory,std::uint64_t scratch,std::uint64_t result){
    const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);auto& bridge=*accessible_;
    const auto read=[&](unsigned offset){return memory.load(GuestAddress{scratch+offset},64);};
    const auto operation=read(0),object=read(8),out=read(16),wparam=read(56);
    const auto done=[&](std::uint64_t status){(void)free_heap(memory,scratch,state);complete_call(state,memory,operation==1 && (status&0x80000000U)?static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(status))):status);return std::optional<std::uint32_t>{};};
    const auto method=[&](std::uint64_t pointer,unsigned index){const auto table=memory.load(GuestAddress{pointer},bits),target=memory.load(GuestAddress{table+index*unit},bits);if(!handles(GuestAddress{target}))memory.check(GuestAddress{target},1,Access::Execute);return target;};
    const auto release=[&](std::uint64_t pointer,std::uint64_t status){const auto target=method(pointer,2);(void)free_heap(memory,scratch,state);start_callbacks(state,memory,{{target,{pointer}}},Continuation::Return,operation==1 && (status&0x80000000U)?static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(status))):status);return std::optional<std::uint32_t>{};};
    const auto next_child=[&](){
        const auto original=read(64),child=read(48)+read(24)+1;memory.store(GuestAddress{scratch+8},64,0);memory.store(GuestAddress{scratch},64,11);
        memory.write(GuestAddress{scratch+80},std::vector<std::uint8_t>(x86_?16:24));memory.store(GuestAddress{scratch+80},16,3);memory.store(GuestAddress{scratch+88},32,child);
        std::vector<std::uint64_t> arguments=x86_?std::vector<std::uint64_t>{original,3,0,child,0,scratch+8}:std::vector<std::uint64_t>{original,scratch+80,scratch+8};
        start_callbacks(state,memory,{{method(original,9),std::move(arguments)}},Continuation::AccessibleOperation,scratch);return std::optional<std::uint32_t>{};
    };
    try{
        if(operation==12)return done(read(16));
        if(operation==10 || operation==11){
            if(result&0x80000000U)return done(static_cast<std::uint32_t>(result));
            if(operation==10){
                const auto total=static_cast<std::int32_t>(memory.load(GuestAddress{scratch+72},32));if(total<0)return done(0x8000ffffU);
                const auto count=read(48)<static_cast<std::uint64_t>(total)?std::min(read(40),static_cast<std::uint64_t>(total)-read(48)):0;
                memory.store(GuestAddress{scratch+24},64,0);memory.store(GuestAddress{scratch+32},64,count);if(!count)return done(read(40)?1:0);return next_child();
            }
            const auto index=read(24),pointer=memory.load(GuestAddress{scratch+8},bits),at=out+index*(x86_?16:24);
            memory.write(GuestAddress{at},std::vector<std::uint8_t>(x86_?16:24));memory.store(GuestAddress{at},16,pointer?9:3);memory.store(GuestAddress{at+8},pointer?bits:32,pointer?pointer:read(48)+index+1);
            memory.store(GuestAddress{read(56)},32,index+1);memory.store(GuestAddress{scratch+24},64,index+1);
            if(index+1==read(32))return done(index+1==read(40)?0:1);return next_child();
        }
        if(operation==1){
            if(result&0x80000000U)return done(static_cast<std::uint32_t>(result));const auto queried=memory.load(GuestAddress{scratch+8},bits);if(!queried)return done(0x8000ffffU);
            if(bridge.transfers.size()>=4096 || bridge.next_transfer>0x7fffffffU)return release(queried,0x8007000eU);
            const auto token=bridge.next_transfer++;bridge.transfers.emplace(token,AccessibleState::Transfer{queried,wparam});return done(token);
        }
        if(operation==2 || operation==5)return release(object,static_cast<std::uint32_t>(result));
        if(operation==4){
            if(result&0x80000000U)return done(static_cast<std::uint32_t>(result));const auto queried=memory.load(GuestAddress{scratch+8},bits);if(!queried)return done(0x8000ffffU);
            memory.store(GuestAddress{scratch+8},64,queried);memory.store(GuestAddress{scratch},64,5);
            start_callbacks(state,memory,{{method(queried,3),{queried,out}}},Continuation::AccessibleOperation,scratch);return {};
        }
        if(operation>=6 && operation<=9){
            const auto status=static_cast<std::uint32_t>(result);
            if(operation==6){
                if(status==no_interface){const auto original=read(64);memory.store(GuestAddress{scratch},64,10);start_callbacks(state,memory,{{method(original,8),{original,scratch+72}}},Continuation::AccessibleOperation,scratch);return {};}
                if(status&0x80000000U)return done(status);const auto queried=memory.load(GuestAddress{scratch+8},bits);if(!queried)return done(0x8000ffffU);
                memory.store(GuestAddress{scratch+8},64,queried);memory.store(GuestAddress{scratch},64,7);
                start_callbacks(state,memory,{{method(queried,5),{queried}}},Continuation::AccessibleOperation,scratch);return {};
            }
            if(status&0x80000000U)return release(object,status);
            if(operation==9){const auto obtained=memory.load(GuestAddress{read(56)},32);return release(object,obtained>read(40)?0x8000ffffU:obtained==read(40)?0U:1U);}
            if(operation==8 && status==1)return release(object,1);
            if(operation==7 && read(48)){
                memory.store(GuestAddress{scratch},64,8);start_callbacks(state,memory,{{method(object,4),{object,read(48)}}},Continuation::AccessibleOperation,scratch);return {};
            }
            memory.store(GuestAddress{scratch},64,9);start_callbacks(state,memory,{{method(object,3),{object,read(40),out,read(56)}}},Continuation::AccessibleOperation,scratch);return {};
        }
        if(operation==3){
            const auto found=bridge.transfers.find(result);
            if(found!=bridge.transfers.end() && found->second.wparam==wparam){
                const auto pointer=found->second.object;const auto target=method(pointer,0);bridge.transfers.erase(found);
                memory.store(GuestAddress{scratch},64,2);memory.store(GuestAddress{scratch+8},64,pointer);
                start_callbacks(state,memory,{{target,{pointer,scratch+24,out}}},Continuation::AccessibleOperation,scratch);return {};
            }
            if(result)return done((result&0x80000000U)?static_cast<std::uint32_t>(result):invalid);
            const auto window=read(40);const auto id=static_cast<std::uint32_t>(read(48));if(!gui_.windows.contains(window))return done(0x80070578U);
            if(id!=0 && id!=client_object && id!=menu_object)return done(not_implemented);
            if(id==menu_object && !gui_.menus.contains(gui_.windows.at(window).menu))return done(0x80004005U);
            Guid iid{};memory.read(GuestAddress{scratch+24},iid);
            if(!accessible_interface(iid))return done(no_interface);
            memory.store(GuestAddress{out},bits,create_accessible(memory,window,id)+accessible_offset(iid,unit));return done(0);
        }
        return done(0x8000ffffU);
    }catch(const std::bad_alloc&){return done(0x8007000eU);}
}
std::optional<std::uint32_t> WindowsServices::invoke_accessible(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    if(service_callback::completed(this,threads_.current,name,state))
        return nested_continuation(state,memory,name,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{
            throw HostCallFault("MSAA 續行不應重新建立");
        });
    const auto bits=static_cast<std::uint8_t>(x86_?32:64);const unsigned unit=x86_?4:8,variant_size=x86_?16:24;
    const auto finish=[&](std::uint64_t value){if(name=="LresultFromObject" && (value&0x80000000U))value=static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(value)));arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!accessible_)accessible_=std::make_shared<AccessibleState>();auto& bridge=*accessible_;
    if(name=="AccessibleObjectFromEvent" || name=="AccessibleObjectFromPoint"){
        // Event：(hwnd, dwObjectID, dwChildID, ppacc, pvarChild)：以 AccessibleObjectFromWindow 取得物件；dwChildID 不是 CHILDID_SELF 時以 get_accChild 取子物件，
        //   子項是物件則回傳子物件與 CHILDID_SELF，否則回傳父物件與子項 ID。
        // Point：(POINT ptScreen, ppacc, pvarChild)：WindowFromPoint 的視窗之工作區物件（OBJID_CLIENT），再以 accHitTest 逐層往下（最多 64 層）到最內層的物件或子項；
        //   點不在任何視窗上時 E_FAIL。
        return nested_continuation(state,memory,"oleacc 物件查詢",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const bool from_point=service.symbol=="AccessibleObjectFromPoint";const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const unsigned variant_bytes=x86_?16U:24U;const auto out=call(from_point?1:3),child_out=call(from_point?2:4);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto entry=[&](std::string_view dll,std::string_view target){const auto stub=host_service_stub(dll,target);return stub.value?stub.value:resolve(dll,target).value;};
            const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},width)+index*size},width);};
            const auto set_child=[&](std::uint32_t id){m.fill(GuestAddress{child_out},0,variant_bytes);m.store(GuestAddress{child_out},16,3);m.store(GuestAddress{child_out+8},32,id);};
            if(!out || !child_out)co_return finish(pointer_error);m.check(GuestAddress{out},size,Access::Write);m.check(GuestAddress{child_out},variant_bytes,Access::Write);
            m.store(GuestAddress{out},width,0);m.fill(GuestAddress{child_out},0,variant_bytes);
            GuestScratch temporary(*this,m,s);const auto iid=temporary.allocate(16),slot=temporary.allocate(size),value=temporary.allocate(variant_bytes);if(!iid || !slot || !value)co_return finish(0x8007000eU);
            m.write(GuestAddress{iid},accessible_iid);
            std::uint64_t window=0;std::uint32_t object_id=0xfffffffcU,child_id=0;
            if(from_point){window=co_await service_callback::call_value(entry("user32.dll","WindowFromPoint"),x86_?std::vector<std::uint64_t>{call(0)&UINT32_MAX,call(0)>>32}:std::vector<std::uint64_t>{call(0)});
                if(x86_)window&=UINT32_MAX;if(!window)co_return finish(0x80004005U);}
            else{window=call(0);object_id=static_cast<std::uint32_t>(call(1));child_id=static_cast<std::uint32_t>(call(2));}
            m.store(GuestAddress{slot},width,0);
            auto status=static_cast<std::uint32_t>(co_await service_callback::call(entry("oleacc.dll","AccessibleObjectFromWindow"),{window,object_id,iid,slot}));
            if(status&0x80000000U)co_return finish(status);auto object=m.load(GuestAddress{slot},width);if(!object)co_return finish(0x80004005U);
            // get_accChild 的 VARIANT 參數：x86 以 16 位元組值傳遞（四個堆疊格），x64 傳指向複本的指標。
            const auto variant_args=[&](std::uint32_t id){m.fill(GuestAddress{value},0,variant_bytes);m.store(GuestAddress{value},16,3);m.store(GuestAddress{value+8},32,id);
                if(x86_)return std::vector<std::uint64_t>{m.load(GuestAddress{value},32),m.load(GuestAddress{value+4},32),m.load(GuestAddress{value+8},32),m.load(GuestAddress{value+12},32)};
                return std::vector<std::uint64_t>{value};};
            const auto as_accessible=[&](std::uint64_t dispatch)->service_callback::Task<std::uint64_t>{
                m.store(GuestAddress{slot},width,0);const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(method(dispatch,0),{dispatch,iid,slot}));
                (void)co_await service_callback::call(method(dispatch,2),{dispatch});co_return hr?0:m.load(GuestAddress{slot},width);};
            if(!from_point){
                if(!child_id){m.store(GuestAddress{out},width,object);set_child(0);co_return finish(0);}
                std::vector<std::uint64_t> args{object};const auto variant=variant_args(child_id);args.insert(args.end(),variant.begin(),variant.end());args.push_back(slot);
                m.store(GuestAddress{slot},width,0);status=static_cast<std::uint32_t>(co_await service_callback::call(method(object,9),std::move(args))); // get_accChild
                const auto dispatch=m.load(GuestAddress{slot},width);
                if(!status && dispatch){if(const auto child=co_await as_accessible(dispatch)){(void)co_await service_callback::call(method(object,2),{object});m.store(GuestAddress{out},width,child);set_child(0);co_return finish(0);}}
                m.store(GuestAddress{out},width,object);set_child(child_id);co_return finish(0);
            }
            const auto x=static_cast<std::uint32_t>(call(0)),y=static_cast<std::uint32_t>(call(0)>>32);
            for(unsigned depth=0;depth<64;++depth){
                m.fill(GuestAddress{value},0,variant_bytes);
                status=static_cast<std::uint32_t>(co_await service_callback::call(method(object,24),{object,x,y,value})); // accHitTest
                const auto type=m.load(GuestAddress{value},16);
                if(!status && type==9){const auto dispatch=m.load(GuestAddress{value+8},width);const auto next=dispatch?co_await as_accessible(dispatch):0;
                    if(next && next!=object){(void)co_await service_callback::call(method(object,2),{object});object=next;continue;}
                    if(next)(void)co_await service_callback::call(method(next,2),{next});}
                m.store(GuestAddress{out},width,object);set_child(!status && type==3?static_cast<std::uint32_t>(m.load(GuestAddress{value+8},32)):0U);co_return finish(0);
            }
            m.store(GuestAddress{out},width,object);set_child(0);co_return finish(0);
        });
    }
    const auto guid=[&](std::uint64_t at){Guid v{};memory.read(GuestAddress{at},v);return v;};
    const auto put=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
    const auto create=[&](std::uint64_t window,std::uint32_t id){return create_accessible(memory,window,id);};
    const auto create_view=[&](const Object& source){
        const auto address=create(source.window,source.id);
        bridge.objects.at(address).proxy_class=source.proxy_class;
        return address;
    };
    const auto variant=[&](std::uint64_t at,std::uint16_t type,std::uint64_t value){memory.check(GuestAddress{at},variant_size,Access::Write);memory.fill(GuestAddress{at},0,variant_size);memory.store(GuestAddress{at},16,type);if(type==9)put(at+8,value);else if(type)memory.store(GuestAddress{at+8},32,value);};
    const auto bstr=[&](std::u16string_view text){const auto bytes=utf16_bytes(text);const auto at=allocate_heap(memory,bytes.size()+8);if(!at)throw std::bad_alloc{};memory.store(GuestAddress{at},32,0x52545342U);memory.store(GuestAddress{at+4},32,bytes.size()-2);memory.write(GuestAddress{at+8},bytes);return at+8;};
    try{
        const auto method=[&](std::uint64_t object,unsigned index){const auto table=memory.load(GuestAddress{object},bits),target=memory.load(GuestAddress{table+index*unit},bits);if(!handles(GuestAddress{target}))memory.check(GuestAddress{target},1,Access::Execute);return target;};
        const auto scratch_for=[&](unsigned operation){const auto at=allocate_heap(memory,112);if(!at)throw std::bad_alloc{};memory.write(GuestAddress{at},std::vector<std::uint8_t>(112));memory.store(GuestAddress{at},64,operation);return at;};
#include "windows_msaa_properties.inc"
#include "windows_uia_client.inc"
#include "windows_uia_provider.inc"
        if(name.starts_with("GetRoleText") || name.starts_with("GetStateText")){
            // (id, buffer, capacity)：回傳字元數（不含 NUL）；buffer 為 NULL 時回傳所需長度，容量不足時截斷並保留 NUL；未知角色或非單一狀態位元回 0。
            const bool role=name.starts_with("GetRole"),wide=name.ends_with('W');const auto id=static_cast<std::uint32_t>(arg(0));std::u16string_view text;
            if(role){if(id>0 && id<std::size(role_names))text=role_names[id];}
            else if(!id)text=u"normal";
            else if(!(id&(id-1))){const auto bit=static_cast<unsigned>(std::countr_zero(id));if(bit<std::size(state_names))text=state_names[bit];}
            if(text.empty()){if(arg(1) && static_cast<std::uint32_t>(arg(2)))memory.store(GuestAddress{arg(1)},wide?16:8,0);return finish(0);}
            if(!arg(1))return finish(text.size());const auto capacity=static_cast<std::uint32_t>(arg(2));if(!capacity)return finish(0);
            const auto count=std::min<std::size_t>(text.size(),capacity-1);
            if(wide){memory.write(GuestAddress{arg(1)},utf16_bytes(text.substr(0,count)));}
            else{std::vector<std::uint8_t> bytes;for(std::size_t i=0;i<count;++i)bytes.push_back(static_cast<std::uint8_t>(text[i]));bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);}
            return finish(count);
        }
        if(name=="GetOleaccVersionInfo"){
            // 版本與內建 oleacc.dll 的版本資源一致：pVer＝主.次、pBuild＝組建.修訂（高字組／低字組）。
            if(!arg(0) || !arg(1))return finish(0);const auto version=builtin_file_version("oleacc.dll");
            memory.store(GuestAddress{arg(0)},32,(version[0]<<16)|(version[1]&0xffffU));memory.store(GuestAddress{arg(1)},32,(version[2]<<16)|(version[3]&0xffffU));return finish(0);
        }
        if(name=="GetProcessHandleFromHwnd"){
            // 視窗所屬程序，存取權為 PROCESS_DUP_HANDLE｜VM_OPERATION｜VM_READ｜VM_WRITE｜SYNCHRONIZE；無效視窗回 NULL。
            const auto saved=last_error_;
            const auto handle=nested_service(state,memory,"win32u.dll","NtUserGetWindowProcessHandle",{arg(0),0x100078U});
            if(handle)last_error_=saved;return finish(handle);
        }
        if(name=="LresultFromObject"){
            if(!arg(0) || !arg(2))return finish(invalid);if(bridge.transfers.size()>=4096 || bridge.next_transfer>0x7fffffffU)return finish(0x8007000eU);
            const auto iid=guid(arg(0));const auto target=method(arg(2),0),scratch=scratch_for(1);memory.write(GuestAddress{scratch+24},iid);memory.store(GuestAddress{scratch+56},64,arg(1));
            start_callbacks(state,memory,{{target,{arg(2),scratch+24,scratch+8}}},Continuation::AccessibleOperation,scratch);return {};
        }
        if(name=="ObjectFromLresult"){
            if(!arg(3))return finish(pointer_error);put(arg(3),0);if(!arg(1))return finish(invalid);
            const auto found=bridge.transfers.find(arg(0));if(found==bridge.transfers.end() || found->second.wparam!=arg(2))return finish(invalid);
            const auto iid=guid(arg(1));const auto object=found->second.object,target=method(object,0),scratch=scratch_for(2);
            memory.store(GuestAddress{scratch+8},64,object);memory.write(GuestAddress{scratch+24},iid);bridge.transfers.erase(found);
            start_callbacks(state,memory,{{target,{object,scratch+24,arg(3)}}},Continuation::AccessibleOperation,scratch);return {};
        }
        if(name=="AccessibleObjectFromWindow"){
            if(!arg(3))return finish(pointer_error);put(arg(3),0);if(!arg(2))return finish(pointer_error);
            const auto found=gui_.windows.find(arg(0));if(found==gui_.windows.end())return finish(0x80070578U);
            const auto& window=found->second;if(window.thread!=threads_.current)return finish(0x80070032U);
            const auto iid=guid(arg(2));const auto scratch=scratch_for(3);memory.store(GuestAddress{scratch+16},64,arg(3));memory.write(GuestAddress{scratch+24},iid);memory.store(GuestAddress{scratch+40},64,arg(0));memory.store(GuestAddress{scratch+48},64,static_cast<std::uint32_t>(arg(1)));
            if(!window.procedure || !stock_gui_class(window.procedure).empty())return resume_accessible(state,memory,scratch,0);
            start_callbacks(state,memory,{{window.procedure,{arg(0),0x3d,0,static_cast<std::uint32_t>(arg(1))}}},Continuation::AccessibleOperation,scratch);return {};
        }
        if(name=="WindowFromAccessibleObject"){
            // (IAccessible*, HWND*)：本引擎的標準代理直接取所屬視窗；其他物件以 IOleWindow::GetWindow 取得，沒有 IOleWindow 時沿 get_accParent
            // 往上找（最多 64 層）。到頂端仍沒有視窗時 *phwnd 為 NULL，傳回 get_accParent 的結果（S_FALSE 等）。
            if(!arg(0) || !arg(1))return finish(invalid);put(arg(1),0);
            return nested_continuation(state,memory,name,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
                const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
                const auto load=[&](std::uint64_t at){return m.load(GuestAddress{at},width);};
                const auto method=[&](std::uint64_t object,unsigned index){const auto target=load(load(object)+index*size);if(!handles(GuestAddress{target}))m.check(GuestAddress{target},1,Access::Execute);return target;};
                constexpr Guid ole_window{0x14,1,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
                GuestScratch scratch(*this,m,s);const auto iid=scratch.allocate(16),slot=scratch.allocate(size);if(!iid || !slot)co_return finish(0x8007000eU);
                const auto out=call(1);std::uint64_t current=call(0);bool owned=false;std::uint32_t status=0x80004005U;
                try{
                    for(unsigned depth=0;depth<64;++depth){
                        {auto& b=*accessible_;const auto found=b.objects.find(current);
                         if(found!=b.objects.end()){
                             status=gui_.windows.contains(found->second.window)?0U:0x80070578U;if(!status)m.store(GuestAddress{out},width,found->second.window);break;
                         }}
                        m.write(GuestAddress{iid},ole_window);m.store(GuestAddress{slot},width,0);
                        auto hr=static_cast<std::uint32_t>(co_await service_callback::call(method(current,0),{current,iid,slot}));
                        if(!(hr&0x80000000U) && load(slot)){
                            const auto window=load(slot);
                            status=static_cast<std::uint32_t>(co_await service_callback::call(method(window,3),{window,out}));
                            (void)co_await service_callback::call(method(window,2),{window});break;
                        }
                        m.store(GuestAddress{slot},width,0);
                        hr=static_cast<std::uint32_t>(co_await service_callback::call(method(current,7),{current,slot}));
                        const auto parent=(hr&0x80000000U)?0:load(slot);
                        if(owned){owned=false;(void)co_await service_callback::call(method(current,2),{current});}
                        current=0;
                        if((hr&0x80000000U) || !parent){status=hr;if(parent)(void)co_await service_callback::call(method(parent,2),{parent});break;}
                        m.write(GuestAddress{iid},accessible_iid);m.store(GuestAddress{slot},width,0);
                        hr=static_cast<std::uint32_t>(co_await service_callback::call(method(parent,0),{parent,iid,slot}));
                        (void)co_await service_callback::call(method(parent,2),{parent});
                        if(hr&0x80000000U){status=hr;break;}
                        current=load(slot);if(!current){status=0x80004005U;break;}owned=true;status=0x80004005U;
                    }
                }catch(const MemoryFault&){status=0x80070057U;}
                if(owned && current){try{(void)co_await service_callback::call(method(current,2),{current});}catch(const MemoryFault&){}}
                if(status&0x80000000U)m.store(GuestAddress{out},width,0);
                co_return finish(status);
            });
        }
        const auto children=[&](const Object& parent){std::vector<Object> out;if(!parent.id)out.push_back({parent.window,0xfffffffcU,1,parent.proxy_class});else for(const auto& [h,w]:gui_.windows)if(w.parent==parent.window)out.push_back({h,0xfffffffcU,1});return out;};
        if(name=="AccessibleChildren"){
            if(!arg(4))return finish(invalid);memory.store(GuestAddress{arg(4)},32,0);
            const auto start=static_cast<std::int32_t>(arg(1)),count=static_cast<std::int32_t>(arg(2));if(!arg(0) || !arg(3) || start<0 || count<0)return finish(invalid);
            if(count>65536)return finish(0x8007000eU);memory.check(GuestAddress{arg(3)},static_cast<std::size_t>(count)*variant_size,Access::Write);
            const auto found=bridge.objects.find(arg(0));
            if(found==bridge.objects.end()){
                constexpr Guid enum_variant{4,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
                const auto target=method(arg(0),0),scratch=scratch_for(6);memory.store(GuestAddress{scratch+64},64,arg(0));memory.write(GuestAddress{scratch+24},enum_variant);memory.store(GuestAddress{scratch+16},64,arg(3));memory.store(GuestAddress{scratch+40},64,static_cast<std::uint32_t>(count));memory.store(GuestAddress{scratch+48},64,static_cast<std::uint32_t>(start));memory.store(GuestAddress{scratch+56},64,arg(4));
                start_callbacks(state,memory,{{target,{arg(0),scratch+24,scratch+8}}},Continuation::AccessibleOperation,scratch);return {};
            }
            if(!gui_.windows.contains(found->second.window))return finish(0x80070578U);
            if(found->second.id==menu_object){
                const auto menu=gui_.menus.find(gui_.windows.at(found->second.window).menu);
                if(menu==gui_.menus.end())return finish(0x80070578U);
                const auto first=std::min<std::size_t>(static_cast<std::size_t>(start),menu->second.size());
                const auto count_written=std::min<std::size_t>(static_cast<std::size_t>(count),menu->second.size()-first);
                for(std::size_t i=0;i<count_written;++i)variant(arg(3)+i*variant_size,3,first+i+1);
                memory.store(GuestAddress{arg(4)},32,count_written);
                return finish(count_written==static_cast<std::size_t>(count)?0U:1U);
            }
            const auto list=children(found->second);const auto first=std::min<std::size_t>(static_cast<std::size_t>(start),list.size()),size=std::min<std::size_t>(static_cast<std::size_t>(count),list.size()-first);
            std::vector<std::uint64_t> allocated;allocated.reserve(size);
            try{for(std::size_t i=0;i<size;++i)allocated.push_back(create_view(list[first+i]));}
            catch(...){for(const auto address:allocated){bridge.objects.erase(address);(void)free_heap(memory,address,state);}throw;}
            for(std::size_t i=0;i<size;++i)variant(arg(3)+i*variant_size,9,allocated[i]);memory.store(GuestAddress{arg(4)},32,size);return finish(size==static_cast<std::size_t>(count)?0:1);
        }
        const bool proxy=name=="CreateStdAccessibleProxyA" || name=="CreateStdAccessibleProxyW";
        if(proxy || name=="CreateStdAccessibleObject"){
            const unsigned index=proxy?2:1;
            if(!arg(index+2))return finish(pointer_error);
            put(arg(index+2),0);
            if(!arg(index+1) || (proxy && !arg(1)))return finish(pointer_error);
            if(!gui_.windows.contains(arg(0)))return finish(0x80070578U);
            const auto id=static_cast<std::uint32_t>(arg(index));
            if(id!=0 && id!=client_object && id!=menu_object)return finish(not_implemented);
            if(id==menu_object && !gui_.menus.contains(gui_.windows.at(arg(0)).menu))return finish(0x80004005U);
            const auto iid=guid(arg(index+1));
            if(!accessible_interface(iid))return finish(no_interface);
            Object source{arg(0),id};
            if(proxy){
                auto cls=name.ends_with('W')?read_utf16(memory,GuestAddress{arg(1)}):ansi_to_utf16_lossy(read_ansi(memory,arg(1)));
                if(cls.empty())return finish(invalid);
                for(auto& c:cls)if(c>=u'A' && c<=u'Z')c+=u'a'-u'A';
                source.proxy_class=std::make_shared<const std::u16string>(std::move(cls));
            }
            put(arg(index+2),create_view(source)+accessible_offset(iid,unit));
            return finish(0);
        }
        const bool enumerator=name.starts_with("AccEnum.");
        const bool identity_view=name.starts_with("AccIdentity.");
        const auto base=arg(0)-(identity_view?2U*unit:enumerator?unit:0U);
        const auto found=bridge.objects.find(base);
        if(found==bridge.objects.end())throw HostCallFault("無效的 IAccessible 介面");
        const auto object=found->second;
        if(name.ends_with(".QueryInterface")){
            if(!arg(2))return finish(pointer_error);put(arg(2),0);if(!arg(1))return finish(pointer_error);
            const auto iid=guid(arg(1));
            if(!accessible_interface(iid))return finish(no_interface);
            ++found->second.references;put(arg(2),base+accessible_offset(iid,unit));return finish(0);
        }
        if(name.ends_with(".AddRef"))return finish(++found->second.references);
        if(name.ends_with(".Release")){
            const auto refs=--found->second.references;
            if(!refs){bridge.objects.erase(found);(void)free_heap(memory,base,state);}
            return finish(refs);
        }
        if(identity_view){
            if(!clear_identity_output(arg(2),arg(3)))return finish(invalid);
            const auto window=gui_.windows.find(object.window);
            if(window==gui_.windows.end())return finish(invalid);
            const bool menu=object.id==menu_object;
            const auto child=static_cast<std::uint32_t>(arg(1));
            if(!menu && child>children(object).size())return finish(invalid);
            const oleacc::Element element{menu?window->second.menu:object.window,menu?0U:object.id,
                                           child,menu};
            if(!element_exists(element))return finish(invalid);
            return finish(write_identity(element,arg(2),arg(3)));
        }
        if(enumerator){
            if(!gui_.windows.contains(object.window))return finish(0x80070578U);
            auto& position=found->second.position;
            if(name=="AccEnum.Reset"){position=0;return finish(0);}
            if(name=="AccEnum.Clone"){
                if(!arg(1))return finish(pointer_error);
                put(arg(1),0);
                const auto copy=create_view(object);
                bridge.objects.at(copy).position=position;
                put(arg(1),copy+unit);
                return finish(0);
            }
            const auto list=children(object);
            const bool menu=object.id==menu_object;
            const auto items=gui_.menus.find(menu?gui_.windows.at(object.window).menu:0);
            if(menu && items==gui_.menus.end())return finish(0x80070578U);
            const auto size=menu?items->second.size():list.size();
            const auto requested=static_cast<std::uint32_t>(arg(1));
            const auto start=std::min(position,size);
            const auto count=std::min<std::size_t>(requested,size-start);
            if(name=="AccEnum.Next"){
                if(arg(3))memory.store(GuestAddress{arg(3)},32,0);
                if(!arg(2) || (!arg(3) && requested!=1))return finish(pointer_error);
                memory.check(GuestAddress{arg(2)},count*variant_size,Access::Write);
                std::size_t written=0;
                try{
                    for(;written<count;++written){
                        if(menu)variant(arg(2)+written*variant_size,3,start+written+1);
                        else variant(arg(2)+written*variant_size,9,create_view(list[start+written]));
                    }
                }catch(const std::bad_alloc&){
                    for(std::size_t i=0;i<written;++i){
                        const auto at=arg(2)+i*variant_size;
                        const auto child=memory.load(GuestAddress{at+8},bits);
                        bridge.objects.erase(child);(void)free_heap(memory,child,state);variant(at,0,0);
                    }
                    throw;
                }
                if(arg(3))memory.store(GuestAddress{arg(3)},32,count);
            }
            position=start+count;
            return finish(count==requested?0:1);
        }
        if(name=="IAccessible.GetTypeInfoCount"){if(!arg(1))return finish(pointer_error);memory.store(GuestAddress{arg(1)},32,0);return finish(0);}
        if(name=="IAccessible.GetTypeInfo"){if(!arg(3))return finish(pointer_error);put(arg(3),0);return finish(0x8002000bU);}
        if(name=="IAccessible.GetIDsOfNames" || name=="IAccessible.Invoke")return finish(not_implemented);
        if(!gui_.windows.contains(object.window))return finish(0x80070578U);
        const auto list=children(object);
        const bool menu=object.id==menu_object;
        const auto menu_handle=menu?gui_.windows.at(object.window).menu:0;
        const auto menu_items=gui_.menus.find(menu_handle);
        if(menu && menu_items==gui_.menus.end())return finish(0x80070578U);
        const auto child_count=menu?menu_items->second.size():list.size();
        if(name=="IAccessible.get_accChildCount"){if(!arg(1))return finish(pointer_error);memory.store(GuestAddress{arg(1)},32,child_count);return finish(0);}
        if(name=="IAccessible.get_accParent"){
            if(!arg(1))return finish(pointer_error);put(arg(1),0);
            if(object.id){put(arg(1),create_view(Object{object.window,0,1,object.proxy_class}));return finish(0);}
            const auto parent=gui_.windows.at(object.window).parent;if(!gui_.windows.contains(parent))return finish(1);put(arg(1),create(parent,0xfffffffcU));return finish(0);
        }
        if(name=="IAccessible.get_accFocus"){
            if(!arg(1))return finish(pointer_error);variant(arg(1),0,0);
            if(gui_.focus==object.window){variant(arg(1),3,0);return finish(0);}
            for(const auto& child:list)if(child.window==gui_.focus){variant(arg(1),9,create_view(child));return finish(0);}return finish(1);
        }
        Object target=object;
        std::uint32_t child_id=0;
        if(service.aggregate_arguments){
            const auto index=static_cast<unsigned>(std::countr_zero(service.aggregate_arguments));const auto at=arg(index);
            if(!at || memory.load(GuestAddress{at},16)!=3)return finish(invalid);const auto child=static_cast<std::int32_t>(memory.load(GuestAddress{at+8},32));
            if(child<0 || static_cast<std::size_t>(child)>child_count)return finish(invalid);
            child_id=static_cast<std::uint32_t>(child);
            if(child && !menu)target=list[static_cast<std::size_t>(child)-1];
        }
        const auto& w=gui_.windows.at(target.window);const auto& cls=target.proxy_class?*target.proxy_class:gui_control_class(w);
        const auto default_button=[&]() -> std::uint64_t {
            if(menu)return 0;
            if(cls==u"button" && (w.style&15U)!=7U)return target.window;
            if(w.dialog && w.default_id){
                const auto found=std::ranges::find_if(gui_.windows,[&](const auto& entry){
                    return entry.second.parent==target.window && entry.second.id==w.default_id &&
                           gui_control_class(entry.second)==u"button" && !entry.second.destroying;
                });
                if(found!=gui_.windows.end())return found->first;
            }
            return 0;
        };
        if(name=="IAccessible.get_accChild"){
            if(!arg(2))return finish(pointer_error);put(arg(2),0);if(!child_id)return finish(invalid);
            if(menu)return finish(1);
            put(arg(2),create_view(target));return finish(0);
        }
#include "windows_msaa_property_read.inc"
        const auto rectangle=[&](const Object& value){const auto& window=gui_.windows.at(value.window);auto origin=gui_client_origin(gui_,value.id?value.window:window.parent);const auto outer=gui_outer_size(window);if(!value.id){origin[0]+=window.x;origin[1]+=window.y;}return std::array<std::int64_t,4>{origin[0],origin[1],value.id?window.width:outer[0],value.id?window.height:outer[1]};};
#include "windows_msaa_window_actions.inc"
        if(menu)return finish(not_implemented);
        if(name=="IAccessible.accLocation"){
            const auto rect=rectangle(target);for(unsigned i=1;i<=4;++i){if(!arg(i))return finish(pointer_error);memory.check(GuestAddress{arg(i)},4,Access::Write);}for(unsigned i=0;i<4;++i)memory.store(GuestAddress{arg(i+1)},32,static_cast<std::uint32_t>(rect[i]));return finish(0);
        }
        if(name=="IAccessible.accHitTest"){
            if(!arg(3))return finish(pointer_error);variant(arg(3),0,0);const auto x=static_cast<std::int32_t>(arg(1)),y=static_cast<std::int32_t>(arg(2));
            const auto contains=[&](const Object& item){const auto r=rectangle(item);return gui_.windows.at(item.window).visible && x>=r[0] && y>=r[1] && x<r[0]+r[2] && y<r[1]+r[3];};
            if(!contains(object))return finish(1);for(auto it=list.rbegin();it!=list.rend();++it)if(contains(*it)){variant(arg(3),9,create_view(*it));return finish(0);}variant(arg(3),3,0);return finish(0);
        }
        return finish(not_implemented);
    }catch(const std::bad_alloc&){return finish(0x8007000eU);}
    catch(const std::invalid_argument&){return finish(invalid);}
    catch(const MemoryFault&){return finish(invalid);}
}
}
