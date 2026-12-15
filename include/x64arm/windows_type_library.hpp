#pragma once
#include <cstdint>
#include <array>
#include <optional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "x64arm/guest_callback.hpp"
namespace x64arm {
namespace typelib {struct Library;}
struct TypeLibraryView {
    std::shared_ptr<const typelib::Library> data;
    std::string path;
    std::uint64_t library{};
    std::int32_t index{-1};
    std::uint32_t references{1};
    std::vector<std::uint64_t> modules{};
    bool operator==(const TypeLibraryView&)const;
};
struct TypeLibraryAllocation {
    std::uint64_t owner{};
    std::uint8_t kind{};
    std::vector<std::uint64_t> strings;
    bool operator==(const TypeLibraryAllocation&)const=default;
};
struct TypeLibraryInvocation {
    struct Parameter {
        std::uint16_t type{},flags{};
        bool indirect{};
        std::uint64_t source{};
        std::uint32_t argument{UINT32_MAX};
        std::optional<std::array<std::uint8_t,16>> interface_id;
        std::uint64_t writeback{};
        std::uint16_t writeback_type{};
        bool operator==(const Parameter&)const=default;
    };
    std::uint64_t owner{},result{},exception{},argument_error{};
    std::uint32_t phase{},index{},status{},cleanup{},lcid{};
    std::uint16_t return_type{},retval_type{};
    std::vector<Parameter> parameters;
    GuestCallback call;
    bool operator==(const TypeLibraryInvocation&)const=default;
};
// 記錄（TKIND_RECORD）中需要釋放／複製的資源欄位：kind 1 BSTR、2 介面、3 VARIANT、4 SAFEARRAY；offset 為相對記錄起點的位移。
struct RecordSlot {
    std::uint64_t offset{};
    std::uint8_t kind{};
    bool operator==(const RecordSlot&)const=default;
};
struct RecordLayout {
    std::uint32_t size{};
    std::vector<RecordSlot> slots;
    bool operator==(const RecordLayout&)const=default;
};
struct TypeLibraryBridge {
    struct Compiler {
        std::uint64_t owner{};
        std::uint32_t references{1};
        bool operator==(const Compiler&)const=default;
    };
    // IRecordInfo（GetRecordInfoFromTypeInfo）：持有記錄型別的 ITypeInfo 檢視。
    struct Record {
        std::uint64_t info{};
        std::uint32_t references{1};
        bool operator==(const Record&)const=default;
    };
    // CreateTypeLib／CreateTypeLib2 的編輯狀態（windows_create_type_library.inc）。types 以 HREFTYPE 為鍵，保存不寫入檔案的編輯資訊
    // 與 LayOut 結果；externals 為 AddRefTypeInfo 匯入的外部型別在 LayOut 時需要的資訊。
    struct BuilderType {
        std::uint16_t original_kind{},idl_flags{};
        std::uint32_t alignment{8},levels{};       // SetAlignment 的上限（0 表示 64K）；繼承層數
        bool dispatchable{};
        std::string schema;
        std::map<std::uint32_t,std::string> mops;
        bool operator==(const BuilderType&)const=default;
    };
    struct ExternalType {
        std::uint16_t kind{},alignment{},vtable_size{};
        std::uint32_t size{},levels{};
        bool dispatchable{};
        bool operator==(const ExternalType&)const=default;
    };
    struct Builder {
        std::shared_ptr<typelib::Library> data;
        std::u16string file;
        std::uint64_t view{};                      // 同時建立的 ITypeLib 檢視（持有一個參考）
        std::uint32_t references{1},next_reference{},next_external{0x80000001U};
        bool dirty{};                              // 模型已修改、檢視尚未同步
        std::map<std::uint32_t,BuilderType> types;
        std::map<std::uint32_t,ExternalType> externals;
        bool operator==(const Builder&)const;
    };
    // ICreateTypeInfo／2：builder 為所屬的建立物件（持有一個參考）；view 為對應的 ITypeInfo 檢視（持有一個參考，沒有時為 0）。
    struct BuilderInfo {
        std::uint64_t builder{};
        std::uint32_t reference{},references{1};
        std::uint64_t view{};
        bool operator==(const BuilderInfo&)const=default;
    };
    std::uint64_t library_table{},info_table{},compiler_table{},record_table{},builder_table{},builder_info_table{};
    std::map<std::uint64_t,Builder> builders;
    std::map<std::uint64_t,BuilderInfo> builder_infos;
    std::map<std::uint64_t,Compiler> compilers;
    std::map<std::uint64_t,Record> records;
    std::map<std::uint64_t,TypeLibraryInvocation> invocations;
    std::vector<std::uint64_t> pending_unloads;
    std::map<std::uint64_t,TypeLibraryView> views;
    std::map<std::string,std::uint64_t> loaded_paths;
    std::map<std::uint64_t,TypeLibraryAllocation> allocations;
    bool operator==(const TypeLibraryBridge&)const=default;
};
}
