#include "ansi_codepage.hpp"
#include "ddcci_windows.hpp"
#include "guest_counted_string.hpp"
#include "mccs_windows.hpp"
#include "service_callback_task.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/security_descriptor.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/serial.hpp"
#include "x64arm/windows_raw_input.hpp"
#include "x64arm/usb.hpp"
#include "x64arm/windows_guid.hpp"
#include "x64arm/windows_icon.hpp"
#include "x64arm/windows_system_paths.hpp"
#include "x64arm/windows_version.hpp"
#include "x64arm/security_descriptor.hpp"
#include "windows_display_identity.hpp"
#include "x64arm/windows_default_environment.hpp"
#include "registry_text_view.hpp"
#include "setup_driver_store.hpp"
#include "bluetooth_windows.hpp"
#include "windows_sddl.hpp"
#include "token_elevation.hpp"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <set>

namespace x64arm {
namespace {
constexpr WindowsGuid smart_card_reader_class{0x30,0x52,0xdd,0x50,0x8a,0xba,0xd1,0x11,0xbf,0x5d,0,0,0xf8,0x05,0xf5,0x30};
constexpr std::uint32_t install_device_dif=2,do_default_class_action=0xe000020eU;
struct DeviceNode {
    std::u16string id,enumerator,service,class_guid,interface_path,port_name;
    std::uint32_t parent{},status{},problem{};
    bool present{true};
    std::map<std::uint32_t,std::pair<std::u16string,RegistryValue>> properties;
    // 驅動軟體鍵（Control\Class\{guid}\0000）專屬值，例如 WDDM 的 OpenCLDriverName。
    std::map<std::u16string,RegistryValue> software;
    // 硬體鍵（Enum\<id>\Device Parameters）專屬值，例如監視器的 EDID。非空的節點才使用該鍵，且只寫這些值。
    std::map<std::u16string,RegistryValue> hardware;
    // 驅動鍵的執行個體編號（Control\Class\{guid}\<編號>）。
    std::u16string driver_instance{u"0000"};
    std::array<std::uint8_t,16> guid{};
    std::array<std::uint8_t,16> interface_guid{};
    std::vector<std::array<std::uint8_t,16>> interface_aliases;
    // SetupDiCreateDeviceInfo 建立、尚未 DIF_REGISTERDEVICE 的元素只屬於該集合；setup_created 表示可由 SetupAPI 移除。
    std::uint64_t pending_set{};bool setup_created{};
    // CM_Create_DevNode(CM_CREATE_DEVNODE_PHANTOM) 建立的不存在 devnode；與登錄同步時保留此狀態（只在建立的程序內）。
    bool phantom{};
};
bool supports_interface(const DeviceNode& node,const std::array<std::uint8_t,16>& guid){return node.interface_guid==guid || std::find(node.interface_aliases.begin(),node.interface_aliases.end(),guid)!=node.interface_aliases.end();}
std::u16string folded(std::u16string value){for(auto& ch:value)if(ch>=u'A' && ch<=u'Z')ch+=32;return value;}
std::u16string guid_name(const std::array<std::uint8_t,16>& guid){
    constexpr char16_t digits[]=u"0123456789abcdef";constexpr std::array<unsigned,16> order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};std::u16string text=u"{";
    for(unsigned i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10)text+=u'-';const auto byte=guid[order[i]];text+=digits[byte>>4];text+=digits[byte&15U];}return text+u"}";
}
std::vector<std::uint8_t> property_bytes(const RegistryValue& value,bool wide){
    if(wide || (value.type!=1 && value.type!=7))return value.bytes;
    std::u16string text;for(std::size_t at=0;at+1<value.bytes.size();at+=2)text.push_back(static_cast<char16_t>(value.bytes[at]|(static_cast<unsigned>(value.bytes[at+1])<<8)));
    const auto encoded=utf16_to_utf8(text);return {encoded.begin(),encoded.end()};
}
void text_property(DeviceNode& node,std::uint32_t property,std::u16string name,std::u16string value,bool multiple=false){
    if(multiple)value.push_back(0);RegistryValue data;data.type=multiple?7U:1U;data.bytes=utf16_bytes(value);data.display_name=name;
    node.properties.emplace(property,std::pair{std::move(name),std::move(data)});
}
void number_property(DeviceNode& node,std::uint32_t property,std::u16string name,std::uint32_t value){
    RegistryValue data;data.type=4;for(unsigned shift=0;shift<32;shift+=8)data.bytes.push_back(static_cast<std::uint8_t>(value>>shift));data.display_name=name;
    node.properties.emplace(property,std::pair{std::move(name),std::move(data)});
}
#include "windows_device_properties.inc"
// Enum key 值名稱與 CM_DRP 編號（SPDRP+1）的對應；註冊裝置的屬性以這些名稱保存與重建。
constexpr std::array<std::pair<std::uint32_t,std::u16string_view>,19> setup_property_names{{
    {1,u"DeviceDesc"},{2,u"HardwareID"},{3,u"CompatibleIDs"},{5,u"Service"},{8,u"Class"},{9,u"ClassGUID"},{10,u"Driver"},{11,u"ConfigFlags"},{12,u"Mfg"},
    {13,u"FriendlyName"},{14,u"LocationInformation"},{16,u"Capabilities"},{18,u"UpperFilters"},{19,u"LowerFilters"},{0x1a,u"DeviceType"},{0x1b,u"Exclusive"},
    {0x1c,u"DeviceCharacteristics"},{0x1e,u"UINumberDescFormat"},{0x22,u"RemovalPolicy"}}};
