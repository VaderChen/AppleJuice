#pragma once
#include <array>
#include <string>

namespace x64arm::msvcp_money {
inline constexpr std::array field_methods{"construct_empty_allocator","destroy","resize_char","swap"};
inline constexpr std::array message_methods{"construct_string","construct_text_allocator"};
inline constexpr std::array collate_methods{"construct_span_allocator","construct_fill_allocator","destroy"};
inline std::string string_method(bool shared,bool wide,const char* operation){
    return std::string(shared?"guest_cow_":"guest_")+(wide?"W_":"D_")+operation;
}
}
