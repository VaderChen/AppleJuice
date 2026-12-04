#pragma once
#include "x64arm/windows_guid.hpp"
#include <charconv>
#include <compare>
#include <map>
#include <variant>

namespace x64arm::oleacc {
constexpr WindowsGuid make_guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> tail){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
        static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),
        tail[0],tail[1],tail[2],tail[3],tail[4],tail[5],tail[6],tail[7]};
}
inline constexpr auto property_iid=make_guid(0x6e26e776,0x04f0,0x495d,{0x80,0xe4,0x33,0x30,0x35,0x2e,0x31,0x69});
inline constexpr auto identity_iid=make_guid(0x7852b78d,0x1cfd,0x41c1,{0xa6,0x15,0x9c,0x0c,0x85,0x96,0x0b,0x5f});
inline constexpr auto factory_iid=ole_standard_guid(1);
inline constexpr auto value_map=make_guid(0xda1c3d79,0xfc5c,0x420e,{0xb3,0x99,0x9d,0x15,0x33,0x54,0x9e,0x75});

struct Property {WindowsGuid id;std::string_view getter;std::uint16_t type;bool direct;};
inline constexpr Property properties[]{
    {make_guid(0x608d3df8,0x8128,0x4aa7,{0xa4,0x28,0xf5,0x5e,0x49,0x26,0x72,0x91}),"get_accName",8,true},
    {make_guid(0x123fe443,0x211a,0x4615,{0x95,0x27,0xc4,0x5a,0x7e,0x93,0x71,0x7a}),"get_accValue",8,false},
    {make_guid(0x4d48dfe4,0xbd3f,0x491f,{0xa6,0x48,0x49,0x2d,0x6f,0x20,0xc5,0x88}),"get_accDescription",8,true},
    {make_guid(0xcb905ff2,0x7bd1,0x4c05,{0xb3,0xc8,0xe6,0xc2,0x41,0x36,0x4d,0x70}),"get_accRole",3,true},
    {make_guid(0xa8d4d5b0,0x0a21,0x42d0,{0xa5,0xc0,0x51,0x4e,0x98,0x4f,0x45,0x7b}),"get_accState",3,true},
    {make_guid(0xc831e11f,0x44db,0x4a99,{0x97,0x68,0xcb,0x8f,0x97,0x8b,0x72,0x31}),"get_accHelp",8,true},
    {make_guid(0x7d9bceee,0x7d1e,0x4979,{0x93,0x82,0x51,0x80,0xf4,0x17,0x2c,0x34}),"get_accKeyboardShortcut",8,true},
    {make_guid(0x180c072b,0xc27f,0x43c7,{0x99,0x22,0xf6,0x35,0x62,0xa4,0x63,0x2b}),"get_accDefaultAction",8,true},
    {value_map,"",8,true},
};

struct Element {
    std::uint64_t handle{};
    std::uint32_t object{},child{};
    bool menu{};
    auto operator<=>(const Element&) const = default;
};
// 身分字串是 SDK 定義的不透明資料，帶上客體程序及型別以免 HWND／HMENU 混用。
using Identity=std::array<std::uint32_t,7>;
inline constexpr std::uint32_t identity_tag=0x4141534dU;
inline Identity encode_identity(const Element& element,std::uint32_t process){
    return {identity_tag,process,element.menu?1U:0U,static_cast<std::uint32_t>(element.handle),
        static_cast<std::uint32_t>(element.handle>>32),element.object,element.child};
}
struct Server {std::uint64_t pointer{};bool container{};};
using Value=std::variant<std::u16string,std::uint32_t>;
using Annotation=std::variant<Value,Server>;
using Key=std::pair<Element,WindowsGuid>;

inline std::optional<std::int32_t> map_number(std::u16string_view input){
    if(input.empty() || input.size()>12)return {};
    const bool negative=input.front()==u'-';
    if(negative)input.remove_prefix(1);
    const bool hex=input.starts_with(u"0x") || input.starts_with(u"0X");
    if(hex)input.remove_prefix(2);
    char text[12];
    for(std::size_t i=0;i<input.size();++i){if(input[i]>0x7f)return {};text[i]=static_cast<char>(input[i]);}
    std::uint32_t value=0;
    const auto end=text+input.size();
    const auto parsed=std::from_chars(text,end,value,hex?16:10);
    if(parsed.ec!=std::errc{} || parsed.ptr!=end || value>static_cast<std::uint64_t>(INT32_MAX)+(negative?1U:0U))return {};
    return static_cast<std::int32_t>(negative?-static_cast<std::int64_t>(value):value);
}
inline std::optional<std::map<std::int32_t,std::u16string>> parse_value_map(std::u16string_view input){
    if(input.size()<3 || input[0]!=u'A' || input[1]<=u' ' || input[2]!=u'0')return {};
    const auto separator=input[1];
    input.remove_prefix(3);
    std::map<std::int32_t,std::u16string> values;
    if(input.empty())return values;
    if(input.front()!=separator)return {};
    input.remove_prefix(1);
    while(!input.empty()){
        const auto key_end=input.find(separator);
        if(key_end==input.npos)return {};
        const auto key=map_number(input.substr(0,key_end));
        input.remove_prefix(key_end+1);
        const auto value_end=input.find(separator);
        if(!key || value_end==input.npos)return {};
        values.insert_or_assign(*key,std::u16string(input.substr(0,value_end)));
        input.remove_prefix(value_end+1);
    }
    return values;
}
}