std::u16string property_text(const DeviceNode& node,std::uint32_t property){
    std::u16string text;const auto found=node.properties.find(property);if(found==node.properties.end())return text;const auto& bytes=found->second.second.bytes;
    for(std::size_t i=0;i+1<bytes.size();i+=2){const auto c=static_cast<char16_t>(bytes[i]|(std::uint16_t{bytes[i+1]}<<8));if(!c)break;text.push_back(c);}return text;
}
// SetupAPI 建立的 root 裝置沒有宿主硬體：停用為 CM_PROB_DISABLED；已安裝驅動但無原生後端可載入為
// CM_PROB_DRIVER_FAILED_LOAD；尚未安裝驅動為 CM_PROB_FAILED_INSTALL。
std::uint32_t setup_problem(const DeviceNode& node){
    if(const auto flags=node.properties.find(11);flags!=node.properties.end() && flags->second.second.bytes.size()==4 && (flags->second.second.bytes[0]&1U))return 22;
    return node.properties.contains(10)?39U:28U;
}
// 寫入一個登錄鍵：display_path 為含根代碼的原始大小寫路徑；values 覆寫、remove 刪除，其餘值保留。
std::uint32_t write_registry_key_locked(RegistryState& registry,RegistryTransaction& transaction,const std::u16string& display_path,
                                 const std::vector<std::pair<std::u16string,RegistryValue>>& values,const std::vector<std::u16string>& remove,std::size_t limit){
    const auto before=registry;const auto path=folded(display_path);
    for(std::size_t end=1;;end=path.find(u'\\',end+1)){
        const auto key=path.substr(0,end==path.npos?path.size():end);
        if(registry.keys.try_emplace(key).second && key.size()>1){const auto start=key.find_last_of(u'\\')+1;registry.display_names[key]=display_path.substr(start,key.size()-start);}
        if(end==path.npos)break;
    }
    if(registry.keys.size()>4096){registry=before;return 8;} // 與登錄檔載入的索引上限一致（超過時下次載入會失敗）。
    auto& entries=registry.keys[path];
    for(const auto& name:remove)if(const auto old=entries.find(folded(name));old!=entries.end()){registry.bytes-=old->second.bytes.size();--registry.values;entries.erase(old);}
    for(const auto& [name,value]:values){
        const auto key=folded(name);if(const auto old=entries.find(key);old!=entries.end()){registry.bytes-=old->second.bytes.size();--registry.values;}
        if(registry.bytes+value.bytes.size()>limit || registry.values>=4096){registry=before;return 8;}
        entries.insert_or_assign(key,value);registry.bytes+=value.bytes.size();++registry.values;
    }
    if(const auto error=transaction.commit();error){registry=before;return error;}return 0;
}
std::uint32_t write_registry_key(RegistryState& registry,const std::filesystem::path& file,const std::u16string& display_path,
                                 const std::vector<std::pair<std::u16string,RegistryValue>>& values,const std::vector<std::u16string>& remove,std::size_t limit){
    RegistryTransaction transaction(registry,file);if(transaction.error)return transaction.error;
    return write_registry_key_locked(registry,transaction,display_path,values,remove,limit);
}
// 刪除登錄鍵與子鍵：_locked 版本用於呼叫者已持有可寫交易時（不可再開巢狀交易）。
std::uint32_t erase_registry_tree_locked(RegistryState& registry,RegistryTransaction& transaction,const std::u16string& display_path){
    const auto before=registry;const auto path=folded(display_path),prefix=path+u"\\";
    const auto drop=[&](auto item){for(const auto& [value_name,value]:item->second){(void)value_name;registry.bytes-=value.bytes.size();--registry.values;}
        registry.security_descriptors.erase(item->first);registry.display_names.erase(item->first);registry.modified_times.erase(item->first);registry.classes.erase(item->first);registry.volatile_keys.erase(item->first);return registry.keys.erase(item);};
    for(auto item=registry.keys.lower_bound(prefix);item!=registry.keys.end() && item->first.starts_with(prefix);)item=drop(item);
    if(const auto item=registry.keys.find(path);item!=registry.keys.end())drop(item);
    if(const auto error=transaction.commit();error){registry=before;return error;}return 0;
}
std::uint32_t erase_registry_tree(RegistryState& registry,const std::filesystem::path& file,const std::u16string& display_path){
    RegistryTransaction transaction(registry,file);if(transaction.error)return transaction.error;
    return erase_registry_tree_locked(registry,transaction,display_path);
}
// devnode 屬性寫入 Enum\<instance>：對應 CM_DRP 的值覆寫或刪除，客體自行寫入的其他值保留。
std::uint32_t write_enum_key(RegistryState& registry,const std::filesystem::path& file,const DeviceNode& node,std::size_t limit){
    std::vector<std::pair<std::u16string,RegistryValue>> values;std::vector<std::u16string> remove;
    for(const auto& [property,value_name]:setup_property_names){(void)property;remove.emplace_back(value_name);}
    for(const auto& [property,entry]:node.properties)if(property!=23)values.emplace_back(entry.first,entry.second);
    return write_registry_key(registry,file,std::u16string(1,2)+u"\\SYSTEM\\CurrentControlSet\\Enum\\"+node.id,values,remove,limit);
}
// 在同一筆登錄交易內讀取與追加，避免兩個客體程序同時加入 ID 時覆蓋對方。
std::uint32_t append_device_id(RegistryState& registry,const std::filesystem::path& file,DeviceNode& node,
                               bool compatible,const std::u16string& id,std::size_t limit){
    const unsigned property=compatible?3:2;
    const std::u16string name=compatible?u"CompatibleIDs":u"HardwareID";
    const auto path=std::u16string(1,2)+u"\\SYSTEM\\CurrentControlSet\\Enum\\"+node.id;
    RegistryTransaction transaction(registry,file);
    if(transaction.error)return 0x1d; // CR_REGISTRY_ERROR
    const RegistryValue* previous=nullptr;
    const auto key=registry.keys.find(folded(path));
    if(key!=registry.keys.end()){
        const auto value=key->second.find(folded(name));
        if(value!=key->second.end())previous=&value->second;
    }else if(node.setup_created)return 13; // 在取得登錄鎖之前已被移除
    if(!previous && !node.setup_created){
        const auto base=node.properties.find(property);
        if(base!=node.properties.end())previous=&base->second.second;
    }
    std::u16string list;
    std::size_t count=0;
    if(previous){
        if(previous->type!=7 || previous->bytes.size()%2 || previous->bytes.size()>2048)return 31;
        for(std::size_t at=0;at<previous->bytes.size();at+=2)
            list.push_back(static_cast<char16_t>(previous->bytes[at]|(previous->bytes[at+1]<<8)));
        // REG_MULTI_SZ 的空列可只有一個終止字元。
        if(list.empty() || list.back()!=0)return 31;
        const auto wanted=registry_text_fold(id);
        std::size_t at=0;
        bool duplicate=false;
        while(at<list.size() && list[at]){
            const auto end=list.find(char16_t{},at);
            duplicate|=registry_text_fold(list.substr(at,end-at))==wanted;
            ++count;
            at=end+1;
        }
        if(at==list.size() || list.find_first_not_of(char16_t{},at)!=list.npos)return 31;
        if(duplicate)return 0;
        list.resize(at);
    }
    if(count>=64 || list.size()+id.size()+2>1024)return 0x1a;
    list+=id;
    list.push_back(0);
    RegistryValue value;value.type=7;value.display_name=name;value.bytes=utf16_bytes(list);
    std::vector<std::pair<std::u16string,RegistryValue>> values;
    if(key==registry.keys.end())
        for(const auto& [index,entry]:node.properties)if(index!=property)values.push_back(entry);
    values.emplace_back(name,value);
    const auto error=write_registry_key_locked(registry,transaction,path,values,{},limit);
    if(error)return error==8?2:0x1d;
    node.properties.insert_or_assign(property,std::pair{name,std::move(value)});
    return 0;
}
// 驅動鍵與硬體鍵的摺疊路徑。有 hardware 值表的節點使用 Device Parameters；其餘節點維持 Enum\<id>，在同一鍵讀取屬性。
std::u16string device_key_path(const DeviceNode& node,bool driver){
    return folded(std::u16string(1,2)+(driver?u"\\system\\currentcontrolset\\control\\class\\"+node.class_guid+u"\\"+node.driver_instance:
        u"\\system\\currentcontrolset\\enum\\"+node.id+(node.hardware.empty()?u"":u"\\device parameters")));
}
// 同步 hardware 值表：內容相同只走唯讀交易（沿用登錄快取），不同才寫入，讓顯示器尺寸改變時覆寫舊值。
// 登錄交易持有跨程序鎖，不可巢狀；呼叫端須在開啟自己的交易之前呼叫。
std::uint32_t sync_hardware_key(RegistryState& registry,const std::filesystem::path& file,RegistryStoreCache* cache,const DeviceNode& node,std::size_t limit){
    {
        RegistryTransaction view(registry,file,cache,true);if(view.error)return view.error;
        const auto key=registry.keys.find(device_key_path(node,false));
        if(key!=registry.keys.end() && std::all_of(node.hardware.begin(),node.hardware.end(),[&](const auto& item){
            const auto value=key->second.find(item.first);return value!=key->second.end() && value->second==item.second;}))return 0;
    }
    const std::vector<std::pair<std::u16string,RegistryValue>> values(node.hardware.begin(),node.hardware.end());
    return write_registry_key(registry,file,std::u16string(1,2)+u"\\SYSTEM\\CurrentControlSet\\Enum\\"+node.id+u"\\Device Parameters",values,{},limit);
}
#include "windows_device_interface_properties.inc"
}
struct DeviceConfigurationState {
    std::map<std::uint32_t,DeviceNode> nodes;
    // CM_Connect_Machine 取得的本機 HMACHINE（客體堆積上的唯一位址），由 CM_Disconnect_Machine 釋放。
    std::set<std::uint64_t> machines;
    std::map<input::Guid,std::uint32_t> hid_nodes;
    std::map<std::u16string,std::uint32_t> bluetooth_nodes;
    // 監視器：顯示器序號（0 起算）→ devnode，拔除後保留為不存在；monitors 為最近一次同步的顯示器狀態。
    std::vector<std::uint32_t> monitor_nodes;
    std::vector<GuiMonitor> monitors;
    std::map<std::uint64_t,std::shared_ptr<ddcci::Channel>> physical_monitors;
    // USB：IOKit registry ID／介面編號 → devnode，主控制器 locationID → devnode；拔除後保留為不存在。
    std::optional<std::vector<usb::Device>> usb_snapshot;
    std::vector<std::pair<std::string,std::uint32_t>> usb_paths; // IOService 路徑 → USB devnode
    std::map<std::u16string,usb::Target> usb_targets;           // 摺疊後的裝置介面路徑 → 開啟目標
    std::map<std::uint64_t,std::uint32_t> usb_nodes;std::map<std::pair<std::uint64_t,unsigned>,std::uint32_t> usb_interfaces;std::map<std::uint32_t,std::uint32_t> usb_controllers;
    std::uint32_t next_dynamic_node{0x30000};
    struct InfoSet {
        struct Interface {std::uint32_t node{};std::array<std::uint8_t,16> guid{};};
        std::vector<std::uint32_t> nodes;
        std::map<std::uint64_t,Interface> interfaces;
        std::array<std::uint8_t,16> class_guid{};bool filtered{};
        std::map<std::pair<std::uint32_t,std::uint32_t>,std::vector<driver_store::Model>> driver_lists;
        std::map<std::uint32_t,std::vector<std::uint8_t>> install_params; // 0 為整個集合的類別安裝參數。
        // SetupDi(Get|Set)DeviceInstallParams：0 為整個集合；元素沒有自己的參數時沿用集合的參數。
        struct InstallParams {std::uint32_t flags{},flags_ex{},reserved{};std::uint64_t parent{},handler{},context{},queue{},class_reserved{};std::u16string driver_path;};
        std::map<std::uint32_t,InstallParams> device_install;
        // SetupDiSetSelectedDevice 的選取元素；SetupDiSetSelectedDriver／SelectBestCompatDrv 的選取驅動（元素 0 為整個集合）→（清單型別, token）。
        std::optional<std::uint32_t> selected_device;
        std::map<std::uint32_t,std::pair<std::uint32_t,std::uint64_t>> selected_drivers;
    };
    std::map<std::uint64_t,InfoSet> sets;
    // DevGetObjects／DevGetObjectProperties 配置的結果區塊（程序堆積），DevFreeObjects／DevFreeObjectProperties 釋放。
    std::set<std::uint64_t> query_blocks;
    // DevCreateObjectQuery 的非同步查詢：建立時取得結果區塊，執行緒池的 internal-devquery Deliver 依序送出回呼；delivering 為正在回呼的執行緒。
    struct Query {std::uint64_t callback{},context{},block{},delivering{};std::uint32_t count{},flags{},next{};bool closed{},completed{},running{},closed_sent{};};
    std::map<std::uint64_t,Query> queries;std::uint64_t next_query{0x6e000000};
    std::uint64_t next_set{0x69000000};
    std::uint64_t next_interface{0x6b000000};
    std::uint64_t next_driver{0x6d000000};
    struct Event {std::uint32_t action{};std::vector<std::uint8_t> bytes;};
    struct Notification {
        std::uint32_t type{},flags{};std::array<std::uint8_t,16> guid{};
        std::u16string instance;std::uint64_t callback{},context{},window{},payload{},work{};
        bool wide{},closing{};std::map<std::uint32_t,bool> present;
        std::deque<Event> pending;
    };
    std::map<std::uint64_t,Notification> notifications;
    std::uint64_t next_notification{0x6c000000},poll_deadline{};
};
namespace {
std::optional<std::uint32_t> setup_device_member(const DeviceConfigurationState& configuration,
        const DeviceConfigurationState::InfoSet& set,const GuestMemory& memory,std::uint64_t handle,
        std::uint64_t pointer,bool x86){
    if(!pointer || memory.load(GuestAddress{pointer},32)!=(x86?28U:32U))return {};
    const auto node=static_cast<std::uint32_t>(memory.load(GuestAddress{pointer+20},32));
    if(!configuration.nodes.contains(node) || memory.load(GuestAddress{pointer+24},x86?32:64)!=handle ||
        std::ranges::find(set.nodes,node)==set.nodes.end())return {};
    return node;
}
// 監視器掛在顯示配接器下；沒有配接器時掛在 root。
std::uint32_t monitor_parent_node(const DeviceConfigurationState& config){return config.nodes.contains(2)?2U:1U;}
// 通知條件涵蓋監視器：全部介面類別、監視器介面、全部執行個體或指定的監視器執行個體。
bool watches_monitor_nodes(const DeviceConfigurationState::Notification& n){
    if(n.type==0)return (n.flags&1U)!=0 || n.guid==display_identity::monitor_interface_guid;
    return n.type==2 && ((n.flags&2U)!=0 || folded(n.instance).starts_with(display_identity::monitor_instance_prefix));
}
// 監視器節點與 EnumDisplayDevices 共用 gui_monitors() 的序號（第 n 台＝\\.\DISPLAYn）。每台保持穩定代號，
// 拔除後比照序列埠保留為不存在，讓集合與通知看到同一個移除狀態；顯示器狀態未變時不重建。
// 取得 monitors 在原生 GUI 下會建立延遲的 AppKit，由呼叫端依可見性決定是否同步（見 sees_monitor_nodes）。
void sync_monitor_nodes(DeviceConfigurationState& config,const std::vector<GuiMonitor>& monitors){
    if(config.monitors==monitors)return;
    const bool initial=config.monitor_nodes.empty();
    for(std::size_t index=0;index<monitors.size();++index){
        if(index>=config.monitor_nodes.size()){
            while(config.nodes.contains(config.next_dynamic_node)){if(config.next_dynamic_node==UINT32_MAX)throw std::bad_alloc{};++config.next_dynamic_node;}
            if(config.next_dynamic_node==UINT32_MAX)throw std::bad_alloc{};config.monitor_nodes.push_back(config.next_dynamic_node++);
        }
        const auto number=static_cast<std::uint32_t>(index+1);const auto& monitor=monitors[index];
        DeviceNode node;node.id=display_identity::monitor_instance(number);node.enumerator=u"DISPLAY";node.parent=monitor_parent_node(config);
        node.present=true;node.status=0x000aU; // DN_DRIVER_LOADED｜DN_STARTED；由顯示配接器列舉，不是 root 裝置。
        node.class_guid=display_identity::monitor_class_name;node.guid=display_identity::monitor_class_guid;node.driver_instance=display_identity::monitor_driver_instance(number);
        node.interface_guid=display_identity::monitor_interface_guid;node.interface_path=display_identity::monitor_interface_path(number);
        text_property(node,1,u"DeviceDesc",std::u16string(display_identity::monitor_name));text_property(node,2,u"HardwareID",u"MONITOR\\"+display_identity::monitor_hardware_id(number),true);
        text_property(node,8,u"Class",u"Monitor");text_property(node,9,u"ClassGUID",node.class_guid);text_property(node,10,u"Driver",node.class_guid+u"\\"+node.driver_instance);
        text_property(node,23,u"EnumeratorName",node.enumerator);
        // display_name 必須保留大寫 EDID：客體會以區分大小寫的比對尋找這個值名稱。
        const auto edid=display_identity::monitor_edid(number,static_cast<std::uint32_t>(monitor.rect[2]-monitor.rect[0]),static_cast<std::uint32_t>(monitor.rect[3]-monitor.rect[1]),monitor.refresh);
        RegistryValue value;value.type=3;value.bytes.assign(edid.begin(),edid.end());value.display_name=u"EDID";node.hardware.emplace(u"edid",std::move(value));
        config.nodes.insert_or_assign(config.monitor_nodes[index],std::move(node));
    }
    for(std::size_t index=monitors.size();index<config.monitor_nodes.size();++index){auto& removed=config.nodes.at(config.monitor_nodes[index]);removed.present=false;removed.status=0x2401;removed.problem=45;}
    // 首次建立是延遲盤點，不是熱插拔：併入既有通知的基準快照，不發抵達事件。之後新增的監視器才算真正的抵達。
    if(initial)for(auto& [owner,n]:config.notifications){(void)owner;for(const auto handle:config.monitor_nodes)n.present.emplace(handle,true);}
    config.monitors=monitors;
}
}
std::optional<std::uint32_t> WindowsServices::invoke_smart_card_class_installer(GuestState& state,GuestMemory& memory,
        const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](std::uint32_t error){arg.return_to(state,error);return std::optional<std::uint32_t>{};};
    if(!device_configuration_)return finish(6);
    const auto& configuration=*device_configuration_;
    const auto set=configuration.sets.find(arg(1));
    if(set==configuration.sets.end())return finish(6);
    try{
        std::optional<std::uint32_t> device;
        if(arg(2)){
            if(memory.load(GuestAddress{arg(2)},32)!=(x86_?28U:32U))return finish(1784);
            device=setup_device_member(configuration,set->second,memory,arg(1),arg(2),x86_);
            if(!device)return finish(87);
        }
        if(arg(0)!=install_device_dif)return finish(do_default_class_action);
        if(!device)return finish(87);
        // 使用集合內真正的類別，SP_DEVINFO_DATA 中的 GUID 不能替裝置變更類別。
        if(configuration.nodes.at(*device).guid!=smart_card_reader_class)return finish(do_default_class_action);
        initialize_tokens();
        if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))return finish(5);
        const auto error=start_smart_card_resource_manager();
        return finish(error?error:do_default_class_action);
    }catch(const MemoryFault&){return finish(1784);}
    catch(const SecurityDescriptorError& error){return finish(error.code);}
    catch(const std::bad_alloc&){return finish(8);}
}
// 裝置驅動程式綁定：DiInstallDriver（windows_driver_packages.inc）與 DiInstallDevice、DiRollbackDriver、DiShowUpdateDevice
//（windows_device_driver_install.inc）共用。功能由原生後端提供，不執行 INF 安裝段落與核心驅動：SetupAPI 建立的 root 虛擬裝置配置
// Control\Class\{guid}\NNNN 並改寫 Enum 鍵的類別、描述與製造商，沒有可載入的原生後端（CM_PROB_DRIVER_FAILED_LOAD）；原生裝置沿用既有
// Driver 鍵，類別由宿主功能決定。驅動軟體鍵寫入 DriverDesc、ProviderName、MatchingDeviceId、InfPath、InfSection、DriverDate、DriverVersion。
// 備份驅動：綁定時 backup 為 true、裝置目前的驅動運作正常（沒有問題碼）且換成不同套件，被換掉的驅動（InfPath、InfSection、
// MatchingDeviceId）記在 HKLM\SYSTEM\CurrentControlSet\Control\x64arm\DriverBackup\<執行個體 ID，'\' 改為 '#'>，每個裝置只保留一個。
namespace {
const std::u16string& driver_class_root(){static const std::u16string root=std::u16string(1,2)+u"\\SYSTEM\\CurrentControlSet\\Control\\Class\\";return root;}
std::u16string driver_backup_path(const DeviceNode& node){
    auto id=node.id;std::replace(id.begin(),id.end(),u'\\',u'#');return std::u16string(1,2)+u"\\SYSTEM\\CurrentControlSet\\Control\\x64arm\\DriverBackup\\"+id;
}
std::u16string registry_string(const RegistryValue& value){
    std::u16string text;for(std::size_t i=0;i+1<value.bytes.size();i+=2){const auto c=static_cast<char16_t>(value.bytes[i]|(std::uint16_t{value.bytes[i+1]}<<8));if(!c)break;text.push_back(c);}return text;
}
std::pair<std::u16string,RegistryValue> registry_text_entry(std::u16string name,std::u16string_view value){
    RegistryValue data;data.type=1;data.bytes=utf16_bytes(value);data.display_name=name;return {std::move(name),std::move(data)};
}
// 一個登錄鍵的值（名稱已摺疊）；鍵不存在時為空。
std::map<std::u16string,RegistryValue> registry_key_values(RegistryState& registry,const std::filesystem::path& file,const std::u16string& path){
    RegistryTransaction view(registry,file,nullptr,true);const auto key=registry.keys.find(folded(path));
    return key==registry.keys.end()?std::map<std::u16string,RegistryValue>{}:key->second;
}
std::u16string registry_key_text(const std::map<std::u16string,RegistryValue>& values,std::u16string_view name){
    const auto found=values.find(std::u16string(name));return found==values.end()?std::u16string{}:registry_string(found->second);
}
// devnode 的硬體 ID（2）或相容 ID（3），摺疊為小寫。
std::vector<std::u16string> device_ids(const DeviceNode& node,std::uint32_t property){
    std::vector<std::u16string> list;const auto found=node.properties.find(property);if(found==node.properties.end())return list;std::u16string item;const auto& bytes=found->second.second.bytes;
    for(std::size_t i=0;i+1<bytes.size();i+=2){const auto c=static_cast<char16_t>(bytes[i]|(std::uint16_t{bytes[i+1]}<<8));if(c)item.push_back(c);else if(!item.empty()){list.push_back(folded(item));item.clear();}}
    if(!item.empty())list.push_back(folded(item));
    return list;
}
// 目前綁定的驅動 INF（驅動軟體鍵的 InfPath，摺疊）；沒有綁定時為空。
std::u16string bound_inf(RegistryState& registry,const std::filesystem::path& file,const DeviceNode& node){
    const auto driver=property_text(node,10);if(driver.empty())return {};
    return folded(registry_key_text(registry_key_values(registry,file,driver_class_root()+driver),u"infpath"));
}
// 驅動模型對裝置的符合等級：硬體 ID 優先於相容 ID，愈前面的 ID 等級愈高（硬體 ID 為索引，相容 ID 為 0x1000＋索引）；不符合時為空。
std::optional<std::pair<std::size_t,std::u16string>> driver_match(const driver_store::Model& model,const std::vector<std::u16string>& hardware,const std::vector<std::u16string>& compatible){
    for(std::size_t rank=0;rank<hardware.size()+compatible.size();++rank){
        const auto& id=rank<hardware.size()?hardware[rank]:compatible[rank-hardware.size()];
        if(std::find(model.ids.begin(),model.ids.end(),id)!=model.ids.end())return std::pair{rank<hardware.size()?rank:0x1000+rank,id};
    }
    return std::nullopt;
}
// driver store（%windir%\INF）中符合裝置的驅動，依符合等級、日期、版本排序（較佳者在前）；原生裝置只接受與裝置類別相同的驅動。
struct DriverCandidate {driver_store::Model model;std::u16string matched;std::size_t rank{};};
std::vector<DriverCandidate> driver_candidates(ReadOnlyFiles& fs,const DeviceNode& node){
    const auto hardware=device_ids(node,2),compatible=device_ids(node,3);std::vector<DriverCandidate> result;
    for(const auto& file:driver_store::inf_files(fs,std::u16string(driver_store::inf_directory)))for(auto& model:driver_store::models(fs,file,false)){
        if(!node.setup_created && model.class_guid!=node.guid)continue;
        if(auto match=driver_match(model,hardware,compatible)){if(result.size()>=4096)throw driver_store::Error{8};result.push_back({std::move(model),std::move(match->second),match->first});}
    }
    std::stable_sort(result.begin(),result.end(),[](const auto& a,const auto& b){
        if(a.rank!=b.rank)return a.rank<b.rank;if(a.model.date!=b.model.date)return a.model.date>b.model.date;return a.model.version>b.model.version;});
    return result;
}
}
std::uint32_t WindowsServices::bind_device_driver(std::uint32_t handle,const driver_store::Model& model,const std::u16string& matched,bool backup){
    auto& node=device_configuration_->nodes.at(handle);
    std::u16string driver=property_text(node,10);const auto previous_driver=driver;
    if(!node.setup_created && driver.empty())return 50; // 原生裝置沒有驅動軟體鍵：功能由宿主決定，不能另行綁定。
    if(!node.setup_created && model.class_guid!=node.guid)return 0xe0000201U; // ERROR_CLASS_MISMATCH：原生裝置的類別不可改變
    const auto oem=driver_store::leaf_of(model.filename),current=bound_inf(runtime_.registry,registry_file_,node);
    // 換掉運作正常的驅動前先讀出它的套件資訊，綁定成功後才寫成備份。
    std::vector<std::pair<std::u16string,RegistryValue>> saved;
    if(backup && !current.empty() && current!=folded(oem) && !node.problem){
        const auto values=registry_key_values(runtime_.registry,registry_file_,driver_class_root()+driver);
        saved={registry_text_entry(u"InfPath",registry_key_text(values,u"infpath")),registry_text_entry(u"InfSection",registry_key_text(values,u"infsection")),
               registry_text_entry(u"MatchingDeviceId",registry_key_text(values,u"matchingdeviceid"))};
    }
    if(model.class_guid==smart_card_reader_class)
        if(const auto error=start_smart_card_resource_manager())return error;
    if(node.setup_created){
        const auto inf=driver_store::parse(*driver_store::read_file(filesystem_,model.filename));
        const auto class_name=driver_store::expand(inf,driver_store::value(inf,u"version",u"class"));
        const auto guid_text=guid_name(model.class_guid);
        if(driver.empty() || folded(driver.substr(0,driver.find(u'\\')))!=guid_text){
            driver.clear();RegistryTransaction view(runtime_.registry,registry_file_,nullptr,true);
            for(unsigned number=0;number<10000;++number){const auto digits=std::to_string(number);auto candidate=guid_text+u"\\"+std::u16string(4-digits.size(),u'0');candidate.append(digits.begin(),digits.end());
                if(!runtime_.registry.keys.contains(folded(driver_class_root()+candidate))){driver=std::move(candidate);break;}}
            if(driver.empty())return 8;
        }
        auto previous=node;
        node.guid=model.class_guid;node.class_guid=guid_text;
        for(const auto property:{1U,8U,9U,10U,12U})node.properties.erase(property);
        text_property(node,1,u"DeviceDesc",model.description);text_property(node,9,u"ClassGUID",guid_text);if(!class_name.empty())text_property(node,8,u"Class",class_name);
        text_property(node,10,u"Driver",driver);if(!model.manufacturer.empty())text_property(node,12,u"Mfg",model.manufacturer);
        if(const auto error=write_enum_key(runtime_.registry,registry_file_,node,output_limit)){node=std::move(previous);return error;}
        node.problem=setup_problem(node);node.status=0x0401U;
    }
    // DriverDate 為 M-D-YYYY、DriverVersion 為 a.b.c.d，與 INF DriverVer 一致。
    std::u16string date_text,version_text;
    if(model.date){const auto days=std::chrono::sys_days{std::chrono::days{static_cast<long>(model.date/UINT64_C(864000000000))-134774}};const std::chrono::year_month_day ymd{days};
        date_text=utf8_to_utf16(std::to_string(static_cast<unsigned>(ymd.month()))+"-"+std::to_string(static_cast<unsigned>(ymd.day()))+"-"+std::to_string(static_cast<int>(ymd.year())));}
    if(model.version)version_text=utf8_to_utf16(std::to_string(model.version>>48)+"."+std::to_string((model.version>>32)&0xffff)+"."+std::to_string((model.version>>16)&0xffff)+"."+std::to_string(model.version&0xffff));
    std::vector<std::pair<std::u16string,RegistryValue>> values{registry_text_entry(u"DriverDesc",model.description),registry_text_entry(u"ProviderName",model.provider),
        registry_text_entry(u"MatchingDeviceId",matched),registry_text_entry(u"InfPath",oem),registry_text_entry(u"InfSection",model.section)};
    std::vector<std::u16string> removed;
    if(!date_text.empty())values.push_back(registry_text_entry(u"DriverDate",date_text));else removed.emplace_back(u"DriverDate");
    if(!version_text.empty())values.push_back(registry_text_entry(u"DriverVersion",version_text));else removed.emplace_back(u"DriverVersion");
    if(const auto error=write_registry_key(runtime_.registry,registry_file_,driver_class_root()+driver,values,removed,output_limit))return error;
    if(!saved.empty())(void)write_registry_key(runtime_.registry,registry_file_,driver_backup_path(node),saved,{},output_limit); // 備份寫入失敗不影響已完成的安裝
    // 類別改變時 Driver 已改指向新類別下的鍵：刪除不再被引用的舊驅動軟體鍵（與 unbind_device_driver 相同；清除失敗不影響已完成的安裝）。
    if(node.setup_created && !previous_driver.empty() && folded(previous_driver)!=folded(driver))
        (void)erase_registry_tree(runtime_.registry,registry_file_,driver_class_root()+previous_driver);
    return 0;
}
std::uint32_t WindowsServices::unbind_device_driver(std::uint32_t handle){
    // 移除裝置的驅動設定：root 虛擬裝置刪除驅動軟體鍵並清除 Driver／Mfg（回到 CM_PROB_FAILED_INSTALL）；原生裝置保留 Driver 鍵，只刪除套件資訊。
    auto& node=device_configuration_->nodes.at(handle);const auto driver=property_text(node,10);if(driver.empty())return 0;
    if(node.setup_created){
        if(const auto error=erase_registry_tree(runtime_.registry,registry_file_,driver_class_root()+driver))return error;
        node.properties.erase(10);node.properties.erase(12);
        if(const auto error=write_enum_key(runtime_.registry,registry_file_,node,output_limit))return error;
        node.problem=setup_problem(node);return 0;
    }
    return write_registry_key(runtime_.registry,registry_file_,driver_class_root()+driver,{},
        {u"DriverDesc",u"ProviderName",u"DriverDate",u"DriverVersion",u"MatchingDeviceId",u"InfPath",u"InfSection"},output_limit);
}
std::uint32_t WindowsServices::install_driver_package_on_devices(const std::u16string& published,bool force,bool backup){
    // 已發佈套件（%windir%\INF\oemN.inf）綁定到所有符合的已註冊且存在的 devnode；已有其他驅動的裝置只有 force 時才換。
    refresh_device_configuration(false);
    const auto models=driver_store::models(filesystem_,published,false);const auto oem=folded(driver_store::leaf_of(published));
    for(auto& [handle,node]:device_configuration_->nodes){
        if(node.pending_set || !node.present)continue;
        const auto hardware=device_ids(node,2),compatible=device_ids(node,3);std::optional<std::pair<std::size_t,std::u16string>> best;const driver_store::Model* chosen=nullptr;
        for(const auto& model:models){
            if(!node.setup_created && model.class_guid!=node.guid)continue; // 原生裝置的類別由宿主功能決定。
            if(auto match=driver_match(model,hardware,compatible);match && (!best || match->first<best->first)){best=std::move(match);chosen=&model;}
        }
        if(!chosen)continue;
        const auto current=bound_inf(runtime_.registry,registry_file_,node);if(current==oem || (!current.empty() && !force))continue;
        if(!node.setup_created && property_text(node,10).empty())continue;
        if(const auto error=bind_device_driver(handle,*chosen,best->second,backup))return error;
    }
    return 0;
}
std::uint32_t WindowsServices::rollback_device_driver(std::uint32_t handle,bool apply){
    // 備份驅動仍在 driver store（相同 INF、安裝段落，且有符合的 ID）才可回復；備份失效時一併清除並視為沒有備份（ERROR_NO_MORE_ITEMS）。
    auto& node=device_configuration_->nodes.at(handle);const auto path=driver_backup_path(node);
    const auto values=registry_key_values(runtime_.registry,registry_file_,path);
    const auto inf=folded(registry_key_text(values,u"infpath")),section=folded(registry_key_text(values,u"infsection")),matched=folded(registry_key_text(values,u"matchingdeviceid"));
    if(inf.empty())return 259;
    std::u16string published;
    for(const auto& file:driver_store::inf_files(filesystem_,std::u16string(driver_store::inf_directory)))if(folded(driver_store::leaf_of(file))==inf)published=file;
    std::optional<driver_store::Model> model;
    if(!published.empty())for(auto& item:driver_store::models(filesystem_,published,false))
        if(folded(item.section)==section && (matched.empty() || std::find(item.ids.begin(),item.ids.end(),matched)!=item.ids.end())){model=std::move(item);break;}
    if(!model){(void)erase_registry_tree(runtime_.registry,registry_file_,path);return 259;}
    if(!apply)return 0;
    const auto replaced=bound_inf(runtime_.registry,registry_file_,node);
    // 無論備份驅動是否比目前的驅動更適合，一律安裝；回復後不再保留備份。
    if(const auto error=bind_device_driver(handle,*model,matched.empty()?model->ids.front():matched,false))return error;
    (void)erase_registry_tree(runtime_.registry,registry_file_,path);
    // 被換掉的驅動不是內建驅動（oemN.inf）且沒有其他裝置使用時，從系統移除。
    if(!replaced.empty() && replaced!=inf && replaced.starts_with(u"oem") &&
       std::none_of(device_configuration_->nodes.begin(),device_configuration_->nodes.end(),[&](const auto& item){return bound_inf(runtime_.registry,registry_file_,item.second)==replaced;}))
        for(const auto& file:driver_store::inf_files(filesystem_,std::u16string(driver_store::inf_directory)))
            if(folded(driver_store::leaf_of(file))==replaced){try{driver_store::remove_package(filesystem_,file);}catch(const driver_store::Error&){}break;}
    return 0;
}
void WindowsServices::poll_display_children(){
    gui_area_cached_={};
    const auto& monitors=gui_monitors();
    if(!device_configuration_)return; // 首次 SetupAPI 列舉會採用剛取得的螢幕清單。
    auto& config=*device_configuration_;
    if(config.monitors!=monitors){
        sync_monitor_nodes(config,monitors);
        config.poll_deadline=0; // 讓原有 PnP 通知流程處理抵達及移除。
    }
}
void WindowsServices::refresh_device_configuration(bool enumerate_hid){
        if(!device_configuration_){
            auto configuration=std::make_shared<DeviceConfigurationState>();DeviceNode root;root.id=u"HTREE\\ROOT\\0";root.enumerator=u"HTREE";root.status=0x0009;
            root.class_guid=u"{4d36e97d-e325-11ce-bfc1-08002be10318}";
            root.guid={0x7d,0xe9,0x36,0x4d,0x25,0xe3,0xce,0x11,0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18};
            text_property(root,1,u"DeviceDesc",u"x64arm Virtual Machine");text_property(root,8,u"Class",u"System");
            text_property(root,9,u"ClassGUID",root.class_guid);text_property(root,23,u"EnumeratorName",root.enumerator);configuration->nodes.emplace(1,std::move(root));
            // 客體只看到實際可用的相容層裝置；顯示配接器的身分與 DXGI 回報一致，不冒充其他廠商的硬體。
            // 只需名稱時不建立 Metal 裝置（首次約 50 ms）；名稱無法確定時沿用建立裝置取得的資訊。
            auto identity=metal_opengl_identity();
            if(!identity)if(const auto native=make_metal_opengl(nullptr,1,1)){const auto info=native->info();identity=std::pair{info.renderer,info.vendor};}
            if(identity){
                struct {std::string renderer,vendor;} info{identity->first,identity->second};DeviceNode display;display.id=display_identity::instance;display.enumerator=u"PCI";display.service=u"x64armMetal";display.parent=1;display.status=0x000b;
                display.class_guid=display_identity::class_name;display.guid=display_identity::class_guid;
                // 顯示配接器的裝置介面：GUID_DISPLAY_DEVICE_ARRIVAL，並以 GUID_DEVINTERFACE_DISPLAY_ADAPTER 為別名；D3DKMTOpenAdapterFromDeviceName 接受此路徑。
                display.interface_guid={0x80,0x51,0xa0,0x1c,0x99,0xa6,0x0a,0x45,0x9a,0x0c,0xde,0x4f,0xbe,0x3d,0xdd,0x89};
                display.interface_aliases={{0x1d,0x20,0x45,0x5b,0xf2,0xf2,0x3b,0x4f,0x85,0xbb,0x30,0xff,0x1f,0x95,0x35,0x99}};
                display.interface_path=display_identity::adapter_interface_path;
                text_property(display,1,u"DeviceDesc",utf8_to_utf16(info.renderer));text_property(display,2,u"HardwareID",std::u16string(display_identity::adapter_hardware_id)+u'\0'+u"ROOT\\X64ARM_DISPLAY",true);
                text_property(display,3,u"CompatibleIDs",u"ROOT\\X64ARM_DISPLAY",true);text_property(display,5,u"Service",display.service);
                text_property(display,8,u"Class",u"Display");text_property(display,9,u"ClassGUID",display.class_guid);
                text_property(display,10,u"Driver",display.class_guid+u"\\0000");text_property(display,12,u"Mfg",utf8_to_utf16(info.vendor));
                text_property(display,13,u"FriendlyName",utf8_to_utf16(info.renderer));text_property(display,23,u"EnumeratorName",display.enumerator);
                number_property(display,11,u"ConfigFlags",0);number_property(display,16,u"Capabilities",0);
                // 與 Metal 顯示配接器同一身分公告內建 OpenCL ICD；Khronos 載入器經 CM_REGISTRY_SOFTWARE 讀取。
                for(const auto* name:{u"OpenCLDriverName",u"OpenCLDriverNameWow"}){
                    RegistryValue icd;icd.type=1;icd.bytes=utf16_bytes(u"OpenCL.dll");icd.display_name=name;display.software.emplace(folded(name),std::move(icd));
                }
                configuration->nodes.emplace(2,std::move(display));
            }
            device_configuration_=std::move(configuration);
        }
        // SetupAPI 註冊的 root 列舉裝置保存在 sandbox 登錄 Enum\ROOT；每次盤點與登錄同步，
        // 讓其他程序的註冊、屬性變更與移除反映到同一棵 devnode 樹。ROOT\X64ARM_* 依宿主狀態產生，不從登錄重建。
        {auto& config=*device_configuration_;RegistryTransaction view(runtime_.registry,registry_file_,&registry_store_cache_,true);/* 唯讀同步沿用登錄快取，檔案未變更時不重新解析。 */std::set<std::u16string> listed;
            const auto prefix=std::u16string(1,2)+u"\\system\\currentcontrolset\\enum\\root\\";
            for(auto item=runtime_.registry.keys.lower_bound(prefix);item!=runtime_.registry.keys.end() && item->first.starts_with(prefix);++item){
                const auto rest=item->first.substr(prefix.size());const auto slash=rest.find(u'\\');
                if(slash==rest.npos || !slash || slash+1>=rest.size() || rest.find(u'\\',slash+1)!=rest.npos || rest.starts_with(u"x64arm_"))continue;
                DeviceNode node;node.id=u"ROOT\\"+rest;for(auto& c:node.id)if(c>=u'a' && c<=u'z')c=static_cast<char16_t>(c-32);
                node.enumerator=u"ROOT";node.parent=1;node.present=true;node.status=0x0401U;node.problem=28U;node.setup_created=true;
                for(const auto& [property,value_name]:setup_property_names){const auto value=item->second.find(folded(std::u16string(value_name)));
                    if(value!=item->second.end())node.properties.insert_or_assign(property,std::pair{std::u16string(value_name),value->second});}
                if(const auto guid=node.properties.find(9);guid!=node.properties.end()){std::u16string text;const auto& bytes=guid->second.second.bytes;
                    for(std::size_t i=0;i+1<bytes.size();i+=2){const auto c=static_cast<char16_t>(bytes[i]|(std::uint16_t{bytes[i+1]}<<8));if(!c)break;text.push_back(c);}
                    if(const auto parsed=parse_windows_guid(text,true)){node.guid=*parsed;node.class_guid=folded(text);}}
                node.problem=setup_problem(node);
                text_property(node,23,u"EnumeratorName",node.enumerator);listed.insert(folded(node.id));
                const auto existing=std::find_if(config.nodes.begin(),config.nodes.end(),[&](const auto& entry){return !entry.second.pending_set && folded(entry.second.id)==folded(node.id);});
                if(existing!=config.nodes.end()){if(existing->second.setup_created){const bool phantom=existing->second.phantom;existing->second=std::move(node);if(phantom){existing->second.phantom=true;existing->second.present=false;existing->second.status=0;existing->second.problem=0;}}continue;}
                if(config.nodes.size()>=65536)break;
                while(config.nodes.contains(config.next_dynamic_node)){if(config.next_dynamic_node==UINT32_MAX)throw std::bad_alloc{};++config.next_dynamic_node;}
                config.nodes.emplace(config.next_dynamic_node++,std::move(node));
            }
            std::erase_if(config.nodes,[&](const auto& entry){return entry.second.setup_created && !entry.second.pending_set && !listed.contains(folded(entry.second.id));});
        }
        // 列舉與 CreateFile 使用同一份 IOKit／嵌入端 COM 映射；devnode 與集合 token 保持穩定。
#include "windows_usb_devices.inc"
        scan_serial_ports();
        for(const auto& [number,path]:serial_ports_){
            const auto handle=0x10000U+number;std::error_code error;
            const bool character_device=std::filesystem::is_character_file(path,error);
            const bool opened=std::any_of(files_.begin(),files_.end(),[&](const auto& file){return file.second.serial && file.second.path==path;});
            const bool present=character_device && (native_serial_paths_.contains(path) || opened || NativeSerial::is_device(path));
            if(!present && !device_configuration_->nodes.contains(handle))continue;
            DeviceNode port;port.id=u"ROOT\\X64ARM_SERIAL\\"+utf8_to_utf16("COM"+std::to_string(number));
            port.enumerator=u"ROOT";port.service=u"x64armSerial";port.parent=1;port.present=present;
            port.status=present?0x000bU:0x0401U;port.problem=present?0U:45U;
            port.class_guid=u"{4d36e978-e325-11ce-bfc1-08002be10318}";
            port.guid={0x78,0xe9,0x36,0x4d,0x25,0xe3,0xce,0x11,0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18};
            port.interface_guid={0xe0,0xd1,0xe0,0x86,0x89,0x80,0xd0,0x11,0x9c,0xe4,0x08,0x00,0x3e,0x30,0x1f,0x73};
            port.port_name=utf8_to_utf16("COM"+std::to_string(number));port.interface_path=u"\\\\?\\"+port.port_name;
            const auto description=utf8_to_utf16(std::filesystem::path(path).filename().string());
            text_property(port,1,u"DeviceDesc",description);text_property(port,2,u"HardwareID",u"ROOT\\X64ARM_SERIAL",true);
            text_property(port,3,u"CompatibleIDs",u"ROOT\\X64ARM_SERIAL",true);text_property(port,5,u"Service",port.service);
            text_property(port,8,u"Class",u"Ports");text_property(port,9,u"ClassGUID",port.class_guid);
            text_property(port,10,u"Driver",port.class_guid+u"\\0000");text_property(port,12,u"Mfg",u"x64arm");
            text_property(port,13,u"FriendlyName",description+u" ("+port.port_name+u")");
            text_property(port,14,u"LocationInformation",utf8_to_utf16(path));text_property(port,23,u"EnumeratorName",port.enumerator);
            number_property(port,11,u"ConfigFlags",0);number_property(port,16,u"Capabilities",0);
            device_configuration_->nodes.insert_or_assign(handle,std::move(port));
        }
        if(enumerate_hid){
            prepare_input_backend();if(!raw_input_)raw_input_=std::make_shared<RawInputState>();poll_dinput();
            for(const auto& [raw_handle,item]:raw_input_->devices){(void)raw_handle;const auto& device=item.device;
                auto id=device_configuration_->hid_nodes.find(device.instance);
                if(id==device_configuration_->hid_nodes.end()){const auto number=0x20000U+static_cast<std::uint32_t>(device_configuration_->hid_nodes.size());id=device_configuration_->hid_nodes.emplace(device.instance,number).first;}
                DeviceNode node;node.id=u"HID\\"+item.name.substr(8);node.enumerator=u"HID";node.service=u"MacWinHID";node.parent=1;node.present=device.attached;node.status=device.attached?0x000bU:0x0401U;node.problem=device.attached?0U:45U;
                node.guid=hid_class_guid;node.class_guid=guid_name(hid_class_guid);node.interface_guid=hid_interface_guid;node.interface_path=item.name;
                // USB HID 掛在所屬 USB 介面（或單一介面裝置）節點下，與 Windows 的 USB→HID 拓撲一致；其餘 HID 留在根節點。
                {std::size_t best=0;for(const auto& [usb_path,usb_handle]:device_configuration_->usb_paths)
                    if(!usb_path.empty() && usb_path.size()>best && device.path.size()>usb_path.size() && device.path.starts_with(usb_path) && device.path[usb_path.size()]=='/'){best=usb_path.size();node.parent=usb_handle;}}
                // 硬體 ID：既有實例 ID、HID\VID&PID&REV、HID\VID&PID；相容 ID：依頂層 usage 的 HID_DEVICE_UP、HID_DEVICE。
                const auto hex=[](unsigned value){constexpr char16_t table[]=u"0123456789ABCDEF";std::u16string out(4,u'0');for(unsigned i=0;i<4;++i)out[3-i]=table[(value>>(4*i))&15U];return out;};
                const auto vidpid=u"HID\\VID_"+hex(device.vendor)+u"&PID_"+hex(device.product_id);
                text_property(node,1,u"DeviceDesc",utf8_to_utf16(device.name));text_property(node,2,u"HardwareID",node.id+u'\0'+vidpid+u"&REV_"+hex(device.version)+u'\0'+vidpid,true);
                text_property(node,3,u"CompatibleIDs",u"HID_DEVICE_UP:"+hex(device.usage_page)+u"_U:"+hex(device.usage)+u'\0'+u"HID_DEVICE"+u'\0'+u"HID\\MACWIN",true);
                text_property(node,5,u"Service",node.service);text_property(node,8,u"Class",u"HIDClass");text_property(node,9,u"ClassGUID",node.class_guid);text_property(node,10,u"Driver",node.class_guid+u"\\0000");
                if(!device.manufacturer.empty())text_property(node,12,u"Mfg",utf8_to_utf16(device.manufacturer));text_property(node,13,u"FriendlyName",utf8_to_utf16(device.name));text_property(node,14,u"LocationInformation",utf8_to_utf16(device.path));text_property(node,23,u"EnumeratorName",node.enumerator);
                number_property(node,11,u"ConfigFlags",0);number_property(node,16,u"Capabilities",0);device_configuration_->nodes.insert_or_assign(id->second,std::move(node));
            }
        }
    auto& config=*device_configuration_;
    for(const auto& [path,id]:config.bluetooth_nodes){(void)path;const auto found=config.nodes.find(id);if(found==config.nodes.end())continue;auto& node=found->second;node.present=false;node.status=0x2401;node.problem=45;}
    if(bluetooth_){
        for(const auto& item:bluetooth_->interfaces()){
            const auto key=folded(item.path);auto held=config.bluetooth_nodes.find(key);
            if(held==config.bluetooth_nodes.end()){
                while(config.nodes.contains(config.next_dynamic_node)){if(config.next_dynamic_node==UINT32_MAX)throw std::bad_alloc{};++config.next_dynamic_node;}
                if(config.next_dynamic_node==UINT32_MAX)throw std::bad_alloc{};held=config.bluetooth_nodes.emplace(key,config.next_dynamic_node++).first;
            }
            DeviceNode node;node.parent=1;node.present=true;node.status=0x000b;node.service=u"x64armBluetooth";
            const auto identity=bluetooth::windows::encoded_id(item.device);node.enumerator=item.kind==bluetooth::windows::Kind::Radio?u"BTH":u"BTHLE";
            node.id=node.enumerator+u"\\X64ARM\\"+identity;
            if(item.service){const auto handle=std::to_string(item.service->handle);node.id+=u"\\GATT_";node.id.append(handle.begin(),handle.end());
                const auto parent_path=key.substr(0,key.find(u"#service#"));if(const auto parent=config.bluetooth_nodes.find(parent_path);parent!=config.bluetooth_nodes.end())node.parent=parent->second;}
            node.guid=bluetooth::windows::device_class;node.class_guid=guid_name(node.guid);node.interface_path=item.path;node.interface_guid=item.guid;node.interface_aliases=item.aliases;
            const auto description=item.name.empty()?std::u16string(u"Bluetooth"):item.name;
            text_property(node,1,u"DeviceDesc",description);text_property(node,2,u"HardwareID",node.id,true);text_property(node,3,u"CompatibleIDs",node.enumerator+u"\\X64ARM",true);
            text_property(node,5,u"Service",node.service);text_property(node,8,u"Class",u"Bluetooth");text_property(node,9,u"ClassGUID",node.class_guid);
            text_property(node,13,u"FriendlyName",description);text_property(node,14,u"LocationInformation",utf8_to_utf16(item.device));text_property(node,23,u"EnumeratorName",node.enumerator);
            number_property(node,11,u"ConfigFlags",0);number_property(node,16,u"Capabilities",0);config.nodes.insert_or_assign(held->second,std::move(node));
        }
    }
    // 監視器節點的首次建立由 invoke_device_configuration 依可見性決定。這裡只在節點已建立，或已有通知會看到監視器時才同步；
    // 只走到這裡的呼叫（查 HID、開 USB 裝置等）不可碰 gui_monitors()，否則無視窗程序會因此建立 AppKit。
    if(!config.monitor_nodes.empty() || std::any_of(config.notifications.begin(),config.notifications.end(),[](const auto& item){return watches_monitor_nodes(item.second);}))
        sync_monitor_nodes(config,gui_monitors());
    // 宿主列舉的 root 裝置每次由硬體重建，套回沙箱為它保存的 ID。登錄快照已在本輪盤點時載入。
    for(auto& [handle,node]:config.nodes){
        if(node.setup_created || !node.parent || node.enumerator!=u"ROOT")continue;
        const auto path=folded(std::u16string(1,2)+u"\\SYSTEM\\CurrentControlSet\\Enum\\"+node.id);
        const auto key=runtime_.registry.keys.find(path);
        if(key==runtime_.registry.keys.end())continue;
        for(const auto property:{2u,3u}){
            const std::u16string name=property==2?u"HardwareID":u"CompatibleIDs";
            if(const auto value=key->second.find(folded(name));value!=key->second.end())
                node.properties.insert_or_assign(property,std::pair{name,value->second});
        }
    }
    // 映射消失亦須更新既有 devnode，讓列舉與通知看到同一個移除狀態。
    for(auto& [id,node]:device_configuration_->nodes){
        if(node.enumerator==u"ROOT" && node.service==u"x64armSerial" && !serial_ports_.contains(id-0x10000U)){
            node.present=false;node.status=0x2401;node.problem=45;
        }
    }
}
#include "windows_device_notifications.inc"
#include "windows_physical_monitors.inc"
std::optional<usb::Target> WindowsServices::usb_target(const std::u16string& path){
    refresh_device_configuration(false);const auto found=device_configuration_->usb_targets.find(folded(path));
    if(found==device_configuration_->usb_targets.end())return std::nullopt;
    const auto node=std::find_if(device_configuration_->nodes.begin(),device_configuration_->nodes.end(),[&](const auto& item){return folded(item.second.interface_path)==found->first;});
    if(node==device_configuration_->nodes.end() || !node->second.present)return std::nullopt;
    return found->second;
}
std::optional<std::uint32_t> WindowsServices::invoke_device_configuration(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    if(const auto query=ddcci::physical_query(service)){
        using Query=ddcci::PhysicalQuery;
        constexpr std::uint32_t bad_name=0xc01e05e1,bad_pointer=0xc01e05e4,small=0xc01e05e6;
        constexpr auto bad_handle=static_cast<std::uint32_t>(ddcci::Status::invalid_handle);
        const unsigned unit=x86_?4:8;
        const auto aligned=[](std::uint64_t p,unsigned alignment){return p && p%alignment==0;};
        const auto invoke=[&]() -> std::uint32_t {
            if(*query==Query::destroy || *query==Query::description){
                if(!device_configuration_ || !device_configuration_->physical_monitors.contains(arg(0)))return bad_handle;
                if(*query==Query::destroy)device_configuration_->physical_monitors.erase(arg(0));
                else{
                    if(!aligned(arg(2),2))return bad_pointer;
                    if(static_cast<std::uint32_t>(arg(1))<128)return small;
                    const auto description=physical_monitor_description();
                    memory.write(GuestAddress{arg(2)},description);
                }
                return 0;
            }
            const bool count=*query==Query::count;
            const auto number=arg(count?1:2);
            if(!aligned(arg(0),unit) || !aligned(number,4))return bad_pointer;
            const auto text=read_counted_header(memory,arg(0),x86_);
            if(text.length%2 || text.length>text.capacity)return static_cast<std::uint32_t>(ddcci::Status::invalid_parameter);
            if(text.length && !aligned(text.buffer,2))return bad_pointer;
            const auto monitor=display_identity::device_index(folded(read_counted_wide(memory,text)));
            if(!monitor || monitor>gui_monitors().size())return bad_name;
            memory.check(GuestAddress{number},4,Access::Write);
            if(!count){
                if(!static_cast<std::uint32_t>(arg(1)))return small;
                if(!aligned(arg(3),unit))return bad_pointer;
                if(!device_configuration_)refresh_device_configuration(false);
                if(acquire_physical_monitors(memory,unit,device_configuration_->physical_monitors,gui_.next_object,
                                             {monitor},arg(3),native_gui_!=nullptr,PhysicalLayout::handles))
                    return static_cast<std::uint32_t>(ddcci::Status::no_memory);
            }
            memory.store(GuestAddress{number},32,1);return 0;
        };
        std::uint32_t status;
        try{status=invoke();}
        catch(const MemoryFault&){status=bad_pointer;}
        catch(const std::bad_alloc&){status=static_cast<std::uint32_t>(ddcci::Status::no_memory);}
        arg.return_to(state,status);return std::nullopt;
    }
    const auto command=ddcci::operation(service);
    const auto high_level=mccs::control(service);
    if(command || high_level){
        const bool native=service.family!="dxva2.dll";
        const auto error_code=[native](ddcci::Status status){
            return native?static_cast<std::uint32_t>(status):ddcci::windows_error(status);
        };
        auto error=error_code(ddcci::Status::invalid_handle);
        try{
            if(device_configuration_){
                const auto it=device_configuration_->physical_monitors.find(arg(0));
                if(it!=device_configuration_->physical_monitors.end()){
                    auto* bus=it->second.get();
                    error=high_level?mccs::monitor_call(*high_level,arg,memory,bus)
                                    :error_code(ddcci::monitor_call(*command,native,arg,memory,bus));
                }
            }
        }catch(const MemoryFault&){error=error_code(ddcci::Status::access_fault);}
        catch(const std::bad_alloc&){error=error_code(ddcci::Status::no_memory);}
        if(!native && error)last_error_=error;
        arg.return_to(state,native?error:!error);
        return std::nullopt;
    }
    if(service.family=="dxva2.dll"){
        const unsigned unit=x86_?4:8;
        const auto name=service.symbol;
        const bool count=name.starts_with("GetNumber"),d3d=name.ends_with("IDirect3DDevice9");
        const auto enumerate=[this,count,unit](GuestMemory& m,const std::vector<std::uint64_t>& monitors,
                                               std::uint32_t capacity,std::uint64_t out)->std::uint32_t{
            const auto size=gui_monitors().size();
            for(const auto monitor:monitors)if(!monitor || monitor>size)return 1461; // ERROR_INVALID_MONITOR_HANDLE
            if(count){m.store(GuestAddress{out},32,monitors.size());return 0;}
            if(capacity<monitors.size())return 122;
            if(!device_configuration_)refresh_device_configuration(false);
            return acquire_physical_monitors(m,unit,device_configuration_->physical_monitors,gui_.next_object,monitors,out,native_gui_!=nullptr);
        };
        if(d3d){
            return nested_continuation(state,memory,name,[this,service,enumerate,count,unit](GuestState& s,GuestMemory& m)
                    ->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);
                std::uint32_t hr=0;
                try{
                    const auto device=call(0),out=call(count?1:2);
                    const auto capacity=count?0:static_cast<std::uint32_t>(call(1));
                    if(!device || !out)hr=0x80070057;
                    else{
                        if(count)m.check(GuestAddress{out},4,Access::Write);
                        GuestScratch scratch(*this,m,s);
                        std::vector<std::uint64_t> monitors;
                        hr=co_await physical_device_monitors(m,scratch,unit,device,monitors);
                        if(!(hr & 0x80000000U)){
                            const auto error=enumerate(m,monitors,capacity,out);
                            hr=error?0x80070000U|error:0;
                        }
                    }
                }catch(const MemoryFault&){hr=0x80004003;}catch(const std::bad_alloc&){hr=0x8007000e;}
                call.return_to(s,hr);co_return std::optional<std::uint32_t>{};
            });
        }
        std::uint32_t error=0;
        try{
            if(name.starts_with("Destroy")){
                const bool bulk=name=="DestroyPhysicalMonitors";
                const auto n=bulk?static_cast<std::uint32_t>(arg(0)):1;
                if(bulk && !arg(1) && n)error=87;
                else if(n && (!device_configuration_ || n>device_configuration_->physical_monitors.size()))error=6;
                else if(n){
                    auto& live=device_configuration_->physical_monitors;
                    std::set<std::uint64_t> handles;
                    for(std::uint32_t i=0;i<n;++i){
                        const auto handle=bulk?memory.load(GuestAddress{arg(1)+std::uint64_t{i}*(unit+256)},static_cast<std::uint8_t>(unit*8)):arg(0);
                        if(!live.contains(handle) || !handles.insert(handle).second){error=6;break;}
                    }
                    if(!error)for(const auto handle:handles)live.erase(handle);
                }
            }else{
                const auto out=arg(count?1:2);
                error=out?enumerate(memory,{arg(0)},count?0:static_cast<std::uint32_t>(arg(1)),out):87;
            }
        }catch(const MemoryFault&){error=998;}catch(const std::bad_alloc&){error=8;}
        if(error)last_error_=error;
        arg.return_to(state,error==0);return std::nullopt;
    }
    // CM_*_Ex 只比基本版多最後一個 hMachine：NULL 或 CM_Connect_Machine 取得的本機 handle 有效，之後與基本版共用同一實作。
    std::string base_name{service.symbol};bool machine_variant=false;
    if(base_name.starts_with("CM_"))if(const auto at=base_name.rfind("_Ex");at!=std::string::npos && (at+3==base_name.size() || (at+4==base_name.size() && (base_name[at+3]=='A' || base_name[at+3]=='W')))){base_name.erase(at,3);machine_variant=true;}
    const std::string_view name=base_name;const bool wide=name.ends_with('W');
    const auto finish=[&](std::uint64_t result)->std::optional<std::uint32_t>{arg.return_to(state,result);return std::nullopt;};
    const auto machine_valid=[&](std::uint64_t handle){return !handle || (device_configuration_ && device_configuration_->machines.contains(handle));};
