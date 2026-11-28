#pragma once
#include "x64arm/windows_abi.hpp"
#include "x64arm/windows_gui.hpp"
#include <optional>

namespace x64arm {
GuiBitmap decode_bitmap_file(std::span<const std::uint8_t> bytes);
struct IconChoice {std::size_t offset{};std::uint32_t width{},height{},depth{},id{};};
IconChoice choose_icon(std::span<const std::uint8_t>,bool cursor,bool file,
                       std::uint32_t width,std::uint32_t height,bool monochrome=false,bool prefer_larger=false);
IconChoice choose_icon_depth(std::span<const std::uint8_t>,bool cursor,bool file,
                             std::uint32_t width,std::uint32_t height,std::uint32_t depth,bool prefer_larger=false);
GuiIcon decode_icon_entry(std::span<const std::uint8_t>,const IconChoice&,bool cursor,
                         std::uint32_t width,std::uint32_t height,std::uint32_t flags);
GuiIcon decode_icon_resource(std::span<const std::uint8_t>,bool icon=true,
                             std::uint32_t width=0,std::uint32_t height=0,std::uint32_t flags=0);
GuiIcon decode_icon_file(std::span<const std::uint8_t>,bool cursor,
                        std::uint32_t width=0,std::uint32_t height=0,std::uint32_t flags=0,bool prefer_larger=false);
std::uint32_t icon_animation_step(const GuiIcon&,std::uint64_t elapsed_ticks);
void finish_icon(GuiIcon&);
void resize_icon(GuiIcon&,std::uint32_t,std::uint32_t,bool monochrome=false);
std::optional<GuiIcon> native_png_icon(std::span<const std::uint8_t>);
std::optional<GuiIcon> native_stock_icon(std::uint32_t,std::uint32_t);
std::optional<GuiIcon> native_system_cursor(std::uint32_t);
// OCR_*／IDC_* 系統游標識別（ARROW、IBEAM、WAIT、CROSS、UPARROW、SIZE、ICON、SIZENWSE、SIZENESW、SIZEWE、SIZENS、SIZEALL、NO、HAND、
// APPSTARTING、HELP、PIN、PERSON）；LoadCursor(NULL)、SetCursor 與 SetSystemCursor 共用。
inline constexpr bool gui_system_cursor_id(std::uint64_t id){
    switch(id){case 32512:case 32513:case 32514:case 32515:case 32516:case 32640:case 32641:case 32642:case 32643:case 32644:case 32645:
    case 32646:case 32648:case 32649:case 32650:case 32651:case 32671:case 32672:return true;default:return false;}
}
std::span<const std::uint32_t> stock_icon_ids();
std::optional<GuiIcon> resolve_system_cursor(const GuiState&,std::uint64_t handle);
bool stock_icon_valid(std::uint32_t);
inline constexpr std::u16string_view stock_icon_path=u"C:\\Windows\\System32\\MacWinStockIcons.dll";
bool is_stock_icon_path(std::u16string_view);

// ICO/CUR、PE、NE、BMP、ANI 共用的唯讀來源；不載入或執行來源程式。
class IconSource {
    struct Resource {std::uint32_t id{},offset{},size{};};
    std::span<const std::uint8_t> bytes_;
    std::vector<Resource> groups_,icons_;
    std::uint32_t resource_rva_{},resource_size_{};
    std::size_t sections_{};
    unsigned section_count_{};
    bool file_{},cursor_{},ne_{},bitmap_{};
    std::uint32_t get(std::size_t,unsigned) const;
    std::span<const std::uint8_t> slice(std::size_t,std::size_t) const;
    std::size_t offset(std::uint32_t,std::size_t) const;
    std::size_t directory(std::uint32_t,std::size_t) const;
    std::vector<Resource> entries(std::uint32_t) const;
    std::span<const std::uint8_t> data(const Resource&,unsigned depth=0) const;
public:
    explicit IconSource(std::span<const std::uint8_t>);
    std::size_t count() const {return groups_.size();}
    std::size_t index(std::int32_t) const;
    GuiIcon extract(std::size_t,std::uint32_t width,std::uint32_t height=0,
                    std::uint32_t flags=0,std::uint32_t* id=nullptr) const;
};
std::span<const WindowsServiceDescriptor> icon_service_descriptors();
}
