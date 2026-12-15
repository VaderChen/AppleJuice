#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>
namespace x64arm {
struct EventSource {
    std::u16string source,log;
    bool operator==(const EventSource&) const = default;
};
struct EventRecord {
    std::vector<std::uint8_t> bytes;
    std::u16string channel;
    std::uint64_t parent{};
    bool operator==(const EventRecord&) const = default;
};
struct EventQuery {
    std::vector<EventRecord> records;
    std::size_t position{};
    std::uint64_t thread{};
    // EvtGetQueryInfo：查詢的路徑（通道名稱或記錄檔路徑）。
    std::vector<std::u16string> names;
    bool operator==(const EventQuery&) const = default;
};
struct EventRenderContext {
    std::uint32_t flags{};
    std::vector<std::string> paths;
    bool operator==(const EventRenderContext&) const = default;
};
struct LegacyEventReader {
    std::u16string channel;
    std::int64_t position{};bool positioned{};
    // OpenBackupEventLog：開啟時讀入的備份檔紀錄；NotifyChangeEventLog 登記的事件物件 handle（0 表示未登記）。
    bool from_backup{};std::vector<EventRecord> backup;std::uint64_t notify{};
    bool operator==(const LegacyEventReader&) const=default;
};
// EvtOpenChannelEnum 的通道名稱與目前位置。
struct EventChannelEnum {
    std::vector<std::u16string> names;
    std::size_t position{};
    bool operator==(const EventChannelEnum&) const = default;
};
// EvtOpenChannelConfig：開啟時讀入登錄設定；EvtSetChannelConfigProperty 只改這份副本，EvtSaveChannelConfig 才寫回登錄（dirty 為屬性 ID 位元）。
struct EventChannelConfig {
    std::u16string channel, display, access, file;
    std::uint64_t max_size{};
    bool retention{}, auto_backup{};
    std::uint32_t dirty{};
    bool operator==(const EventChannelConfig&) const = default;
};
// EvtOpenLog：通道或匯出檔。
struct EventLogFile {
    std::u16string channel, display, path;
    bool from_file{};
    bool operator==(const EventLogFile&) const = default;
};
// EvtCreateBookmark／EvtUpdateBookmark：通道與紀錄編號。
struct EventBookmark {
    std::u16string channel;
    std::uint32_t record{};
    bool set{};
    bool operator==(const EventBookmark&) const = default;
};
// EvtSubscribe：拉取模式（signal 事件＋EvtNext）或推送模式（callback 在執行緒池呼叫）；next 是下一筆要交付的紀錄編號。
struct EventSubscription {
    std::u16string channel, display;
    std::string query;
    std::uint32_t next{};
    std::uint64_t signal{}, callback{}, context{};
    bool queued{};
    std::uint64_t delivering{}; // 正在執行推送回呼的客體執行緒（0 表示沒有）。
    // EvtClose 在其他執行緒回呼期間等待：1＝已要求關閉（不再交付新紀錄），2＝等待完成，待服務重新進入時移除。
    std::uint8_t closing{};
    bool operator==(const EventSubscription&) const = default;
};
// 發行者中繼資料的陣列項目（通道參照、層級、工作、作業碼、關鍵字）：名稱、值、訊息識別碼、旗標、通道參照的索引與工作的事件 GUID。
struct EventMetadataItem {
    std::u16string name;
    std::uint64_t value{};
    std::uint32_t message{0xffffffffU}, flags{}, index{};
    std::array<std::uint8_t,16> guid{};
    bool operator==(const EventMetadataItem&) const = default;
};
// 資訊清單的事件定義（EvtNextEventMetadata 的 handle）；範本為 XML 文字。
struct EventDefinition {
    std::uint32_t id{}, version{}, channel{}, level{}, opcode{}, task{}, message{0xffffffffU};
    std::uint64_t keywords{};
    std::u16string template_xml;
    bool operator==(const EventDefinition&) const = default;
};
// EvtOpenPublisherMetadata：傳統事件來源（EventLog\<記錄>\<來源>）或資訊清單發行者（WINEVT\Publishers\{GUID}），開啟時讀入登錄與 WEVT_TEMPLATE。
// archived：由 EvtArchiveExportedLog 產生的 LocaleMetaData 讀入，訊息改查 archive（0 事件訊息、1 參數訊息、2 類別訊息）。
struct EventPublisherMetadata {
    std::u16string name, resource_file, parameter_file, message_file, category_file, help_link;
    std::array<std::uint8_t,16> guid{};
    std::uint32_t message{0xffffffffU}, locale{};
    bool legacy{}, archived{};
    std::array<std::vector<EventMetadataItem>,5> arrays; // 通道參照、層級、工作、作業碼、關鍵字
    std::vector<EventDefinition> events;
    std::array<std::map<std::uint32_t,std::u16string>,3> archive;
    bool operator==(const EventPublisherMetadata&) const = default;
};
// EvtGetPublisherMetadataProperty 傳回的物件陣列：陣列種類（0～4，同上）與項目複本（發行者 handle 關閉後仍可使用）。
struct EventObjectArray {
    unsigned kind{};
    std::vector<EventMetadataItem> items;
    bool operator==(const EventObjectArray&) const = default;
};
// EvtOpenEventMetadataEnum：事件定義複本與目前位置。
struct EventMetadataEnum {
    std::vector<EventDefinition> events;
    std::size_t position{};
    bool operator==(const EventMetadataEnum&) const = default;
};
struct EventLogState {
    std::uint64_t next{0x69000000};
    std::map<std::uint64_t,EventSource> sources;
    std::map<std::uint64_t,LegacyEventReader> readers;
    std::map<std::uint64_t,EventQuery> queries;
    std::map<std::uint64_t,EventRecord> events;
    std::map<std::uint64_t,EventRenderContext> contexts;
    std::set<std::uint64_t> sessions;
    std::map<std::uint64_t,EventChannelEnum> channel_enums;
    std::map<std::uint64_t,EventChannelConfig> channel_configs;
    std::map<std::uint64_t,EventLogFile> log_files;
    std::map<std::uint64_t,EventBookmark> bookmarks;
    std::map<std::uint64_t,EventSubscription> subscriptions;
    std::map<std::uint64_t,EventChannelEnum> publisher_enums;
    std::map<std::uint64_t,EventPublisherMetadata> publishers;
    std::map<std::uint64_t,EventObjectArray> object_arrays;
    std::map<std::uint64_t,EventMetadataEnum> metadata_enums;
    std::map<std::uint64_t,EventDefinition> event_metadata;
    bool operator==(const EventLogState&) const = default;
};
}