#include "setup_wizard_page.inc"
    if(name=="CM_Get_Version" || name=="CM_Is_Version_Available"){
        if(machine_variant && !machine_valid(arg(service.arguments-1))){
            last_error_=6; // ERROR_INVALID_HANDLE；這兩個入口回傳 WORD／BOOL。
            return finish(0);
        }
        if(name=="CM_Get_Version")return finish(X64ARM_CM_LEGACY_VERSION);
        return finish(static_cast<std::uint16_t>(arg(0))<=X64ARM_NT_VERSION_PAIR);
    }
    if(machine_variant && !machine_valid(arg(service.arguments-1)))return finish(49);
    if(name.starts_with("CM_Get_Hardware_Profile_Info") || name.starts_with("SetupDiGetHwProfile"))
        return invoke_registry(state,memory,service);
    // 已提升的系統管理員權杖：裝置啟用／停用與類別屬性寫入共用。
    const auto administrator=[&]{initialize_tokens();return elevated_administrator(runtime_.token_objects.at(effective_token_id()));};
    const auto read=[&](std::uint64_t pointer){return pointer?(wide?read_utf16(memory,GuestAddress{pointer},32768):ansi_to_utf16(read_ansi(memory,pointer,32768))):std::u16string{};};
    if(name=="DevFreeObjects" || name=="DevFreeObjectProperties"){
        // (count, pointer)：只釋放 DevGetObjects／DevGetObjectProperties 配置的區塊；NULL 或其他指標不處理。
        if(arg(1) && device_configuration_ && device_configuration_->query_blocks.erase(arg(1)))(void)free_heap(memory,arg(1),state);
        return finish(0);
    }
    if(service.family=="internal-devquery" && service.symbol=="Deliver"){
        // 非同步裝置查詢的回呼（執行緒池）：依序送出 DevQueryResultAdd 與 DevQueryStateEnumCompleted；查詢被關閉時停止並釋放結果，
        // DevQueryFlagAsyncClose 的查詢最後送出 DevQueryStateClosed。DEV_QUERY_RESULT_ACTION_DATA 與物件資料只在回呼期間有效。
        return nested_continuation(state,memory,"裝置查詢回呼",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const auto handle=call(0);const unsigned object_size=x86_?16U:32U,data_at=x86_?4U:8U;
            const auto action=allocate_heap(m,data_at+object_size);
            for(;;){
                if(!device_configuration_)break;auto& queries=device_configuration_->queries;const auto found=queries.find(handle);if(found==queries.end())break;
                auto& query=found->second;std::uint32_t kind=0,value=0;bool object=false;
                if(!action){query.running=false;break;}
                if(query.closed){
                    if(query.block){(void)free_heap(m,query.block,s);query.block=0;}
                    if(!(query.flags&8U) || query.closed_sent){queries.erase(found);break;}
                    query.closed_sent=true;value=3; // DevQueryResultStateChange：DevQueryStateClosed
                }else if(query.next<query.count){kind=1;object=true;}
                else if(!query.completed){query.completed=true;value=1;} // DevQueryStateEnumCompleted
                else{if(query.block){(void)free_heap(m,query.block,s);query.block=0;}query.running=false;break;}
                m.write(GuestAddress{action},std::vector<std::uint8_t>(data_at+object_size));m.store(GuestAddress{action},32,kind);
                if(object){std::vector<std::uint8_t> bytes(object_size);m.read(GuestAddress{query.block+static_cast<std::uint64_t>(query.next)*object_size},bytes);m.write(GuestAddress{action+data_at},bytes);++query.next;}
                else m.store(GuestAddress{action+data_at},32,value);
                query.delivering=threads_.current;const auto target=query.callback,context=query.context;
                (void)co_await service_callback::call(target,{handle,context,action});
                if(device_configuration_)if(const auto again=device_configuration_->queries.find(handle);again!=device_configuration_->queries.end())again->second.delivering=0;
            }
            if(action)(void)free_heap(m,action,s);
            call.return_to(s,0);co_return std::optional<std::uint32_t>{};
        });
    }
    if(name=="DevCloseObjectQuery"){
        // 同步關閉：回呼正在其他執行緒執行時等它結束，返回後不再有回呼；在回呼中關閉不等待，回呼返回後由工作執行緒釋放。
        // DevQueryFlagAsyncClose：立即返回，最後一個回呼是 DevQueryStateClosed。整個呼叫在續行中處理，等待後重新進入時由同一續行完成。
        return nested_continuation(state,memory,"關閉裝置查詢",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const auto handle=call(0);
            const auto done=[&]{call.return_to(s,0);return std::optional<std::uint32_t>{};};
            if(!device_configuration_)co_return done();
            {auto& queries=device_configuration_->queries;const auto found=queries.find(handle);if(found==queries.end() || found->second.closed)co_return done();
                auto& query=found->second;query.closed=true;
                if(query.flags&8U){
                    if(!query.running){query.running=true;
                        if(queue_pool_callback(s,m,{resolve("internal-devquery","Deliver").value,{handle}})){if(query.block)(void)free_heap(m,query.block,s);queries.erase(found);}}
                    co_return done();
                }}
            const auto sleep=resolve("kernel32.dll","Sleep").value;
            for(;;){
                if(!device_configuration_)break;auto& items=device_configuration_->queries;const auto item=items.find(handle);if(item==items.end())break;
                if(item->second.delivering==threads_.current)break;
                if(!item->second.delivering){if(item->second.block)(void)free_heap(m,item->second.block,s);items.erase(item);break;}
                (void)co_await service_callback::call(sleep,{1});
            }
            co_return done();
        });
    }
    if(name=="DevFindProperty"){
        // (pKey, Store, pszLocaleName, cProperties, pProperties)：依鍵、存放區與地區名稱（皆為 NULL 或不分大小寫相同）找出 DEVPROPERTY，找不到回 NULL。
        const unsigned property_size=x86_?40U:48U;const auto store=static_cast<std::uint32_t>(arg(1));const auto count=static_cast<std::uint32_t>(arg(3));
        if(!arg(0) || (count && !arg(4)))return finish(0);
        std::array<std::uint8_t,20> key{};memory.read(GuestAddress{arg(0)},key);
        const auto fold=[](std::u16string text){for(auto& c:text)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return text;};
        const auto locale=arg(2)?std::optional{fold(read_utf16(memory,GuestAddress{arg(2)},256))}:std::nullopt;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=arg(4)+static_cast<std::uint64_t>(i)*property_size;std::array<std::uint8_t,20> candidate{};memory.read(GuestAddress{at},candidate);
            if(candidate!=key || memory.load(GuestAddress{at+20},32)!=store)continue;
            const auto name_at=memory.load(GuestAddress{at+24},x86_?32:64);
            if(!!name_at!=!!locale || (locale && fold(read_utf16(memory,GuestAddress{name_at},256))!=*locale))continue;
            return finish(at);
        }
        return finish(0);
    }
    if(!runtime_.network.external_io)throw HostCallFault("原生顯示裝置盤點不支援 deterministic compare");
    if(name=="D3DKMTQueryAdapterInfo"){
#include "windows_d3dkmt_registry.inc"
    }
    if(name=="CM_Register_Notification" || name=="CM_Unregister_Notification")return invoke_device_notification(state,memory,service);
    if(name=="CM_MapCrToWin32Err"){
        // CONFIGRET → Win32 錯誤（與 Windows 的對照表相同）；未列出的代碼回傳呼叫端指定的預設值。
        switch(static_cast<std::uint32_t>(arg(0))){
        case 0x00:return finish(0);                 // CR_SUCCESS
        case 0x02:return finish(8);                 // CR_OUT_OF_MEMORY → ERROR_NOT_ENOUGH_MEMORY
        case 0x03:return finish(1784);              // CR_INVALID_POINTER → ERROR_INVALID_USER_BUFFER
        case 0x04:return finish(1004);              // CR_INVALID_FLAG → ERROR_INVALID_FLAGS
        case 0x05:case 0x1e:case 0x1f:case 0x2f:return finish(13); // 無效 devnode／device ID／資料／機器名稱 → ERROR_INVALID_DATA
        case 0x0d:case 0x25:case 0x37:return finish(1168); // 不存在的 devnode／值／裝置介面 → ERROR_NOT_FOUND
        case 0x10:return finish(183);               // CR_ALREADY_SUCH_DEVNODE → ERROR_ALREADY_EXISTS
        case 0x1a:return finish(122);               // CR_BUFFER_SMALL → ERROR_INSUFFICIENT_BUFFER
        case 0x1c:return finish(6);                 // CR_NO_REGISTRY_HANDLE → ERROR_INVALID_HANDLE
        case 0x1d:return finish(1009);              // CR_REGISTRY_ERROR → ERROR_REGISTRY_CORRUPT
        case 0x2e:return finish(2);                 // CR_NO_SUCH_REGISTRY_KEY → ERROR_FILE_NOT_FOUND
        case 0x30:case 0x31:case 0x32:return finish(1062); // 遠端／機器不可用／無 CM 服務 → ERROR_SERVICE_NOT_ACTIVE
        case 0x33:return finish(5);                 // CR_ACCESS_DENIED
        case 0x34:return finish(120);               // CR_CALL_NOT_IMPLEMENTED
        case 0x35:return finish(87);                // CR_INVALID_PROPERTY → ERROR_INVALID_PARAMETER
        default:return finish(static_cast<std::uint32_t>(arg(1)));
        }
    }
    try{
        if(name.starts_with("SetupGetInfDriverStoreLocation")){
            const auto failed=[&](std::uint32_t error){last_error_=error;return finish(0);};
            if(!arg(0) || arg(1) || arg(2) || (!arg(3) && arg(4)))return failed(87);
            // GetNativeSystemInfo 對兩種客體 ABI 都回報 AMD64；WOW64 程序同樣查詢原生驅動套件。
            const auto path=driver_store::stored_inf(filesystem_,read(arg(0)),false);const auto ansi=utf16_to_ansi(path);
            const auto length=(wide?path.size():ansi.size())+1;if(length>260)return failed(206);
            if(arg(5))memory.store(GuestAddress{arg(5)},32,length);if(!arg(3) || arg(4)<length)return failed(122);
            auto bytes=wide?utf16_bytes(path):std::vector<std::uint8_t>(ansi.begin(),ansi.end());if(!wide)bytes.push_back(0);memory.write(GuestAddress{arg(3)},bytes);return finish(1);
        }
#include "setup_class_icons.inc"
#include "windows_driver_packages.inc"
        bool enumerate_hid=static_cast<bool>(raw_input_) || name.starts_with("SetupDiClass") || name.starts_with("SetupDiGetClassDescription") || name.starts_with("SetupDiBuildClassInfoList") || name.starts_with("SetupDiOpenClassRegKey");
        if(name.starts_with("SetupDiGetClassDevs")){
            const auto flags=static_cast<std::uint32_t>(arg(3));if(flags&~31U || (!(flags&4U) && !arg(0))){last_error_=87;return finish(x86_?UINT32_MAX:UINT64_MAX);}
            bool enumerate_bluetooth=false,low_energy=false;
            if(arg(0)){std::array<std::uint8_t,16> guid{};memory.read(GuestAddress{arg(0)},guid);enumerate_hid=enumerate_hid || guid==hid_interface_guid || guid==hid_class_guid;enumerate_bluetooth=bluetooth_class(guid);low_energy=enumerate_bluetooth && guid!=bluetooth::windows::radio_interface;}
            else if(arg(3)&4U)enumerate_hid=true;
            if(enumerate_bluetooth || ((flags&4U) && bluetooth_)){
                const auto error=enumerate_bluetooth_devices(memory,low_energy);if(!error)return std::nullopt;
                if(*error && !(flags&4U)){last_error_=*error;return finish(x86_?UINT32_MAX:UINT64_MAX);}
            }
        }
        if(name.starts_with("CM_Locate_DevNode") && folded(read(arg(1))).starts_with(u"hid\\"))enumerate_hid=true;
        if(name.starts_with("DevGetObject") || ((name=="CM_Open_Device_Interface_KeyA" || name=="CM_Open_Device_Interface_KeyW" || name=="CM_Delete_Device_Interface_KeyA" || name=="CM_Delete_Device_Interface_KeyW") &&
            arg(0) && folded(read(arg(0))).starts_with(u"\\\\?\\hid")))enumerate_hid=true;
        if((name.starts_with("CM_Get_Device_Interface_Property") || name.starts_with("CM_Set_Device_Interface_Property")) && arg(0) && folded(read(arg(0))).starts_with(u"\\\\?\\hid"))enumerate_hid=true;
        // 只讀既有裝置資訊集合成員的呼叫：集合成員在 SetupDiGetClassDevs 等建立時取快照（與 Windows 相同），走訪介面與取介面路徑
        // 不必重新盤點宿主裝置（每次約 0.2 ms：IOKit USB、序列埠、藍牙與登錄同步，且在協調者全停下執行）。《古墓奇兵：暗影》手把輪詢
        // 每秒約 50 次 SetupDiEnumDeviceInterfaces／SetupDiGetDeviceInterfaceDetailW，原本每次重建整棵 devnode 樹。節點只標成不存在、
        // 不刪除（setup 建立者除外，略過重建時也不會被刪），集合引用的節點仍有效。X64ARM_SETUPAPI_SET_SNAPSHOT=0 關閉。
        static const bool set_snapshot=[] {const auto* value=std::getenv("X64ARM_SETUPAPI_SET_SNAPSHOT");return !value || std::string_view(value)!="0";}();
        const bool set_member_read=set_snapshot && device_configuration_ &&
            (name=="SetupDiEnumDeviceInterfaces" || name=="SetupDiGetDeviceInterfaceDetailW" || name=="SetupDiGetDeviceInterfaceDetailA" ||
             name=="SetupDiEnumDeviceInfo" || name=="SetupDiDestroyDeviceInfoList");
        if(!set_member_read)refresh_device_configuration(enumerate_hid);
        auto& nodes=device_configuration_->nodes;
        // 自訂裝置屬性（SetupDiSetDevicePropertyW／CM_Set_DevNode_PropertyW 寫入的 DEVPROPKEY）：存在裝置硬體鍵下的
        // Properties\{fmtid}\<pid 四位十六進位>，預設值的型別為 0xFFFF0000｜DEVPROPTYPE。內建來源（device_property）優先。
        // 屬性放在裝置執行個體鍵（Enum\\<instance>）下，不隨 Device Parameters 的硬體值同步而改寫。
        const auto custom_property_root=[&](const DeviceNode& node){return folded(std::u16string(1,2)+u"\\system\\currentcontrolset\\enum\\"+node.id+u"\\properties\\");};
        const auto custom_property_path=[&](const DeviceNode& node,const DevicePropertyKey& key){
            constexpr char16_t digits[]=u"0123456789abcdef";std::u16string id;for(int shift=12;shift>=0;shift-=4)id+=digits[(key.id>>shift)&15U];
            if(key.id>0xffffU){id.clear();for(int shift=28;shift>=0;shift-=4)id+=digits[(key.id>>shift)&15U];}
            return custom_property_root(node)+guid_name(key.format)+u"\\"+id;};
        const auto custom_property=[&](const DeviceNode& node,const DevicePropertyKey& key)->std::optional<UnifiedDeviceProperty>{
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return {};
            const auto found=runtime_.registry.keys.find(folded(custom_property_path(node,key)));if(found==runtime_.registry.keys.end())return {};
            const auto value=found->second.find(u"");if(value==found->second.end() || (value->second.type&0xffff0000U)!=0xffff0000U)return {};
            return UnifiedDeviceProperty{value->second.type&0xffffU,value->second.bytes};};
        const auto custom_property_keys=[&](const DeviceNode& node){
            std::vector<DevicePropertyKey> keys;
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return keys;
            const auto prefix=custom_property_root(node);
            const auto hex=[](char16_t c)->int{return c>=u'0' && c<=u'9'?c-u'0':c>=u'a' && c<=u'f'?c-u'a'+10:-1;};
            for(auto item=runtime_.registry.keys.lower_bound(prefix);item!=runtime_.registry.keys.end() && item->first.starts_with(prefix);++item){
                const auto rest=std::u16string_view(item->first).substr(prefix.size()); // {8-4-4-4-12}\xxxx
                if(rest.size()<40 || rest[0]!=u'{' || rest[37]!=u'}' || rest[38]!=u'\\' || !item->second.contains(u""))continue;
                constexpr std::array<unsigned,16> order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};DevicePropertyKey key;bool valid=true;std::size_t at=1;
                for(unsigned i=0;i<16 && valid;++i){if(i==4 || i==6 || i==8 || i==10)++at;const auto high=hex(rest[at]),low=hex(rest[at+1]);at+=2;
                    if(high<0 || low<0)valid=false;else key.format[order[i]]=static_cast<std::uint8_t>(high*16+low);}
                for(const auto c:rest.substr(39)){const auto digit=hex(c);if(digit<0){valid=false;break;}key.id=key.id*16+static_cast<std::uint32_t>(digit);}
                if(valid)keys.push_back(key);
            }
            return keys;};
        // 寫入或刪除（DEVPROP_TYPE_EMPTY）自訂屬性；回傳 Win32 錯誤碼。內建鍵由裝置狀態決定，不能覆寫。
        const auto set_custom_property=[&](const DeviceNode& node,const DevicePropertyKey& key,std::uint32_t type,std::uint64_t buffer,std::uint64_t size)->std::uint32_t{
            if(key.format==legacy_property_format || key.format==instance_property_format || key.format==state_property_format || key.format==present_property_format || key.format==driver_property_format)return 5;
            if((type&~0x3fffU) || (type&0xfffU)>0x19U || (type&0x3000U)==0x3000U)return 13;
            if(type?(!buffer && size):(buffer || size))return 87;
            if(size>65536)return 8;
            if(!administrator())return 5;
            if(!type)return erase_registry_tree(runtime_.registry,registry_file_,custom_property_path(node,key));
            RegistryValue value;value.type=0xffff0000U|type;value.bytes.resize(static_cast<std::size_t>(size));if(size)memory.read(GuestAddress{buffer},value.bytes);
            return write_registry_key(runtime_.registry,registry_file_,custom_property_path(node,key),{{std::u16string{},std::move(value)}},{},output_limit);};
        // 裝置介面的 Device Parameters 鍵（SetupDiOpenDeviceInterfaceRegKey 與 CM_Open_Device_Interface_Key 共用）：建立時寫入 DeviceInstance、SymbolicLink（序列埠另有 PortName）。
        // create 為 false（CM 的 RegDisposition_OpenExisting）時鍵不存在回 ERROR_FILE_NOT_FOUND；SetupDiOpenDeviceInterfaceRegKey 與 RegDisposition_OpenAlways 會建立。回傳 Win32 錯誤與 HKEY。
        const auto interface_key_path=[&](const DeviceNode& node,const std::array<std::uint8_t,16>& guid){
            auto instance=node.port_name.empty()?node.id:node.port_name;std::replace(instance.begin(),instance.end(),u'\\',u'#');
            return folded(std::u16string(1,2)+u"\\system\\currentcontrolset\\control\\deviceclasses\\"+guid_name(guid)+u"\\"+instance+u"\\#\\device parameters");};
        // 刪除介面的 Device Parameters 鍵與子鍵（SetupDiDeleteDeviceInterfaceRegKey 與 CM_Delete_Device_Interface_Key 共用）：寫入 HKLM 需要系統管理員；
        // 鍵不存在回 ERROR_FILE_NOT_FOUND（與 CM_Delete_Class_Key 一致）。回傳 Win32 錯誤。
        const auto delete_interface_key=[&](const DeviceNode& node,const std::array<std::uint8_t,16>& guid)->std::uint32_t{
            if(!administrator())return 5;
            auto& registry=runtime_.registry;RegistryTransaction transaction(registry,registry_file_);if(transaction.error)return transaction.error;
            const auto path=interface_key_path(node,guid);if(!registry.keys.contains(path)){transaction.unchanged();return 2;}
            return erase_registry_tree_locked(registry,transaction,path);};
        const auto open_interface_key=[&](const DeviceNode& node,const std::array<std::uint8_t,16>& guid,std::uint32_t sam,bool create)->std::pair<std::uint32_t,std::uint64_t>{
            if(runtime_.registry.handles.size()>=4096)return {8,0};
            auto& registry=runtime_.registry;RegistryTransaction transaction(registry,registry_file_);if(transaction.error)return {transaction.error,0};
            const auto path=interface_key_path(node,guid);
            if(!create && !registry.keys.contains(path)){transaction.unchanged();return {2,0};}
            if(!registry.keys.contains(path)){
                std::map<std::u16string,RegistryValue> values;
                const auto add=[&](std::u16string key,std::u16string_view text){RegistryValue value;value.type=1;value.display_name=key;value.bytes=utf16_bytes(text);values.emplace(folded(std::move(key)),std::move(value));};
                add(u"DeviceInstance",node.id);add(u"SymbolicLink",node.interface_path);if(!node.port_name.empty())add(u"PortName",node.port_name);
                std::uint64_t added=0;for(const auto& [key,value]:values){(void)key;added+=value.bytes.size();}
                if(registry.bytes+added>output_limit || registry.values+values.size()>4096 || registry.keys.size()+12>4096)return {8,0};
                const auto before=registry;
                for(std::size_t end=1;;){registry.keys.try_emplace(path.substr(0,end));end=path.find(u'\\',end+1);if(end==path.npos)break;}
                registry.values+=static_cast<std::uint32_t>(values.size());registry.bytes+=added;registry.keys[path]=std::move(values);
                if(const auto error=transaction.commit();error){registry=before;return {error,0};}
            }
            const auto handle=registry.next_handle++;
            const auto access=sam&0x02000000U?0xf003fU:sam&~0x100U;
            registry.handles.emplace(handle,RegistryHandle{path,access});return {0,handle};
        };
        // 監視器節點要取得 gui_monitors()，原生 GUI 下會建立延遲的 AppKit（每程序約 0.12～0.23 秒），只查 HID、USB 或顯示配接器的無視窗程序不可付這個成本。
        // 節點尚未建立時，只有下列看得到監視器的呼叫才建立；之後由 refresh_device_configuration 持續同步。以 DEVINST、集合或介面 token 為輸入的入口
        // （CM_Get_Parent、CM_Get_DevNode_*、CM_Open_DevNode_Key、SetupDiEnum* 等）不列入：監視器的這些值只可能來自已建立的節點，且監視器沒有子節點，CM_Get_Parent 不會回傳它。
        const auto sees_monitor_nodes=[&]()->bool{
            const auto monitor_guid=[&](std::uint64_t pointer){
                std::array<std::uint8_t,16> guid{};if(pointer)memory.read(GuestAddress{pointer},guid);
                return guid==display_identity::monitor_class_guid || guid==display_identity::monitor_interface_guid;
            };
            const auto starts=[&](std::uint64_t pointer,std::u16string_view prefix){return pointer && folded(read(pointer)).starts_with(prefix);};
            // Monitor 類別、監視器介面或全部類別；指定其他列舉子（USB、HID 等）時看不到監視器。
            if(name.starts_with("SetupDiGetClassDevs")){
                const auto enumerator=folded(read(arg(1)));if(!enumerator.empty() && !enumerator.starts_with(u"display"))return false;
                return (arg(3)&4U)!=0 || monitor_guid(arg(0));
            }
            // 依身分開啟；建立裝置也要看得到，才能回報實例已存在。
            if(name=="SetupDiOpenDeviceInfoA" || name=="SetupDiOpenDeviceInfoW" || name=="SetupDiCreateDeviceInfoA" || name=="SetupDiCreateDeviceInfoW")return starts(arg(1),display_identity::monitor_instance_prefix);
            if(name=="SetupDiOpenDeviceInterfaceA" || name=="SetupDiOpenDeviceInterfaceW")return starts(arg(1),display_identity::monitor_interface_prefix);
            // 類別盤點與名稱查詢讀取由節點產生的類別資料。
            if(name.starts_with("SetupDiBuildClassInfoList"))return true;
            if(name.starts_with("SetupDiClassGuidsFromName"))return folded(read(arg(0)))==u"monitor";
            if(name.starts_with("SetupDiClassNameFromGuid") || name.starts_with("SetupDiGetClassDescription"))return monitor_guid(arg(0));
            if(name.starts_with("SetupDiOpenClassRegKey"))return !arg(0) || monitor_guid(arg(0));
            if(name.starts_with("CM_Locate_DevNode"))return starts(arg(1),display_identity::monitor_instance_prefix);
            // 走訪裝置樹：只有監視器的父節點之下才看得到；root 底下的第一個子節點是顯示配接器，走到這一步不必建立。
            if(name=="CM_Get_Child")return arg(1)==monitor_parent_node(*device_configuration_);
            if(name=="CM_Get_Sibling"){const auto item=nodes.find(static_cast<std::uint32_t>(arg(1)));return item!=nodes.end() && item->second.parent==monitor_parent_node(*device_configuration_);}
            if(name.starts_with("CM_Get_Device_ID_List")){
                const bool size=name.find("_Size")!=name.npos;const auto flags=static_cast<std::uint32_t>(arg(size?2:3));
                if(!(flags&0x203U))return true; // 沒有列舉子、服務或類別篩選：列出全部節點。監視器沒有服務名稱，服務篩選看不到。
                const auto filter=folded(read(arg(size?1:0)));
                return ((flags&1U) && filter==u"display") || ((flags&0x200U) && filter==display_identity::monitor_class_name);
            }
            if(name.starts_with("CM_Get_Device_Interface_List")){
                const bool size=name.find("_Size")!=name.npos;
                return monitor_guid(arg(size?1:0)) || starts(arg(size?2:1),display_identity::monitor_instance_prefix);
            }
            if(name.starts_with("CM_Get_Device_Interface_Property") || name.starts_with("CM_Set_Device_Interface_Property") || name.starts_with("CM_Open_Device_Interface_Key") ||
               name.starts_with("CM_Delete_Device_Interface_Key"))return starts(arg(0),display_identity::monitor_interface_prefix);
            // 裝置查詢列出全部裝置與介面，包含監視器。
            if(name.starts_with("DevGetObject"))return true;
            return false;
        };
        if(device_configuration_->monitor_nodes.empty() && sees_monitor_nodes())sync_monitor_nodes(*device_configuration_,gui_monitors());
        if(name=="CM_Is_Dock_Station_Present"){
            if(!arg(0))return finish(3);
            const bool docked=std::any_of(nodes.begin(),nodes.end(),[](const auto& entry){
                const auto& node=entry.second;
                if(!node.present || node.pending_set)return false;
                // CM_DRP_CAPABILITIES 的 REG_DWORD 由匯流排列舉子提供，DockDevice 是第 3 位元。
                const auto item=node.properties.find(16);
                if(item==node.properties.end())return false;
                const auto& value=item->second.second;
                return value.type==4 && value.bytes.size()==4 && (value.bytes.front()&8U)!=0;
            });
            memory.store(GuestAddress{arg(0)},32,docked);
            return finish(0);
        }
        if(name=="CM_Connect_MachineA" || name=="CM_Connect_MachineW"){
            // 自 Windows 8 起不能連線遠端電腦；本機（NULL、空字串、"."、LOCALHOST 或電腦名稱，可帶 \\ 前綴）取得 handle。
            if(!arg(1))return finish(3);memory.check(GuestAddress{arg(1)},x86_?4:8,Access::Write);auto server=folded(read(arg(0)));if(server.starts_with(u"\\\\"))server.erase(0,2);
            if(!server.empty() && server!=u"." && server!=u"localhost" && server!=u"x64arm")return finish(49);
            if(device_configuration_->machines.size()>=256)return finish(2);const auto handle=allocate_heap(memory,16);if(!handle)return finish(2);
            device_configuration_->machines.insert(handle);memory.store(GuestAddress{arg(1)},x86_?32:64,handle);return finish(0);
        }
        if(name=="CM_Disconnect_Machine"){
            if(!arg(0))return finish(0);if(!device_configuration_->machines.erase(arg(0)))return finish(49);(void)free_heap(memory,arg(0),state);return finish(0);
        }
        if(name=="CMP_WaitNoPendingInstallEvents")return finish(0); // 裝置安裝在 SetupAPI 呼叫內同步完成，沒有排隊中的安裝事件：WAIT_OBJECT_0。
        if(name.starts_with("CM_Enumerate_Enumerators")){
            // (ulEnumIndex, Buffer, pulLength, ulFlags)：Enum 鍵下的列舉子名稱（依名稱排序，不分大小寫去重）。
            if(!arg(1) || !arg(2))return finish(3);if(arg(3))return finish(4);
            std::map<std::u16string,std::u16string> enumerators;for(const auto& [handle,node]:nodes){(void)handle;if(!node.pending_set && !node.enumerator.empty())enumerators.try_emplace(folded(node.enumerator),node.enumerator);}
            const auto index=static_cast<std::uint32_t>(arg(0));if(index>=enumerators.size())return finish(37);
            const auto& text=std::next(enumerators.begin(),static_cast<std::ptrdiff_t>(index))->second;const auto ansi=utf16_to_ansi(text);const auto required=(wide?text.size():ansi.size())+1;
            const auto capacity=memory.load(GuestAddress{arg(2)},32);memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,required);if(capacity<required)return finish(26);
            auto bytes=wide?utf16_bytes(text):std::vector<std::uint8_t>(ansi.begin(),ansi.end());if(!wide)bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);return finish(0);
        }
        if(name.starts_with("CM_Get_Device_Interface_Alias")){
            // (pszDeviceInterface, AliasInterfaceGuid, pszAliasDeviceInterface, pulLength, ulFlags)：裝置模型中同一裝置的所有介面類別共用同一個符號連結。
            if(!arg(0) || !arg(1) || !arg(3))return finish(3);if(arg(4))return finish(4);
            const auto path=folded(read(arg(0)));std::array<std::uint8_t,16> guid{};memory.read(GuestAddress{arg(1)},guid);
            const auto found=std::find_if(nodes.begin(),nodes.end(),[&](const auto& item){return !item.second.pending_set && !item.second.interface_path.empty() && folded(item.second.interface_path)==path;});
            if(found==nodes.end() || !supports_interface(found->second,guid))return finish(55);
            const auto& text=found->second.interface_path;const auto ansi=utf16_to_ansi(text);const auto required=(wide?text.size():ansi.size())+1;
            const auto capacity=memory.load(GuestAddress{arg(3)},32);memory.check(GuestAddress{arg(3)},4,Access::Write);memory.store(GuestAddress{arg(3)},32,required);
            if(!arg(2) || capacity<required)return finish(26);auto bytes=wide?utf16_bytes(text):std::vector<std::uint8_t>(ansi.begin(),ansi.end());if(!wide)bytes.push_back(0);memory.write(GuestAddress{arg(2)},bytes);return finish(0);
        }
