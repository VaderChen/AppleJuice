#pragma once

namespace x64arm::msvcp_streambuf {
// 以 VC10 的槽號描述成員。舊版沒有兩個鎖槽，VC8／9 另在 xsgetn 後插入 _Xsgetn_s。
constexpr unsigned virtual_slot(unsigned version,unsigned slot){
    if(version>=100 || slot<3)return slot;
    return slot-(version>=80 && slot>=9?1U:2U);
}

// fpos 的傳值映像在兩種 ABI 都佔 24 bytes。Win32 的舊 streamoff 與 int 型狀態各有對齊填補。
struct Position {
    long long offset;
    long long file_position;
    unsigned state[2];
};
static_assert(sizeof(Position)==24);
inline constexpr Position invalid_position{-1,0,{0,0}};
}
