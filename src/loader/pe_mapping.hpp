#pragma once
#include "x64arm/pe_loader.hpp"

namespace x64arm::detail {
// 僅用於解析後立即映射。資料借自本次唯讀檔案快照或解析結果，
// 兩者都須存活至映射完成。未初始化的尾端由客體映射補零。
struct PeLoadRange {
    std::uint32_t rva;
    Permissions permissions;
    std::size_t size;
    std::span<const std::uint8_t> initial;
};
using PeLoadLayout=std::vector<PeLoadRange>;
ParsedPeImage prepare_pe_load(PeLoadLayout&,std::span<const std::uint8_t>,
    std::optional<GuestAddress>,bool dll,std::size_t memory_limit,bool resource_only=false,
    const PeImageBaseSelector& select_base={},bool native_subsystem=false);
// 只有已加入引擎映射工作階段的程序可以重用不可變快照。載入器不建立新的命名空間。
void map_pe_module(GuestMemory&,const PeMetadata&,std::span<const PeLoadRange>,const FileMappingState*,RuntimeImage* = nullptr);
// 解析結果中與這段映像內容相同、尚未發布的私人資料。只共用完整宿主頁。
struct PePageMirror {
    std::span<std::byte> bytes{};
    std::size_t offset{};
};
bool initialize_pe_pages(const FileMappingState*,std::span<std::uint8_t> destination,
                         std::span<const std::uint8_t> source,PePageMirror) noexcept;
}
