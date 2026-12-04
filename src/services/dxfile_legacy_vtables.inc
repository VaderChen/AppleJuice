// DXFile.h 的舊版介面使用 DWORD 長度與逐項列舉，和 ID3DXFile 分別提供 ABI。
#define DXFILE_METHODS(prefix) {"internal-d3d9",prefix ".QueryInterface",3},{"internal-d3d9",prefix ".AddRef",1},{"internal-d3d9",prefix ".Release",1}
#define DXFILE_DATA_OBJECT(prefix) DXFILE_METHODS(prefix),{"internal-d3d9",prefix ".GetName",3},{"internal-d3d9",prefix ".GetId",2}
constexpr WindowsServiceDescriptor legacy_x_factory_methods[]{
    DXFILE_METHODS("LegacyXFactory"),{"internal-d3d9","LegacyXFactory.CreateInstance",4},{"internal-d3d9","LegacyXFactory.LockServer",2}
};
constexpr WindowsServiceDescriptor legacy_x_file_methods[]{
    DXFILE_METHODS("LegacyXFile"),{"internal-d3d9","LegacyXFile.CreateEnumObject",4},
    {"internal-d3d9","LegacyXFile.CreateSaveObject",4},{"internal-d3d9","LegacyXFile.RegisterTemplates",3}
};
constexpr WindowsServiceDescriptor legacy_x_enum_methods[]{
    DXFILE_METHODS("LegacyXEnum"),{"internal-d3d9","LegacyXEnum.GetNextDataObject",2},
    {"internal-d3d9","LegacyXEnum.GetDataObjectById",3},{"internal-d3d9","LegacyXEnum.GetDataObjectByName",3}
};
constexpr WindowsServiceDescriptor legacy_x_save_methods[]{
    DXFILE_METHODS("LegacyXSave"),{"internal-d3d9","LegacyXSave.SaveTemplates",3},
    {"internal-d3d9","LegacyXSave.CreateDataObject",7},{"internal-d3d9","LegacyXSave.SaveData",2}
};
constexpr WindowsServiceDescriptor legacy_x_data_methods[]{
    DXFILE_DATA_OBJECT("LegacyXData"),{"internal-d3d9","LegacyXData.GetData",4},{"internal-d3d9","LegacyXData.GetType",2},
    {"internal-d3d9","LegacyXData.GetNextObject",2},{"internal-d3d9","LegacyXData.AddDataObject",2},
    {"internal-d3d9","LegacyXData.AddDataReference",3},{"internal-d3d9","LegacyXData.AddBinaryObject",6}
};
constexpr WindowsServiceDescriptor legacy_x_reference_methods[]{
    DXFILE_DATA_OBJECT("LegacyXReference"),{"internal-d3d9","LegacyXReference.Resolve",2}
};
#undef DXFILE_DATA_OBJECT
#undef DXFILE_METHODS

constexpr std::array legacy_x_kinds{Kind::LegacyXFactory,Kind::LegacyXFile,Kind::LegacyXEnum,
                                    Kind::LegacyXSave,Kind::LegacyXData,Kind::LegacyXReference};
constexpr std::array<std::span<const WindowsServiceDescriptor>,legacy_x_kinds.size()> legacy_x_tables{
    legacy_x_factory_methods,legacy_x_file_methods,legacy_x_enum_methods,legacy_x_save_methods,
    legacy_x_data_methods,legacy_x_reference_methods
};
constexpr std::array<std::string_view,legacy_x_kinds.size()> legacy_x_prefixes{
    "LegacyXFactory.","LegacyXFile.","LegacyXEnum.","LegacyXSave.","LegacyXData.","LegacyXReference."
};
constexpr auto legacy_x_index(Kind kind){
    return static_cast<std::size_t>(kind)-static_cast<std::size_t>(Kind::LegacyXFactory);
}
constexpr auto legacy_x_guid(std::uint8_t id){
    return Guid{id,0xab,0x82,0x3d,0xda,0x62,0xcf,0x11,0xab,0x39,0x00,0x20,0xaf,0x71,0xe4,0x33};
}
constexpr Guid legacy_x_class{0x43,0xec,0x16,0x45,0x20,0x8f,0xd0,0x11,0x9b,0x6d,0,0,0xc0,0x78,0x1b,0xc3};
constexpr Guid legacy_x_class_factory{1,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr std::array legacy_x_iids{legacy_x_class_factory,legacy_x_guid(0x40),legacy_x_guid(0x41),
                                  legacy_x_guid(0x42),legacy_x_guid(0x44),legacy_x_guid(0x45)};