#include "windows_device_interface_property_calls.inc"
#include "windows_device_query.inc"
        if(name.starts_with("SetupDiClass") || name.starts_with("SetupDiGetClassDescription") || name.starts_with("SetupDiBuildClassInfoList") || name.starts_with("SetupDiOpenClassRegKey") ||
           name=="CM_Enumerate_Classes" || name.starts_with("CM_Get_Class_") || name.starts_with("CM_Open_Class_Key") || name.starts_with("CM_Set_Class_Registry_Property") ||
           name.starts_with("CM_Set_Class_Property")){
#include "windows_setup_classes.inc"
        }

        // SetupAPI 的集合只引用同一組 CM devnode；軟體 key 由共用裝置模型產生。
        if(name.starts_with("SetupDi") || name=="DiUninstallDevice" || name=="DiInstallDevice" || name=="DiRollbackDriver" || name=="DiShowUpdateDevice"){
#include "windows_setupapi.inc"
        }
        if(name=="CM_Create_DevNodeA" || name=="CM_Create_DevNodeW"){
            // (pdnDevInst, pDeviceID, dnParent, ulFlags)：在 root 之下建立 root 列舉 devnode 並寫入 Enum\<instance>，與 SetupAPI 註冊的裝置同一模型（可由 DIF_REMOVE 移除）。
            // CM_CREATE_DEVNODE_GENERATE_ID：pDeviceID 為裝置名稱，實例編號取最小未使用的四位數；否則須為 ROOT\<裝置>\<實例>。
            // CM_CREATE_DEVNODE_PHANTOM 建立不存在的 devnode；NO_WAIT_INSTALL／DO_NOT_INSTALL 不改變狀態（沒有安裝程序可啟動），裝置停在 CM_PROB_FAILED_INSTALL。
            const auto flags=static_cast<std::uint32_t>(arg(3));
            if(!arg(0) || !arg(1))return finish(3);if(flags&~0xfU)return finish(4);
            if(static_cast<std::uint32_t>(arg(2))!=1)return finish(5);
            if(!administrator())return finish(0x33);
            auto& all=device_configuration_->nodes;auto requested=read(arg(1));for(auto& c:requested)if(c>=u'a' && c<=u'z')c=static_cast<char16_t>(c-32);
            std::u16string id;
            if(flags&4U){
                if(requested.empty() || requested.find(u'\\')!=requested.npos || requested.size()>200)return finish(0x1e);
                for(unsigned number=0;number<10000 && id.empty();++number){
                    const auto digits=std::to_string(number);auto candidate=u"ROOT\\"+requested+u"\\"+std::u16string(4-digits.size(),u'0');candidate.append(digits.begin(),digits.end());
                    if(std::none_of(all.begin(),all.end(),[&](const auto& item){return folded(item.second.id)==folded(candidate);}))id=std::move(candidate);
                }
                if(id.empty())return finish(0x10);
            }else{
                const auto first=requested.find(u'\\'),second=first==requested.npos?requested.npos:requested.find(u'\\',first+1);
                if(second==requested.npos || second==first+1 || second+1>=requested.size() || requested.find(u'\\',second+1)!=requested.npos || requested.size()>200 || requested.substr(0,first)!=u"ROOT")return finish(0x1e);
                if(std::any_of(all.begin(),all.end(),[&](const auto& item){return folded(item.second.id)==folded(requested);}))return finish(0x10);
                id=std::move(requested);
            }
            auto& configuration=*device_configuration_;if(all.size()>=65536)return finish(2);
            while(all.contains(configuration.next_dynamic_node)){if(configuration.next_dynamic_node==UINT32_MAX)return finish(2);++configuration.next_dynamic_node;}
            memory.check(GuestAddress{arg(0)},4,Access::Write);
            DeviceNode node;node.id=std::move(id);node.enumerator=u"ROOT";node.parent=1;node.setup_created=true;node.phantom=(flags&2U)!=0;node.present=!node.phantom;
            text_property(node,23,u"EnumeratorName",node.enumerator);number_property(node,11,u"ConfigFlags",0x40U); // CONFIGFLAG_FINISH_INSTALL
            node.status=node.present?0x0401U:0U;node.problem=node.present?setup_problem(node):0U; // DN_HAS_PROBLEM｜DN_ROOT_ENUMERATED
            if(const auto error=write_enum_key(runtime_.registry,registry_file_,node,output_limit))return finish(error==8?2U:0x1dU);
            const auto handle=configuration.next_dynamic_node++;all.emplace(handle,std::move(node));
            memory.store(GuestAddress{arg(0)},32,handle);return finish(0);
        }
        if(name.starts_with("CM_Locate_DevNode")){
            if(!arg(0))return finish(3);if(arg(2)&~3U)return finish(4);const auto id=folded(read(arg(1)));
            const auto node=id.empty()?nodes.find(1):std::find_if(nodes.begin(),nodes.end(),[&](const auto& entry){return !entry.second.pending_set && folded(entry.second.id)==id;});
            if(node==nodes.end() || (!node->second.present && !(arg(2)&1U)))return finish(13);memory.store(GuestAddress{arg(0)},32,node->first);return finish(0);
        }
        if(name.starts_with("CM_Get_Device_ID_List")){
            const bool size=name.find("_Size")!=name.npos;const auto flags=static_cast<std::uint32_t>(arg(size?2:3));
            if(flags&~0x303U || ((flags&3U)==3) || ((flags&3U) && (flags&0x200U)))return finish(4);
            const auto filter=folded(read(arg(size?1:0)));if((flags&(3U|0x200U)) && filter.empty())return finish(3);
            std::u16string list;
            for(const auto& [handle,node]:nodes){
                (void)handle;if(node.pending_set)continue;if((flags&0x100) && !node.present)continue;if((flags&1) && folded(node.enumerator)!=filter)continue;if((flags&2) && folded(node.service)!=filter)continue;if((flags&0x200) && folded(node.class_guid)!=filter)continue;
                list+=node.id;list.push_back(0);
            }
            list.push_back(0);if(list.size()==1)list.push_back(0);const auto encoded=utf16_to_utf8(list);const auto length=wide?list.size():encoded.size();
            if(size){if(!arg(0))return finish(3);memory.store(GuestAddress{arg(0)},32,length);return finish(0);}
            if(!arg(1))return finish(3);if(arg(2)<length)return finish(26);
            if(wide)memory.write(GuestAddress{arg(1)},std::span(reinterpret_cast<const std::uint8_t*>(list.data()),list.size()*2));else memory.write(GuestAddress{arg(1)},std::span(reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()));return finish(0);
        }
        if(name.starts_with("CM_Get_Device_Interface_List")){
            // CM_GET_DEVICE_INTERFACE_LIST_PRESENT／ALL_DEVICES；可依裝置執行個體篩選，結果為多字串的介面路徑。
            const bool size=name.find("_Size")!=name.npos;const auto guid_at=arg(size?1:0),device_at=arg(size?2:1);const auto flags=static_cast<std::uint32_t>(arg(size?3:4));
            if(flags&~1U)return finish(11);if(!guid_at)return finish(3);std::array<std::uint8_t,16> guid{};memory.read(GuestAddress{guid_at},guid);
            const auto device=device_at?folded(read(device_at)):std::u16string{};std::u16string list;bool device_found=device.empty();
            for(const auto& [handle,node]:nodes){
                (void)handle;if(node.pending_set)continue;if(!device.empty()){if(folded(node.id)!=device)continue;device_found=true;}
                if(!(flags&1U) && !node.present)continue;if(node.interface_path.empty() || !supports_interface(node,guid))continue;
                list+=node.interface_path;list.push_back(0);
            }
            if(!device_found)return finish(13);
            list.push_back(0);const auto encoded=utf16_to_utf8(list);const auto length=wide?list.size():encoded.size();
            if(size){if(!arg(0))return finish(3);memory.store(GuestAddress{arg(0)},32,length);return finish(0);}
            if(!arg(2))return finish(3);if(static_cast<std::uint32_t>(arg(3))<length)return finish(26);
            if(wide)memory.write(GuestAddress{arg(2)},std::span(reinterpret_cast<const std::uint8_t*>(list.data()),list.size()*2));else memory.write(GuestAddress{arg(2)},std::span(reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()));return finish(0);
        }
        if(name=="CM_Get_Depth"){
            if(!arg(0))return finish(3);
            const auto handle=static_cast<std::uint32_t>(arg(1));
            if(!handle)return finish(5);
            if(arg(2))return finish(4);
            auto ancestor=nodes.find(handle);
            if(ancestor==nodes.end())return finish(5);
            std::uint32_t depth=0;
            for(;;){
                if(ancestor==nodes.end() || ancestor->second.pending_set || !ancestor->second.present)return finish(13);
                if(!ancestor->second.parent)break;
                // 同一棵樹中，祖先數必定小於節點數。失效連結與循環均無有效深度。
                if(++depth>=nodes.size())return finish(13);
                ancestor=nodes.find(ancestor->second.parent);
            }
            memory.store(GuestAddress{arg(0)},32,depth);
            return finish(0);
        }
