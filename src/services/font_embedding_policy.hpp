#pragma once
#include <cstdint>

namespace x64arm::font_embedding {
inline constexpr auto registry_path=u"SOFTWARE\\Microsoft\\Shared Tools\\t2embed";

// TTGetEmbeddingType 傳回 OS/2.fsType 授予的最寬權限。高位元的子集與點陣限制屬於實際嵌入作業。
constexpr std::uint32_t privilege(std::uint16_t fs_type){
    if(fs_type&8)return 2; // EMBED_EDITABLE
    if(fs_type&4)return 1; // EMBED_PREVIEWPRINT
    if(fs_type&2)return 4; // EMBED_NOEMBEDDING
    return 3;              // EMBED_INSTALLABLE
}
}
