#pragma once
#include <string_view>

namespace x64arm::msvcp_tr2_files {
enum class Operation { GetDirectory, SetDirectory, FileSize, GetTime, SetTime,
                       MakeDirectory, RemoveDirectory, Unlink, Copy, Rename, HardLink, Symlink,
                       Equivalent, Status, Space, OpenDirectory, ReadDirectory, CloseDirectory,
                       HardLinkCount, Resize, ChangeMode, TempDirectory, LinkTarget };
struct Entry {
    Operation operation;
    bool wide;
    unsigned version;  // 0 表示兩版共用。
    std::string_view win32, win64;
    constexpr unsigned arguments() const {
        switch(operation){
        case Operation::OpenDirectory:return 4;
        case Operation::ReadDirectory:return 3;
        case Operation::Copy:return version==140?2:3;
        case Operation::MakeDirectory:return version==140?2:1;
        case Operation::ChangeMode:case Operation::Resize:case Operation::LinkTarget:
        case Operation::Equivalent:case Operation::Status:case Operation::Space:
        case Operation::SetTime:case Operation::Rename:case Operation::HardLink:case Operation::Symlink:return 2;
        default:return 1;
        }
    }
};

constexpr Entry entries[]{
    {Operation::GetDirectory,false,110,"?_Current_get@sys@tr2@std@@YAPADPAD@Z","?_Current_get@sys@tr2@std@@YAPEADPEAD@Z"},
    {Operation::GetDirectory,true,110,"?_Current_get@sys@tr2@std@@YAPA_WPA_W@Z","?_Current_get@sys@tr2@std@@YAPEA_WPEA_W@Z"},
    {Operation::GetDirectory,false,120,"?_Current_get@sys@tr2@std@@YAPADAAY0BAE@D@Z","?_Current_get@sys@tr2@std@@YAPEADAEAY0BAE@D@Z"},
    {Operation::GetDirectory,true,120,"?_Current_get@sys@tr2@std@@YAPA_WAAY0BAE@_W@Z","?_Current_get@sys@tr2@std@@YAPEA_WAEAY0BAE@_W@Z"},
    {Operation::SetDirectory,false,0,"?_Current_set@sys@tr2@std@@YA_NPBD@Z","?_Current_set@sys@tr2@std@@YA_NPEBD@Z"},
    {Operation::SetDirectory,true,0,"?_Current_set@sys@tr2@std@@YA_NPB_W@Z","?_Current_set@sys@tr2@std@@YA_NPEB_W@Z"},
    {Operation::FileSize,false,0,"?_File_size@sys@tr2@std@@YA_KPBD@Z","?_File_size@sys@tr2@std@@YA_KPEBD@Z"},
    {Operation::FileSize,true,0,"?_File_size@sys@tr2@std@@YA_KPB_W@Z","?_File_size@sys@tr2@std@@YA_KPEB_W@Z"},
    {Operation::GetTime,false,0,"?_Last_write_time@sys@tr2@std@@YA_JPBD@Z","?_Last_write_time@sys@tr2@std@@YA_JPEBD@Z"},
    {Operation::GetTime,true,0,"?_Last_write_time@sys@tr2@std@@YA_JPB_W@Z","?_Last_write_time@sys@tr2@std@@YA_JPEB_W@Z"},
    {Operation::SetTime,false,0,"?_Last_write_time@sys@tr2@std@@YAXPBD_J@Z","?_Last_write_time@sys@tr2@std@@YAXPEBD_J@Z"},
    {Operation::SetTime,true,0,"?_Last_write_time@sys@tr2@std@@YAXPB_W_J@Z","?_Last_write_time@sys@tr2@std@@YAXPEB_W_J@Z"},
    {Operation::Copy,false,0,"?_Copy_file@sys@tr2@std@@YAHPBD0_N@Z","?_Copy_file@sys@tr2@std@@YAHPEBD0_N@Z"},
    {Operation::Copy,true,0,"?_Copy_file@sys@tr2@std@@YAHPB_W0_N@Z","?_Copy_file@sys@tr2@std@@YAHPEB_W0_N@Z"},
    {Operation::HardLink,false,0,"?_Link@sys@tr2@std@@YAHPBD0@Z","?_Link@sys@tr2@std@@YAHPEBD0@Z"},
    {Operation::HardLink,true,0,"?_Link@sys@tr2@std@@YAHPB_W0@Z","?_Link@sys@tr2@std@@YAHPEB_W0@Z"},
    {Operation::MakeDirectory,false,0,"?_Make_dir@sys@tr2@std@@YAHPBD@Z","?_Make_dir@sys@tr2@std@@YAHPEBD@Z"},
    {Operation::MakeDirectory,true,0,"?_Make_dir@sys@tr2@std@@YAHPB_W@Z","?_Make_dir@sys@tr2@std@@YAHPEB_W@Z"},
    {Operation::RemoveDirectory,false,0,"?_Remove_dir@sys@tr2@std@@YA_NPBD@Z","?_Remove_dir@sys@tr2@std@@YA_NPEBD@Z"},
    {Operation::RemoveDirectory,true,0,"?_Remove_dir@sys@tr2@std@@YA_NPB_W@Z","?_Remove_dir@sys@tr2@std@@YA_NPEB_W@Z"},
    {Operation::Rename,false,0,"?_Rename@sys@tr2@std@@YAHPBD0@Z","?_Rename@sys@tr2@std@@YAHPEBD0@Z"},
    {Operation::Rename,true,0,"?_Rename@sys@tr2@std@@YAHPB_W0@Z","?_Rename@sys@tr2@std@@YAHPEB_W0@Z"},
    {Operation::Symlink,false,0,"?_Symlink@sys@tr2@std@@YAHPBD0@Z","?_Symlink@sys@tr2@std@@YAHPEBD0@Z"},
    {Operation::Symlink,true,0,"?_Symlink@sys@tr2@std@@YAHPB_W0@Z","?_Symlink@sys@tr2@std@@YAHPEB_W0@Z"},
    {Operation::Unlink,false,0,"?_Unlink@sys@tr2@std@@YAHPBD@Z","?_Unlink@sys@tr2@std@@YAHPEBD@Z"},
    {Operation::Unlink,true,0,"?_Unlink@sys@tr2@std@@YAHPB_W@Z","?_Unlink@sys@tr2@std@@YAHPEB_W@Z"},
    {Operation::CloseDirectory,false,0,"?_Close_dir@sys@tr2@std@@YAXPAX@Z","?_Close_dir@sys@tr2@std@@YAXPEAX@Z"},
    {Operation::Equivalent,false,0,"?_Equivalent@sys@tr2@std@@YAHPBD0@Z","?_Equivalent@sys@tr2@std@@YAHPEBD0@Z"},
    {Operation::Equivalent,true,0,"?_Equivalent@sys@tr2@std@@YAHPB_W0@Z","?_Equivalent@sys@tr2@std@@YAHPEB_W0@Z"},
    {Operation::Status,false,0,"?_Lstat@sys@tr2@std@@YA?AW4file_type@123@PBDAAH@Z","?_Lstat@sys@tr2@std@@YA?AW4file_type@123@PEBDAEAH@Z"},
    {Operation::Status,true,0,"?_Lstat@sys@tr2@std@@YA?AW4file_type@123@PB_WAAH@Z","?_Lstat@sys@tr2@std@@YA?AW4file_type@123@PEB_WAEAH@Z"},
    {Operation::OpenDirectory,false,110,"?_Open_dir@sys@tr2@std@@YAPAXPADPBDAAHAAW4file_type@123@@Z","?_Open_dir@sys@tr2@std@@YAPEAXAEAY0BAE@DPEBDAEAHAEAW4file_type@123@@Z"},
    {Operation::OpenDirectory,true,110,"?_Open_dir@sys@tr2@std@@YAPAXPA_WPB_WAAHAAW4file_type@123@@Z","?_Open_dir@sys@tr2@std@@YAPEAXPEA_WPEB_WAEAHAEAW4file_type@123@@Z"},
    {Operation::ReadDirectory,false,110,"?_Read_dir@sys@tr2@std@@YAPADPADPAXAAW4file_type@123@@Z","?_Read_dir@sys@tr2@std@@YAPEADPEADPEAXAEAW4file_type@123@@Z"},
    {Operation::ReadDirectory,true,110,"?_Read_dir@sys@tr2@std@@YAPA_WPA_WPAXAAW4file_type@123@@Z","?_Read_dir@sys@tr2@std@@YAPEA_WPEA_WPEAXAEAW4file_type@123@@Z"},
    {Operation::Status,false,0,"?_Stat@sys@tr2@std@@YA?AW4file_type@123@PBDAAH@Z","?_Stat@sys@tr2@std@@YA?AW4file_type@123@PEBDAEAH@Z"},
    {Operation::Status,true,0,"?_Stat@sys@tr2@std@@YA?AW4file_type@123@PB_WAAH@Z","?_Stat@sys@tr2@std@@YA?AW4file_type@123@PEB_WAEAH@Z"},
    {Operation::Space,false,0,"?_Statvfs@sys@tr2@std@@YA?AUspace_info@123@PBD@Z","?_Statvfs@sys@tr2@std@@YA?AUspace_info@123@PEBD@Z"},
    {Operation::Space,true,0,"?_Statvfs@sys@tr2@std@@YA?AUspace_info@123@PB_W@Z","?_Statvfs@sys@tr2@std@@YA?AUspace_info@123@PEB_W@Z"},
    {Operation::OpenDirectory,false,120,"?_Open_dir@sys@tr2@std@@YAPAXAAY0BAE@DPBDAAHAAW4file_type@123@@Z","?_Open_dir@sys@tr2@std@@YAPEAXAEAY0BAE@DPEBDAEAHAEAW4file_type@123@@Z"},
    {Operation::OpenDirectory,true,120,"?_Open_dir@sys@tr2@std@@YAPAXAAY0BAE@_WPB_WAAHAAW4file_type@123@@Z","?_Open_dir@sys@tr2@std@@YAPEAXAEAY0BAE@_WPEB_WAEAHAEAW4file_type@123@@Z"},
    {Operation::ReadDirectory,false,120,"?_Read_dir@sys@tr2@std@@YAPADAAY0BAE@DPAXAAW4file_type@123@@Z","?_Read_dir@sys@tr2@std@@YAPEADAEAY0BAE@DPEAXAEAW4file_type@123@@Z"},
    {Operation::ReadDirectory,true,120,"?_Read_dir@sys@tr2@std@@YAPA_WAAY0BAE@_WPAXAAW4file_type@123@@Z","?_Read_dir@sys@tr2@std@@YAPEA_WAEAY0BAE@_WPEAXAEAW4file_type@123@@Z"},
};
// VC14 匯出 C 名稱，兩種架構共用名稱；回傳格式與 VC11／VC12 分開處理。
constexpr Entry vc14(Operation op,std::string_view name){return {op,true,140,name,name};}
constexpr Entry vc14_entries[]{
    vc14(Operation::GetDirectory,"_Current_get"),vc14(Operation::SetDirectory,"_Current_set"),
    vc14(Operation::TempDirectory,"_Temp_get"),vc14(Operation::MakeDirectory,"_Make_dir"),
    vc14(Operation::RemoveDirectory,"_Remove_dir"),vc14(Operation::OpenDirectory,"_Open_dir"),
    vc14(Operation::ReadDirectory,"_Read_dir"),vc14(Operation::CloseDirectory,"_Close_dir"),
    vc14(Operation::FileSize,"_File_size"),vc14(Operation::Resize,"_Resize"),
    vc14(Operation::GetTime,"_Last_write_time"),vc14(Operation::SetTime,"_Set_last_write_time"),
    vc14(Operation::Copy,"_Copy_file"),vc14(Operation::Rename,"_Rename"),vc14(Operation::Unlink,"_Unlink"),
    vc14(Operation::HardLink,"_Link"),vc14(Operation::HardLinkCount,"_Hard_links"),
    vc14(Operation::Symlink,"_Symlink"),vc14(Operation::LinkTarget,"_Symlink_get"),
    vc14(Operation::Status,"_Stat"),vc14(Operation::Status,"_Lstat"),vc14(Operation::ChangeMode,"_Chmod"),
    vc14(Operation::Equivalent,"_Equivalent"),vc14(Operation::Space,"_Statvfs"),
};
constexpr std::string_view modules[]{"msvcp110.dll","msvcp120.dll","msvcp120_app.dll"};
constexpr unsigned version(std::string_view module){
    if(module==modules[0])return 110;
    if(module==modules[1] || module==modules[2])return 120;
    return 0;
}
constexpr const Entry* binding(std::string_view module,std::string_view symbol,bool x86){
    if(!symbol.starts_with("?_") || symbol.find("@sys@tr2@std@@")==symbol.npos)return nullptr;
    const auto ver=version(module);
    if(ver)for(const auto& entry:entries)
        if((entry.version==0 || entry.version==ver) && symbol==(x86?entry.win32:entry.win64))return &entry;
    return nullptr;
}
constexpr const Entry* file_binding(std::string_view module,std::string_view symbol,bool x86){
    if(symbol.starts_with('_') && (module=="msvcp140.dll" || module=="msvcp_win.dll")){
        for(const auto& entry:vc14_entries)if(symbol==entry.win32)return &entry;
        return nullptr;
    }
    return binding(module,symbol,x86);
}
}