#include "cm_resource_configuration.inc"
        const auto node_at=name=="CM_Get_DevNode_Status"?arg(2):name=="CM_Get_Device_ID_Size" || name=="CM_Get_Child" || name=="CM_Get_Parent" || name=="CM_Get_Sibling"?arg(1):arg(0);
        const auto found=nodes.find(static_cast<std::uint32_t>(node_at));if(found==nodes.end())return finish(13);const auto& node=found->second;
        if(name=="CM_Get_Child" || name=="CM_Get_Parent" || name=="CM_Get_Sibling"){
            if(!arg(0))return finish(3);if(arg(2))return finish(4);std::uint32_t next=0;
            if(name=="CM_Get_Parent")next=node.parent;
            else for(const auto& [handle,candidate]:nodes)if(!candidate.pending_set && (name=="CM_Get_Child"?candidate.parent==found->first:handle>found->first && node.parent && candidate.parent==node.parent)){next=handle;break;}
            if(!next)return finish(13);memory.store(GuestAddress{arg(0)},32,next);return finish(0);
        }
        if(name=="CM_Add_IDA" || name=="CM_Add_IDW"){
            if(!arg(1))return finish(3);
            if(arg(2)>1)return finish(4);
            if(node.pending_set)return finish(13);
            initialize_tokens();
            if(!runtime_.token_objects.at(effective_token_id()).has_privilege(10,true))return finish(51);
            if(!node.parent || folded(node.enumerator)!=u"root")return finish(5);
            const auto id=read(arg(1));
            if(id.empty() || id.size()>=200)return finish(0x1e);
            return finish(append_device_id(runtime_.registry,registry_file_,found->second,arg(2)!=0,id,output_limit));
        }
        if(name=="CM_Enable_DevNode" || name=="CM_Disable_DevNode"){
            const bool enable=name=="CM_Enable_DevNode";const auto flags=static_cast<std::uint32_t>(arg(1));
            if(enable?flags!=0:(flags&~15U)!=0)return finish(4);
            if(!administrator())return finish(51);if(!node.present)return finish(13);
            // 原生橋接裝置沒有宣告 DN_DISABLEABLE；不可僅修改 devnode 狀態冒充停用硬體。
            if(!enable)return finish(40);
            return finish((node.status&8U) && !node.problem?0U:48U);
        }
        if(name=="CM_Get_DevNode_Status"){
            if(!arg(0) || !arg(1))return finish(3);if(arg(3))return finish(4);memory.check(GuestAddress{arg(0)},4,Access::Write);memory.check(GuestAddress{arg(1)},4,Access::Write);
            memory.store(GuestAddress{arg(0)},32,node.status);memory.store(GuestAddress{arg(1)},32,node.problem);return finish(0);
        }
        if(name=="CM_Get_Device_ID_Size"){if(!arg(0))return finish(3);if(arg(2))return finish(4);memory.store(GuestAddress{arg(0)},32,node.id.size());return finish(0);}
        if(name=="CM_Get_Device_IDA" || name=="CM_Get_Device_IDW"){
            if(!arg(1))return finish(3);if(arg(3))return finish(4);const auto ansi=utf16_to_ansi(node.id);if(arg(2)<=(wide?node.id.size():ansi.size()))return finish(26);
            auto bytes=wide?utf16_bytes(node.id):std::vector<std::uint8_t>(ansi.begin(),ansi.end());if(!wide)bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);return finish(0);
        }
        if(name.starts_with("CM_Set_DevNode_Registry_Property")){
            // (dnDevInst, ulProperty, Buffer, ulLength, ulFlags)：CM_DRP_*＝SPDRP_*＋1；與 SetupDiSetDeviceRegistryProperty 相同的可寫屬性與儲存方式
            // （寫入 Enum\\<instance>），Buffer 為 NULL 表示刪除。需要系統管理員權限。
            if(arg(4))return finish(4);const auto drp=static_cast<std::uint32_t>(arg(1)),size=static_cast<std::uint32_t>(arg(3));
            if(!drp)return finish(0x35); // CR_INVALID_PROPERTY
            const auto property=drp-1;
            constexpr std::array<std::uint32_t,13> settable{0,1,2,0xa,0xc,0xd,0x11,0x12,0x19,0x1a,0x1b,0x1d,0x21};
            const auto writable=std::find_if(setup_property_names.begin(),setup_property_names.end(),[&](const auto& item){return item.first==drp;});
            if(writable==setup_property_names.end() || std::find(settable.begin(),settable.end(),property)==settable.end())return finish(0x35);
            if(!arg(2) && size)return finish(3);
            if(node.pending_set)return finish(13);
            if(!administrator())return finish(0x33);
            const bool number=property==10 || property==0x19 || property==0x1a || property==0x1b || property==0x21,multiple=property==1 || property==2 || property==0x11 || property==0x12;
            auto& target=found->second;auto saved=target;
            if(!arg(2))target.properties.erase(drp);
            else{
                if(size>65536)return finish(0x1f);std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{arg(2)},bytes);
                RegistryValue value;value.display_name=std::u16string(writable->second);value.type=number?4U:multiple?7U:1U;
                if(number){if(size!=4)return finish(0x1f);value.bytes=std::move(bytes);}
                else if(wide){if(size%2)return finish(0x1f);value.bytes=std::move(bytes);}
                else{
                    std::u16string converted;std::string part;
                    for(const auto byte:bytes){if(byte){part.push_back(static_cast<char>(byte));continue;}converted+=ansi_to_utf16(part);converted.push_back(0);part.clear();}
                    if(!part.empty()){converted+=ansi_to_utf16(part);converted.push_back(0);}value.bytes=utf16_bytes(converted);
                }
                if(!number){const auto ends_with_nul=[&]{const auto n=value.bytes.size();return n>=2 && !value.bytes[n-1] && !value.bytes[n-2];};
                    if(!ends_with_nul()){value.bytes.push_back(0);value.bytes.push_back(0);}
                    if(multiple && (value.bytes.size()<4 || value.bytes[value.bytes.size()-3] || value.bytes[value.bytes.size()-4])){value.bytes.push_back(0);value.bytes.push_back(0);}}
                target.properties.insert_or_assign(drp,std::pair{value.display_name,std::move(value)});
            }
            if(const auto error=write_enum_key(runtime_.registry,registry_file_,target,output_limit)){target=std::move(saved);return finish(error==5?0x33U:error==8?2U:0x1dU);}
            device_configuration_->usb_snapshot.reset(); // 下一次盤點重新同步宿主 USB 節點
            return finish(0);
        }
        if(name.starts_with("CM_Get_DevNode_Registry_Property")){
            if(!arg(4))return finish(3);if(arg(5))return finish(4);const auto property=node.properties.find(static_cast<std::uint32_t>(arg(1)));
            if(arg(1)<1 || arg(1)>37)return finish(53);if(property==node.properties.end())return finish(37);
            const auto bytes=property_bytes(property->second.second,wide);const auto capacity=memory.load(GuestAddress{arg(4)},32);memory.check(GuestAddress{arg(4)},4,Access::Write);if(arg(2))memory.check(GuestAddress{arg(2)},4,Access::Write);
            if(arg(3) && capacity>=bytes.size())memory.check(GuestAddress{arg(3)},bytes.size(),Access::Write);
            memory.store(GuestAddress{arg(4)},32,bytes.size());if(arg(2))memory.store(GuestAddress{arg(2)},32,property->second.second.type);
            if(!arg(3) || capacity<bytes.size())return finish(26);memory.write(GuestAddress{arg(3)},bytes);return finish(0);
        }
        if(name=="CM_Get_DevNode_PropertyW"){
            if(arg(5))return finish(4);if(!arg(1) || !arg(2) || !arg(4))return finish(3);
            const auto capacity=memory.load(GuestAddress{arg(4)},32);if(!arg(3) && capacity)return finish(3);
            const auto key=read_device_property_key(memory,arg(1));if(!valid_device_property_key(key))return finish(53);
            auto property=device_property(node,key,nodes);if(!property)property=custom_property(node,key);if(!property)return finish(37);
            memory.check(GuestAddress{arg(2)},4,Access::Write);memory.check(GuestAddress{arg(4)},4,Access::Write);
            const bool fits=arg(3) && capacity>=property->bytes.size();if(fits)memory.check(GuestAddress{arg(3)},property->bytes.size(),Access::Write);
            memory.store(GuestAddress{arg(2)},32,property->type);memory.store(GuestAddress{arg(4)},32,property->bytes.size());
            if(!fits)return finish(26);memory.write(GuestAddress{arg(3)},property->bytes);return finish(0);
        }
        if(name=="CM_Set_DevNode_PropertyW"){
            // (dnDevInst, PropertyKey, PropertyType, PropertyBuffer, PropertyBufferSize, ulFlags)
            if(arg(5))return finish(4);if(!arg(1))return finish(3);
            const auto key=read_device_property_key(memory,arg(1));if(!valid_device_property_key(key))return finish(53);
            const auto error=set_custom_property(node,key,static_cast<std::uint32_t>(arg(2)),arg(3),static_cast<std::uint32_t>(arg(4)));
            return finish(error==0?0U:error==5?0x33U:error==8?2U:error==87?3U:error==13?0x1fU:0x13U);
        }
        if(name=="CM_Get_DevNode_Property_Keys"){
            // (dnDevInst, PropertyKeyArray, PropertyKeyCount, ulFlags)：列出 device_property 實際有值的鍵。
            if(arg(3))return finish(4);if(!arg(2))return finish(3);const auto capacity=memory.load(GuestAddress{arg(2)},32);if(!arg(1) && capacity)return finish(3);
            auto keys=device_property_keys(node,nodes);for(const auto& key:custom_property_keys(node))if(std::find(keys.begin(),keys.end(),key)==keys.end())keys.push_back(key);
            memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,keys.size());
            if(!arg(1) || capacity<keys.size())return finish(26);
            std::vector<std::uint8_t> bytes;for(const auto& key:keys){bytes.insert(bytes.end(),key.format.begin(),key.format.end());for(unsigned shift=0;shift<32;shift+=8)bytes.push_back(static_cast<std::uint8_t>(key.id>>shift));}
            memory.write(GuestAddress{arg(1)},bytes);return finish(0);
        }
        if(name=="CM_Reenumerate_DevNode"){
            // (dnDevInst, ulFlags)：本次呼叫已重新盤點宿主裝置並同步裝置樹（上方 refresh_device_configuration）。
            if(arg(1)&~7U)return finish(4);return finish(0);
        }
        if(name=="CM_Open_DevNode_Key"){
            if(!arg(4))return finish(3);if(arg(3)>1)return finish(31);if(arg(5)&~0x301U || (arg(5)&0x300U)==0x300U)return finish(4);
            if(arg(2) || (arg(5)&0x300U))return finish(52);if(arg(1)&~0x20119U)return finish(51);
            if(runtime_.registry.handles.size()>=4096)return finish(2);memory.check(GuestAddress{arg(4)},x86_?4:8,Access::Write);
            auto& registry=runtime_.registry;
            // 有 hardware 值表的節點：硬體鍵只放這些值，下面的屬性補寫分支因鍵已存在而不會執行。
            if(!(arg(5)&1) && !node.hardware.empty() && sync_hardware_key(registry,registry_file_,&registry_store_cache_,node,output_limit))return finish(51);
            RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_);if(transaction.error)return finish(51);
            // 裝置鍵通常已存在；沿用快取避免每次都重新解析整個登錄檔，只有實際寫入才使快取失效。
            bool committed=false;
            const auto path=device_key_path(node,(arg(5)&1)!=0);
            if((arg(5)&1) && node.class_guid.empty())return finish(46);
            const auto missing_software=(arg(5)&1) && std::any_of(node.software.begin(),node.software.end(),[&](const auto& item){
                const auto key=registry.keys.find(path);return key==registry.keys.end() || !key->second.contains(item.first);});
            if(registry.keys.contains(path) && missing_software){
                const auto before=registry;auto& values=registry.keys[path];
                for(const auto& [value_name,data]:node.software)if(values.emplace(value_name,data).second){registry.bytes+=data.bytes.size();++registry.values;}
                if(const auto error=transaction.commit();error){registry=before;return finish(51);}
                committed=true;
            }
            if(!registry.keys.contains(path)){
                std::uint64_t added=0;for(const auto& [property,data]:node.properties){(void)property;added+=data.second.bytes.size();}
                if(registry.bytes+added>output_limit || registry.values+node.properties.size()>4096 || registry.keys.size()+12>4096)return finish(2);
                const auto before=registry;
                for(std::size_t end=1;;){registry.keys.try_emplace(path.substr(0,end));end=path.find(u'\\',end+1);if(end==path.npos)break;}
                auto& values=registry.keys[path];for(const auto& [property,data]:node.properties){(void)property;values.emplace(folded(data.first),data.second);}
                registry.bytes+=added;registry.values+=node.properties.size();
                if(arg(5)&1)for(const auto& [value_name,data]:node.software)if(values.emplace(value_name,data).second){registry.bytes+=data.bytes.size();++registry.values;}
                if(const auto error=transaction.commit();error){registry=before;return finish(51);}
                committed=true;
            }
            if(!committed)transaction.unchanged();
            const auto handle=registry.next_handle++;registry.handles.emplace(handle,RegistryHandle{path,static_cast<std::uint32_t>(arg(1)&~0x100U)});memory.store(GuestAddress{arg(4)},x86_?32:64,handle);return finish(0);
        }
        throw HostCallFault("尚未實作裝置組態服務："+std::string(name));
    }catch(const driver_store::Error& error){last_error_=error.code;return finish(0);}
    catch(const std::invalid_argument&){if(name.starts_with("CM_"))return finish(31);last_error_=13;return finish(0);}
    catch(const MemoryFault&){if(name.starts_with("Setup") || name.starts_with("Di")){last_error_=87;return finish(name.starts_with("SetupDiGetClassDevs") || name.starts_with("SetupDiCreateDeviceInfoList") || name=="SetupDiOpenDevRegKey" || name.starts_with("SetupDiCreateDevRegKey") || name=="SetupDiOpenDeviceInterfaceRegKey"?(x86_?UINT32_MAX:UINT64_MAX):0);}return finish(3);}
    catch(const std::bad_alloc&){if(name.starts_with("Setup") || name.starts_with("Di")){last_error_=8;return finish(name.starts_with("SetupDiGetClassDevs") || name.starts_with("SetupDiCreateDeviceInfoList") || name=="SetupDiOpenDevRegKey" || name.starts_with("SetupDiCreateDevRegKey") || name=="SetupDiOpenDeviceInterfaceRegKey"?(x86_?UINT32_MAX:UINT64_MAX):0);}return finish(2);}
}
}
