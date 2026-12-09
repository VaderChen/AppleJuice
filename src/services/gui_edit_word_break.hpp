#pragma once
#include "x64arm/windows_gui.hpp"

namespace x64arm {
inline constexpr std::uint32_t edit_set_word_break_proc=0x00d0,edit_get_word_break_proc=0x00d1;
inline constexpr std::uint32_t word_break_left=0,word_break_right=1,word_break_is_delimiter=2;
// Atom 0 保留給控制項內部狀態，客體 SetProp 無法建立此鍵。
inline constexpr std::pair<std::uint64_t,std::uint16_t> edit_word_break_property{0,0};
inline constexpr std::string_view edit_word_break_family="internal-comctl-edit";
inline constexpr std::string_view edit_path_word_break_symbol="PathWordBreakProc";

inline std::uint64_t edit_word_break_procedure(const GuiWindow& window){
    const auto found=window.properties.find(edit_word_break_property);
    return found==window.properties.end()?0:found->second.value;
}
inline bool edit_word_arrow(const GuiMessage& message){
    return message.message==0x100 && (message.wparam==0x25 || message.wparam==0x27);
}
inline bool edit_path_delimiter(char16_t code){
    return std::u16string_view(u"/\\. ").find(code)!=std::u16string_view::npos;
}
template<class CharacterAt>
std::int32_t edit_path_word_break(std::int32_t index,std::int32_t length,std::uint32_t action,CharacterAt character_at){
    if(action==word_break_is_delimiter)return index>=0 && index<length && edit_path_delimiter(character_at(index));
    if(length<=0 || (action!=word_break_left && action!=word_break_right))return 0;
    const bool left=action==word_break_left;
    const auto step=left?-1:1;
    for(auto at=std::clamp(index,0,length);at>=0 && at<length;at+=step){
        if(edit_path_delimiter(character_at(at)))return at;
    }
    return left?0:length;
}
}
