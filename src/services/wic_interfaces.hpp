#pragma once
#include "x64arm/memory.hpp"
#include <array>
#include <cstdint>
#include <string_view>
namespace x64arm::wic {
using Guid=std::array<std::uint8_t,16>;
// 由「xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx」產生 Windows GUID 的記憶體排列（前三段小端序）。
consteval Guid guid(std::string_view text){
    const auto hex=[](char c)->unsigned{return c>='0' && c<='9'?unsigned(c-'0'):c>='a' && c<='f'?unsigned(c-'a'+10):unsigned(c-'A'+10);};
    std::array<unsigned,16> raw{};unsigned n=0;
    for(std::size_t i=0;i+1<text.size() && n<16;){if(text[i]=='-'){++i;continue;}raw[n++]=hex(text[i])*16+hex(text[i+1]);i+=2;}
    Guid out{};const unsigned order[16]{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    for(unsigned i=0;i<16;++i)out[i]=static_cast<std::uint8_t>(raw[order[i]]);
    return out;
}
inline constexpr Guid clsid_factory=guid("cacaf262-9370-4615-a13b-9f5539da4c0a");
inline constexpr Guid clsid_factory2=guid("317d06e8-5f24-433d-bdf7-79ce68d8abc2");
inline constexpr Guid container_png=guid("1b7cfaf4-713f-473c-bbcd-6137425faeaf"),container_jpeg=guid("19e4a5aa-5662-4fc5-a0c0-1758028e1057"),
    container_bmp=guid("0af1d87e-fcfe-4188-bdeb-a7906471cbe3"),container_tiff=guid("163bcc30-e2e9-4f0b-961d-a3e9fdb788a3"),
    container_gif=guid("1f8a5601-7d4d-4cbd-9c82-1bc8d4eeb9a5"),container_dds=guid("9967cb95-2e85-4ac8-8ca2-83d7ccd425c9");
enum class ClassKind {Factory,Decoder,Converter};
struct Class {
    Guid id;ClassKind kind;std::u16string_view name;
    Guid container{};std::u16string_view mime{},extensions{};
};
// 同一份類別資料用於 COM 啟用、登錄以及解碼器的容器限制。
inline constexpr Class classes[]{
    {clsid_factory,ClassKind::Factory,u"WIC Imaging Factory"},
    {clsid_factory2,ClassKind::Factory,u"WIC Imaging Factory 2"},
    {guid("1a3f11dc-b514-4b17-8c5f-2154513852f1"),ClassKind::Converter,u"Default Pixel Format Converter"},
    {guid("6b462062-7cbf-400d-9fdb-813dd10f2778"),ClassKind::Decoder,u"BMP Decoder",container_bmp,u"image/bmp",u".bmp,.dib"},
    {guid("389ea17b-5078-4cde-b6ef-25c15175c751"),ClassKind::Decoder,u"PNG Decoder",container_png,u"image/png",u".png"},
    {guid("e018945b-aa86-4008-9bd4-6777a1e40c11"),ClassKind::Decoder,u"PNG Decoder 2",container_png,u"image/png",u".png"},
    {guid("9456a480-e88b-43ea-9e73-0b2d9b71b1ca"),ClassKind::Decoder,u"JPEG Decoder",container_jpeg,u"image/jpeg",u".jpg,.jpeg,.jpe,.jfif"},
    {guid("381dda3c-9ce9-4834-a23e-1f98f8fc52be"),ClassKind::Decoder,u"GIF Decoder",container_gif,u"image/gif",u".gif"},
    {guid("b54e85d9-fe23-499f-8b88-6acea713752b"),ClassKind::Decoder,u"TIFF Decoder",container_tiff,u"image/tiff",u".tif,.tiff"},
    {guid("9053699f-a341-429d-9e90-ee437cf80c73"),ClassKind::Decoder,u"DDS Decoder",container_dds,u"image/vnd.ms-dds",u".dds"}
};
inline const Class* find_class(const Guid& id){
    for(const auto& entry:classes)if(entry.id==id)return &entry;
    return nullptr;
}
inline bool is_class(const GuestMemory& memory,std::uint64_t p){
    if(!p)return false;
    Guid id{};memory.read(GuestAddress{p},id);return find_class(id)!=nullptr;
}
}
