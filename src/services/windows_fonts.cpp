#include "ansi_codepage.hpp"
#include "font_embedding_policy.hpp"
#include "scalable_font_resource.hpp"
#include "service_callback_task.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_fonts.hpp"
#include "x64arm/windows_transform.hpp"
#include "x64arm/native_font_data.hpp"
#include "x64arm/unicode.hpp"
#include "windows_locale_data.hpp"
#include <algorithm>
#include <bit>
#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include <cmath>
#include <cstring>
#include <numeric>
#include <numbers>
#include <unicode/ubidi.h>
#include <unicode/ubrk.h>
#include <unicode/uchar.h>
#include <unicode/utf8.h>
#include <unicode/utf16.h>

namespace x64arm {
std::uint32_t gdi_charset_code_page(std::uint8_t charset){
    // 字元集→ANSI 碼頁（Windows 字元集對照）；DEFAULT／OEM 沿用程序的 ACP／OEMCP。
    switch(charset){
    // ANSI_CHARSET：程序 ACP 為東亞雙位元組碼頁時依系統的字型關聯（Associated CharSet ANSI(00)）改用該碼頁，
    // 未指定字元集的字型才能畫出 Big5／Shift-JIS／GBK／韓文字串；其餘地區維持 1252。
    case 0:{const auto page=process_ansi_codepage();return page==932 || page==936 || page==949 || page==950?page:1252U;}
    case 2:return 0;case 77:return 10000;case 128:return 932;case 129:return 949;case 130:return 1361;case 134:return 936;case 136:return 950;
    case 161:return 1253;case 162:return 1254;case 163:return 1258;case 177:return 1255;case 178:return 1256;case 186:return 1257;case 204:return 1251;case 222:return 874;case 238:return 1250;
    default:return process_ansi_codepage();
    }
}
static std::u16string decode_gdi_text(std::string_view bytes,std::uint32_t page,std::vector<std::uint8_t>* sizes){
    std::u16string text;if(sizes)sizes->clear();
    if(page==65001){
        for(int at=0;at<static_cast<int>(bytes.size());){
            const auto begin=at;UChar32 cp;U8_NEXT_OR_FFFD(bytes.data(),at,static_cast<int>(bytes.size()),cp);
            if(cp>0xffff){text.push_back(U16_LEAD(cp));text.push_back(U16_TRAIL(cp));if(sizes){sizes->push_back(static_cast<std::uint8_t>(at-begin));sizes->push_back(0);}}
            else {text.push_back(static_cast<char16_t>(cp));if(sizes)sizes->push_back(static_cast<std::uint8_t>(at-begin));}
        }
        return text;
    }
    if(page==0){for(const auto c:bytes){text.push_back(static_cast<unsigned char>(c));if(sizes)sizes->push_back(1);}return text;}
    const auto info=windows_nls_codepage(page);
    for(std::size_t at=0;at<bytes.size();){
        const auto lead=static_cast<unsigned char>(bytes[at]);
        const std::size_t width=info && info->maximum_character_bytes>1 && info->lead[lead] && at+1<bytes.size()?2U:1U;
        auto decoded=windows_nls_decode(bytes.substr(at,width),page,false).value_or(std::u16string(1,u'\ufffd'));
        if(decoded.empty())decoded.push_back(u'\ufffd');
        for(std::size_t i=0;i<decoded.size();++i){text.push_back(decoded[i]);if(sizes)sizes->push_back(i?0:static_cast<std::uint8_t>(width));}
        at+=width;
    }
    return text;
}
std::u16string gdi_decode_ansi_text(std::string_view bytes,std::uint8_t charset,std::vector<std::uint8_t>* sizes){
    return decode_gdi_text(bytes,process_ansi_is_utf8()?65001U:gdi_charset_code_page(charset),sizes);
}
// A 版單一字元碼（DBCS 雙位元組碼的高位元組為前導位元組）依字型字元集轉成 Unicode 碼位。
static std::uint32_t decode_gdi_character(std::uint32_t code,std::uint8_t charset,bool use_font_page){
    std::string bytes;if(code>255)bytes.push_back(static_cast<char>(code>>8));bytes.push_back(static_cast<char>(code&255));
    const auto text=use_font_page?decode_gdi_text(bytes,gdi_charset_code_page(charset),nullptr):gdi_decode_ansi_text(bytes,charset);
    if(text.empty())return 0xfffd;
    if(text.size()>1 && U16_IS_LEAD(text[0]) && U16_IS_TRAIL(text[1]))return static_cast<std::uint32_t>(U16_GET_SUPPLEMENTARY(text[0],text[1]));
    return text[0];
}
std::uint32_t gdi_narrow_character(std::uint32_t code,std::uint8_t charset){
    return decode_gdi_character(code,charset,false);
}
bool windows_ui_font_alias(std::u16string_view family){
    constexpr std::u16string_view aliases[]{u"",u"System",u"Segoe UI",u"MS Shell Dlg",u"MS Shell Dlg 2",u"MS Sans Serif",u"Microsoft Sans Serif",u"Tahoma"};
    const auto lower=[](char16_t value){return value>=u'A' && value<=u'Z'?static_cast<char16_t>(value+32):value;};
    return std::any_of(std::begin(aliases),std::end(aliases),[&](auto alias){return alias.size()==family.size() && std::equal(alias.begin(),alias.end(),family.begin(),[&](auto a,auto b){return lower(a)==lower(b);});});
}
namespace {
// 原生入口的 cwc 以 WCHAR 計算，包含單一檔名的終止字元。
std::u16string font_resource_path(const GuestMemory& memory,std::uint64_t address,std::uint32_t count){
    if(!count || count>32768)throw std::invalid_argument("字型檔名長度無效");
    auto path=read_utf16_counted(memory,GuestAddress{address},count);
    if(path.empty() || path.find(u'\0')!=path.size()-1)throw std::invalid_argument("字型檔名未正確終止");
    path.pop_back();
    if(path.starts_with(u"\\??\\"))path[1]=u'\\'; // 交由共用 Windows 檔案系統處理磁碟與 UNC。
    return path;
}
struct Charset {std::uint8_t value;unsigned bit;std::u16string_view name;};
constexpr Charset charsets[]{{0,0,u"Western"},{238,1,u"Central European"},{204,2,u"Cyrillic"},{161,3,u"Greek"},{162,4,u"Turkish"},{177,5,u"Hebrew"},{178,6,u"Arabic"},{186,7,u"Baltic"},{163,8,u"Vietnamese"},{222,16,u"Thai"},{128,17,u"Japanese"},{134,18,u"Chinese GB2312"},{129,19,u"Korean"},{136,20,u"Chinese Big5"},{130,21,u"Korean Johab"},{77,29,u"Macintosh"},{255,30,u"OEM"},{2,31,u"Symbol"}};
bool valid_charset(std::uint8_t value){return value==1 || std::any_of(std::begin(charsets),std::end(charsets),[&](const auto& entry){return entry.value==value;});}
const std::u16string& outline_face_name(const GuiFont& model,const NativeFontFace& face){
    return model.face.empty()?face.family:model.face;
}
template<class Integer> void number(std::vector<std::uint8_t>& bytes,std::size_t offset,Integer value,unsigned size=4){const auto raw=static_cast<std::uint64_t>(value);for(unsigned i=0;i<size;++i)bytes.at(offset+i)=static_cast<std::uint8_t>(raw>>(i*8));}
void string(std::vector<std::uint8_t>& bytes,std::size_t offset,std::size_t capacity,std::u16string_view text,bool wide){
    if(wide){auto count=std::min(text.size(),capacity-1);if(count && text[count-1]>=0xd800 && text[count-1]<=0xdbff)--count;for(std::size_t i=0;i<count;++i)number(bytes,offset+i*2,text[i],2);}
    else {const auto value=utf16_to_ansi(text);auto count=ansi_prefix_length(value,capacity-1);std::copy_n(value.begin(),count,bytes.begin()+static_cast<std::ptrdiff_t>(offset));}
}
FontEnumerationRecord record(const NativeFontFace& face,bool wide,std::uint8_t charset,std::u16string_view script){
    FontEnumerationRecord out;out.logical.resize(wide?348:188);out.metrics.resize(wide?100:96);out.type=face.type;
    const auto scaled=[&](std::int32_t value){return static_cast<std::int32_t>((static_cast<std::int64_t>(value)*16+face.em/2)/face.em);};
    const auto ascent=scaled(face.ascent),descent=scaled(face.descent),height=ascent+descent,average=scaled(face.average_width);
    number(out.logical,0,static_cast<std::uint32_t>(height));number(out.logical,4,static_cast<std::uint32_t>(average));number(out.logical,16,static_cast<std::uint32_t>(face.weight));
    out.logical[20]=face.italic;out.logical[23]=charset;out.logical[24]=3;out.logical[25]=2;out.logical[27]=static_cast<std::uint8_t>(face.family_class|(face.fixed_pitch?1:2));
    const auto log_size=wide?92U:60U,unit=wide?2U:1U;string(out.logical,28,32,face.family,wide);string(out.logical,log_size,64,face.full_name,wide);string(out.logical,log_size+64*unit,32,face.style,wide);string(out.logical,log_size+96*unit,32,script,wide);
    const std::array<std::int32_t,11> metrics{height,ascent,descent,std::max(0,height-16),scaled(face.line_gap),average,scaled(face.maximum_width),face.weight,0,96,96};
    for(unsigned i=0;i<metrics.size();++i)number(out.metrics,i*4,static_cast<std::uint32_t>(metrics[i]));
    const std::array characters{face.first_character,face.last_character,face.default_character,face.break_character};
    for(unsigned i=0;i<4;++i)number(out.metrics,44+i*unit,wide?characters[i]:std::min<std::uint16_t>(characters[i],255),unit);
    const auto bytes=44+4*unit;out.metrics[bytes]=face.italic;out.metrics[bytes+3]=static_cast<std::uint8_t>(face.family_class|6U|(face.fixed_pitch?0U:1U));out.metrics[bytes+4]=charset;
    const auto extended=wide?60U:56U;number(out.metrics,extended,face.flags);number(out.metrics,extended+4,static_cast<std::uint32_t>(face.em));number(out.metrics,extended+8,static_cast<std::uint32_t>(face.ascent+face.descent));number(out.metrics,extended+12,static_cast<std::uint32_t>(face.average_width));
    for(unsigned i=0;i<6;++i)number(out.metrics,extended+16+i*4,face.signature[i]);
    return out;
}
std::vector<FontEnumerationRecord> enumerate_font_records(std::vector<NativeFontFace> faces,bool wide,std::uint8_t charset,bool all_styles,bool all_charsets){
    std::sort(faces.begin(),faces.end(),[](const auto& a,const auto& b){return std::tuple{a.family,std::abs(a.weight-400)+(a.italic?1000:0),a.style,a.full_name}<std::tuple{b.family,std::abs(b.weight-400)+(b.italic?1000:0),b.style,b.full_name};});
    std::vector<FontEnumerationRecord> result;std::set<std::u16string> families;
    for(const auto& face:faces){
        if(face.em<=0 || face.family.empty() || face.family.size()>=32 || (!all_styles && families.contains(face.family)))continue;
        bool added=false;
        for(const auto& entry:charsets){
            if((charset!=1 && charset!=entry.value) || !(face.signature[4]&(UINT32_C(1)<<entry.bit)))continue;
            result.push_back(record(face,wide,entry.value,entry.name));
            added=true;
            if(!all_charsets)break;
        }
        if(!added && charset==1 && !face.signature[4]){result.push_back(record(face,wide,1,u""));added=true;}
        if(added)families.insert(face.family);
    }
    return result;
}
}
std::vector<FontEnumerationRecord> font_enumeration_records(std::vector<NativeFontFace> faces,bool wide,std::uint8_t charset,bool all_styles){
    return enumerate_font_records(std::move(faces),wide,charset,all_styles,all_styles);
}
std::span<const WindowsServiceDescriptor> font_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"t2embed.dll","TTGetEmbeddingType",2},{"t2embed.dll","_TTGetEmbeddingType@8",2},
        {"t2embed.dll","TTIsEmbeddingEnabled",2},{"t2embed.dll","_TTIsEmbeddingEnabled@8",2},
        {"t2embed.dll","TTIsEmbeddingEnabledForFacename",2},{"t2embed.dll","_TTIsEmbeddingEnabledForFacename@8",2},
        {"t2embed.dll","TTEnableEmbeddingForFacename",2,0,0,2},{"t2embed.dll","_TTEnableEmbeddingForFacename@8",2,0,0,2},
        {"t2embed.dll","TTEmbedFont",11,0,0,0x306},{"t2embed.dll","_TTEmbedFont@44",11,0,0,0x306},{"t2embed.dll","TTEmbedFontEx",11,0,0,0x306},
        {"t2embed.dll","TTEmbedFontFromFileA",13,0,0,0xc1c},{"t2embed.dll","_TTEmbedFontFromFileA@52",13,0,0,0xc1c},
        {"t2embed.dll","TTLoadEmbeddedFont",10,0,0,0xa},{"t2embed.dll","_TTLoadEmbeddedFont@40",10,0,0,0xa},
        {"t2embed.dll","TTGetEmbeddedFontInfo",7,0,0,0x5},{"t2embed.dll","_TTGetEmbeddedFontInfo@28",7,0,0,0x5},
        {"t2embed.dll","TTDeleteEmbeddedFont",3,0,0,0x2},{"t2embed.dll","_TTDeleteEmbeddedFont@12",3,0,0,0x2},{"t2embed.dll","TTGetNewFontName",5,0,0,0x14},
        {"t2embed.dll","TTCharToUnicode",6,0,0,0x34},{"t2embed.dll","_TTCharToUnicode@24",6,0,0,0x34},
        {"t2embed.dll","TTRunValidationTests",2},{"t2embed.dll","_TTRunValidationTests@8",2},{"t2embed.dll","TTRunValidationTestsEx",2},
        {"gdi32.dll","GetETM",2},{"win32u.dll","NtGdiGetETM",2},
        {"win32u.dll","NtGdiGetTextMetricsW",3,0,0,4},{"win32u.dll","NtGdiGetTextFaceW",4,0,0,0xa},
        {"win32u.dll","NtGdiGetOutlineTextMetricsInternalW",4,0,0,2},{"win32u.dll","NtGdiGetCharacterPlacementW",6,0,0,0x2c},
        {"win32u.dll","NtGdiAddFontResourceW",6,0,0,0x1e},{"win32u.dll","NtGdiRemoveFontResourceW",6,0,0,0x1e},
        {"win32u.dll","NtGdiAddFontMemResourceEx",5,0,0,0xa},{"win32u.dll","NtGdiRemoveFontMemResourceEx",1},
        {"win32u.dll","NtGdiHfontCreate",5,0,0,0xe},
        {"win32u.dll","NtGdiGetFontData",5,0,0,0x16},{"win32u.dll","NtGdiGetRealizationInfo",2},
        {"win32u.dll","NtGdiGetFontFileData",5},{"win32u.dll","NtGdiGetFontFileInfo",5,0,0,3},
        {"win32u.dll","NtGdiGetFontResourceInfoInternalW",7,0,0,0x4e},
        {"win32u.dll","NtGdiGetGlyphIndicesW",5,0,0,0x14},{"win32u.dll","NtGdiGetGlyphIndicesWInternal",6,0,0,0x34},
        {"win32u.dll","NtGdiGetGlyphOutline",8,0,0,0x96},{"win32u.dll","NtGdiEnumFonts",8,0,0,0x2e},
        {"win32u.dll","NtGdiGetFontUnicodeRanges",2},{"win32u.dll","NtGdiFontIsLinked",1},
        {"win32u.dll","NtGdiGetTextCharsetInfo",3,0,0,4},{"win32u.dll","NtGdiGetCharSet",1},
        {"win32u.dll","NtGdiGetCharWidthW",6,0,0,0x16},{"win32u.dll","NtGdiGetCharABCWidthsW",6,0,0,0x16},
        {"win32u.dll","NtGdiGetCharWidthInfo",2},{"win32u.dll","NtGdiGetKerningPairs",3,0,0,2},
        {"gdi32.dll","GetCharacterPlacementA",6,0,0,0x2c},{"gdi32.dll","GetCharacterPlacementW",6,0,0,0x2c},{"gdi32.dll","GetFontLanguageInfo",1},
        {"gdi32.dll","CreateScalableFontResourceA",4,0,0,1},{"gdi32.dll","CreateScalableFontResourceW",4,0,0,1},
        {"win32u.dll","NtGdiMakeFontDir",5,0,0,0x15},
        {"gdi32.dll","AddFontResourceA",1},{"gdi32.dll","AddFontResourceW",1},{"gdi32.dll","RemoveFontResourceA",1},{"gdi32.dll","RemoveFontResourceW",1},
        {"gdi32.dll","GetOutlineTextMetricsA",3,0,0,0x2},{"gdi32.dll","GetOutlineTextMetricsW",3,0,0,0x2},
        {"gdi32.dll","AddFontResourceExA",3,0,0,0x2},{"gdi32.dll","AddFontResourceExW",3,0,0,0x2},{"gdi32.dll","RemoveFontResourceExA",3,0,0,0x2},{"gdi32.dll","RemoveFontResourceExW",3,0,0,0x2},{"gdi32.dll","GetGlyphOutlineA",7,0,0,0x16},{"gdi32.dll","GetGlyphOutlineW",7,0,0,0x16},
        {"gdi32.dll","GetTextExtentPointI",4,0,0,0x4},{"gdi32.dll","GetTextExtentExPointI",7,0,0,0xc},
        {"gdi32.dll","GetCharABCWidthsA",4,0,0,0x6},{"gdi32.dll","GetCharABCWidthsW",4,0,0,0x6},{"gdi32.dll","GetCharABCWidthsI",5,0,0,0x6},
        {"gdi32.dll","GetCharWidthA",4,0,0,0x6},{"gdi32.dll","GetCharWidthW",4,0,0,0x6},{"gdi32.dll","GetCharWidthI",5,0,0,0x6},{"gdi32.dll","AddFontMemResourceEx",4,0,0,0x2},{"gdi32.dll","RemoveFontMemResourceEx",1},{"gdi32.dll","EnumFontFamiliesExA",5,0,0,0x10},{"gdi32.dll","EnumFontFamiliesExW",5,0,0,0x10},{"gdi32.dll","GetFontData",5,0,0,0x16},{"gdi32.dll","GetGlyphIndicesW",5,0,0,0x14},{"gdi32.dll","GetFontUnicodeRanges",2},{"gdi32.dll","GetTextFaceA",3,0,0,0x2},{"gdi32.dll","GetTextFaceW",3,0,0,0x2},{"gdi32.dll","EnumFontFamiliesA",4},{"gdi32.dll","EnumFontFamiliesW",4},
        {"gdi32.dll","GetKerningPairsA",3},{"gdi32.dll","GetKerningPairsW",3},{"gdi32.dll","GetCharWidthInfo",2},{"gdi32.dll","FontIsLinked",1},
        {"gdi32.dll","CreateFontIndirectExA",1},{"gdi32.dll","CreateFontIndirectExW",1},
        {"gdi32.dll","GetFontRealizationInfo",2},{"gdi32.dll","GdiRealizationInfo",2},{"gdi32.dll","GetFontFileInfo",5},{"gdi32.dll","GetFontFileData",5,0x4},
        {"gdi32.dll","GetFontResourceInfoW",4},{"gdi32.dll","GetGlyphOutlineWow",7,0,0,0x16}};return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_fonts(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto valid_dc=[&](std::uint64_t handle){
        return gui_.dc_objects.contains(handle) || gui_.contexts.contains(handle) ||
               (handle>=0x10000000 && gui_.windows.contains(handle-0x10000000));
    };
    const auto selected_font=[&](const auto& dc){
        return gui_font(gui_,dc==gui_.contexts.end()?0xb011:dc->second.font);
    };
#include "font_embedding_handlers.inc"
    const bool native_entry=service.symbol.starts_with("NtGdi");
    auto resource=native_entry?service.symbol.substr(5):service.symbol;
    if(resource=="GetRealizationInfo")resource="GetFontRealizationInfo";
    try{
    if(resource=="HfontCreate" || resource.starts_with("CreateFontIndirectEx")){
        const bool native=resource=="HfontCreate";
        if(!arg(0)){if(!native)last_error_=87;return finish(0);}
        const bool wide=native || resource.ends_with('W');
        if(native){
            // NT 接受 LOGFONTW、ENUMLOGFONTEXW、ENUMLOGFONTEXDVW；三者開頭的 LOGFONTW 使用相同欄位。
            const auto bytes=static_cast<std::uint32_t>(arg(1));
            if(bytes!=92 && bytes!=348 && bytes!=420){last_error_=87;return finish(0);}
            // 非預設種類、旗標與客戶端資料屬私有 GDI 物件狀態；外部客戶端可透過共用控制代碼表讀取。
            if(arg(2) || arg(3) || arg(4)){last_error_=50;return finish(0);}
            memory.check(GuestAddress{arg(0)},bytes,Access::Read);
        }else memory.check(GuestAddress{arg(0)},wide?92U:60U,Access::Read);
        // 現代 GDI 建立邏輯字型時忽略設計向量。以既有字型表及宿主實現承接後續選取、度量與繪製。
        return finish(static_cast<std::uint32_t>(nested_service(state,memory,"gdi32.dll",wide?"CreateFontIndirectW":"CreateFontIndirectA",{arg(0)})));
    }
#include "gdi_font_realization.inc"
    if(resource.starts_with("CreateScalableFontResource") || resource=="MakeFontDir"){
        const auto failure=[&](std::uint32_t code){last_error_=code;return finish(0);};
        const auto string=[&](unsigned index){return resource.ends_with('W')?read_utf16(memory,GuestAddress{arg(index)}):ansi_to_utf16(read_ansi(memory,arg(index)));};
        const bool make=resource=="MakeFontDir";
        if(!arg(1) || !arg(make?3:2))return failure(87);
        std::u16string target,source,provided;
        if(make){
            const auto length=static_cast<std::uint32_t>(arg(4));
            if(arg(2)<251 || length<4 || (length&1U) || length>65534)return finish(0);
            source=font_resource_path(memory,arg(3),length/2);
        }else{
            target=string(1);provided=string(2);const auto dir=arg(3)?string(3):std::u16string{};
            if(target.empty() || provided.empty() || (!dir.empty() && provided.find_first_of(u"\\/:")!=provided.npos))return failure(87);
            source=dir;
            if(!source.empty() && source.back()!=u'\\' && source.back()!=u'/')source+=u'\\';
            source+=provided;
        }
        const auto font=filesystem_.open(utf16_to_utf8(source));if(font.error)return failure(font.error);
        const auto faces=native_load_font_faces(native_font_bytes(font.bytes));if(faces.empty() || !(faces.front().type&4))return failure(13);
        const auto dir=scalable_font::directory(faces.front(),static_cast<std::uint32_t>(arg(0))!=0);
        if(make){memory.write(GuestAddress{arg(1)},dir.bytes);return finish(static_cast<std::uint32_t>(dir.used));}
        const auto bytes=scalable_font::image(dir,utf16_to_ansi(provided),utf16_to_ansi(faces.front().full_name));
        const auto path=utf16_to_utf8(target);const auto output=filesystem_.open_host(path,0x40010000U,1,0x80,0);
        if(output.error)return failure(output.error);
        const auto written=output.file->write(bytes,0);
        if(written.error || written.bytes!=bytes.size()){
            (void)filesystem_.set_disposition(*output.file,path,true);return failure(written.error?written.error:112);
        }
        return finish(1);
    }
    if(resource.starts_with("AddFontResource") || resource.starts_with("RemoveFontResource")){
        const bool extended=resource.find("ResourceEx")!=std::string_view::npos;
        const auto flags=native_entry?static_cast<std::uint32_t>(arg(3)):extended?static_cast<std::uint32_t>(arg(1)):0U;
        if(!arg(0) || (flags&~0x30U) || (extended && arg(2)) ||
           (native_entry && (arg(2)!=1 || arg(4) || arg(5)))){last_error_=87;return finish(0);}
        const auto path=native_entry?utf16_to_utf8(font_resource_path(memory,arg(0),static_cast<std::uint32_t>(arg(1)))):
            resource.ends_with('W')?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(0)})):ansi_to_utf8(read_ansi(memory,arg(0)));
        // 字型檔可能大於一般檔案快照上限（CJK TTC 常超過 16 MiB），改以串流讀取，上限與記憶體字型相同。
        const auto read_font=[&](const std::string& candidate){
            auto snapshot=filesystem_.open(candidate);if(snapshot.error!=8)return snapshot;
            auto opened=filesystem_.open_reader(candidate);if(opened.error)return FileSnapshot{opened.key,{},opened.error};
            const auto size=opened.file->current_size();if(size>native_font_file_limit)return FileSnapshot{opened.key,{},8};
            auto bytes=std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(size));
            const auto read=opened.file->read(*bytes,0);if(read.error || read.bytes!=size)return FileSnapshot{opened.key,{},read.error?read.error:1117};
            return FileSnapshot{opened.key,std::move(bytes),0};
        };
        auto file=read_font(path);
        // 只有檔名時與 Windows 相同，找不到就改查 %WINDIR%\Fonts（安裝程式註冊字型時只傳檔名）。
        if((file.error==2 || file.error==3) && path.find_first_of("\\/:")==std::string::npos)file=read_font("C:\\Windows\\Fonts\\"+path);
        if(file.error){last_error_=file.error;return finish(0);}
        const auto reference=scalable_font::reference(*file.bytes);
        const auto key=std::make_pair(file.key,flags|(reference && reference->hidden?0x20U:0U));
        if(resource.starts_with("Remove")){
            const auto found=gui_.file_fonts.find(key);if(found==gui_.file_fonts.end()){last_error_=2;return finish(0);}
            gui_.memory_fonts.erase(found->second.back());found->second.pop_back();if(found->second.empty())gui_.file_fonts.erase(found);return finish(1);
        }
        if(gui_.memory_fonts.size()>=256){last_error_=8;return finish(0);}
        const auto target=reference?scalable_font::open_target(filesystem_,*reference):file;
        if(target.error){last_error_=target.error;return finish(0);}
        auto faces=native_load_font_faces(native_font_bytes(target.bytes));if(faces.empty()){last_error_=13;return finish(0);}
        const auto count=static_cast<std::uint32_t>(faces.size());
        const auto handle=gui_.next_object++;
        auto [entry,inserted]=gui_.file_fonts.try_emplace(key);
        try{
            entry->second.reserve(entry->second.size()+1);
            gui_.memory_fonts.emplace(handle,std::move(faces));
        }catch(...){if(inserted)gui_.file_fonts.erase(entry);throw;}
        entry->second.push_back(handle);
        return finish(count);
    }
    if(resource=="RemoveFontMemResourceEx"){
        const auto handle=arg(0);
        for(const auto& [key,handles]:gui_.file_fonts)
            if(std::find(handles.begin(),handles.end(),handle)!=handles.end())return finish(0);
        return finish(gui_.memory_fonts.erase(handle)?1U:0U);
    }
    if(resource=="AddFontMemResourceEx"){
        const auto count_out=arg(native_entry?4:3);
        const auto size=static_cast<std::uint32_t>(arg(1));
        if(!arg(0) || !size || arg(2) || (native_entry && arg(3)) || !count_out){last_error_=87;return finish(0);}
        if(size>native_font_file_limit || gui_.memory_fonts.size()>=256){last_error_=8;return finish(0);}
        memory.check(GuestAddress{count_out},4,Access::Write);
        memory.check(GuestAddress{arg(0)},size,Access::Read);
        std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{arg(0)},bytes);
        auto faces=native_load_font_faces(bytes);if(faces.empty()){last_error_=13;return finish(0);}
        const auto handle=gui_.next_object++;
        const auto count=faces.size();
        gui_.memory_fonts.emplace(handle,std::move(faces));
        memory.store(GuestAddress{count_out},32,count);
        return finish(static_cast<std::uint32_t>(handle));
    }
    }catch(const MemoryFault&){last_error_=998;return finish(0);}
    catch(const std::invalid_argument&){last_error_=87;return finish(0);}
    catch(const std::bad_alloc&){last_error_=8;return finish(0);}
    auto name=service.symbol;
    const bool native_outline=name=="NtGdiGetGlyphOutline";
    const bool wow_outline=name=="GetGlyphOutlineWow";
    const bool native_glyph_indices=name=="NtGdiGetGlyphIndicesW" || name=="NtGdiGetGlyphIndicesWInternal";
    const bool native_enumeration=name=="NtGdiEnumFonts";
    if(native_outline)name="GetGlyphOutlineW";
    else if(wow_outline)name="GetGlyphOutlineA";
    else if(native_glyph_indices)name="GetGlyphIndicesW";
    else if(name=="NtGdiGetTextExtent")name="GetTextExtentPointI";
    else if(name=="NtGdiGetTextExtentExW")name="GetTextExtentExPointI";
    else if(name=="NtGdiGetOutlineTextMetricsInternalW")name="GetOutlineTextMetricsW";
    else if(name=="NtGdiGetTextFaceW" || name=="NtGdiGetTextMetricsW" || name=="NtGdiGetCharacterPlacementW")name.remove_prefix(5);
    else if(name=="NtGdiGetKerningPairs")name="GetKerningPairsW";
    else if(name=="NtGdiGetFontData" || name=="NtGdiGetFontUnicodeRanges" || name=="NtGdiGetTextCharsetInfo" ||
            name=="NtGdiFontIsLinked" || name=="NtGdiGetCharWidthInfo")name.remove_prefix(5);
    const bool extended=name.starts_with("EnumFontFamiliesEx"),wide=name.ends_with('W');
    const bool query=!native_enumeration && !name.starts_with("EnumFont");
    const bool charset_info=name=="GetTextCharsetInfo" || name=="GetTextCharset";
    const auto failure=name=="GetFontLanguageInfo"?0x8000U:charset_info?1U:
        name=="GetFontData" || name=="GetGlyphIndicesW" || name.starts_with("GetGlyphOutline")?UINT32_MAX:0U;
    if(!valid_dc(arg(0))){last_error_=6;return finish(failure);}
    if(query){
        const auto fail=[&](unsigned error){last_error_=error;return finish(failure);};
        const auto dc=gui_.contexts.find(arg(0));const auto model=selected_font(dc);
        const auto face=native_resolve_font(model);if(!face)return fail(50);
        if(name=="GetETM" || name=="NtGdiGetETM")try{
            if(!arg(1))return fail(87);
            constexpr unsigned bytes=52;
            memory.check(GuestAddress{arg(1)},bytes,Access::Write);
            if(face->em<=0)return fail(50);
            std::uint32_t dpi{};
            read_gdi_device_caps(arg(0),90,{&dpi,1}); // LOGPIXELSY
            if(!dpi)return fail(50);
            const auto transform=dc==gui_.contexts.end()?gui_identity:gui_device_transform(dc->second);
            const auto logical_em=model.height<0?-static_cast<double>(model.height):
                model.height?static_cast<double>(model.height)*face->em/std::max(1,face->ascent+face->descent):13.0;
            const auto pixels=logical_em*std::hypot(transform[2],transform[3]);
            const auto metric=[](double n){return static_cast<std::int16_t>(std::round(std::clamp(n,-32768.0,32767.0)));};
            const auto os2=native_font_table(*face,0x4f532f32),post=native_font_table(*face,0x706f7374);
            const auto word=[](std::span<const std::uint8_t> table,std::size_t at)->std::uint16_t{
                return at+2<=table.size()?static_cast<std::uint16_t>((unsigned{table[at]}<<8)|table[at+1]):0;
            };
            const auto signed_os2=[&](unsigned at){return static_cast<std::int16_t>(word(os2,at));};
            const auto glyphs=native_font_glyph_indices(*face,std::array<std::uint32_t,2>{'d','p'});
            const auto bounds=native_font_glyph_metrics(*face,glyphs);
            const auto ascent=glyphs[0]?bounds[0][6]-bounds[0][3]:face->ascent;
            const auto descent=glyphs[1]?bounds[1][4]-bounds[1][6]-bounds[1][5]:face->descent;
            const auto slope=static_cast<std::int32_t>((std::uint32_t{word(post,4)}<<16)|word(post,6));
            const auto underline=-face->design_metrics[6],thickness=face->design_metrics[7];
            // EXTTEXTMETRIC 的上下標位移以向下為正；字形高度、線與上下標尺寸皆用設計單位。
            std::array<std::int16_t,26> fields{
                bytes,metric(pixels*1440.0/dpi),0,metric(pixels),1,INT16_MAX,metric(face->em),
                metric(face->design_metrics[4]),metric(face->design_metrics[5]),metric(ascent),metric(descent),
                metric(-10.0*slope/65536.0),metric(-signed_os2(24)),signed_os2(16),signed_os2(20),signed_os2(12),
                metric(underline),metric(thickness),metric(underline),metric(underline+2*thickness),
                metric(thickness),metric(thickness),metric(face->design_metrics[8]),metric(face->design_metrics[9]),0,0
            };
            const auto pairs=nested_service(state,memory,"gdi32.dll","GetKerningPairsW",{arg(0),0,0});
            fields[24]=std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(std::min<std::uint64_t>(pairs,UINT16_MAX)));
            const auto track=native_font_table(*face,0x7472616b);
            const auto horizontal=word(track,6);
            if(word(track,0)==1 && horizontal>=12)
                fields[25]=std::bit_cast<std::int16_t>(word(track,horizontal));
            memory.write(GuestAddress{arg(1)},std::span(reinterpret_cast<const std::uint8_t*>(fields.data()),bytes));
            return finish(1);
        }catch(const MemoryFault&){return fail(998);}
        if(charset_info || name=="NtGdiGetCharSet"){
            if(name=="GetTextCharsetInfo" && static_cast<unsigned>(arg(2)))return fail(87);
            unsigned charset=model.charset;
            const auto supports=[&](const Charset& item){return (face->signature[4]&(UINT32_C(1)<<item.bit))!=0;};
            if(std::none_of(std::begin(charsets),std::end(charsets),[&](const auto& item){return item.value==charset && supports(item);})){
                const auto active=process_ansi_codepage();
                auto chosen=std::find_if(std::begin(charsets),std::end(charsets),[&](const auto& item){
                    return supports(item) && (item.value==0?1252U:gdi_charset_code_page(item.value))==active;
                });
                if(chosen==std::end(charsets))chosen=std::find_if(std::begin(charsets),std::end(charsets),supports);
                charset=chosen==std::end(charsets)?1U:chosen->value;
            }
            if(name=="NtGdiGetCharSet"){
                const auto page=nested_service(state,memory,"gdi32.dll","GdiGetCodePage",{arg(0)});
                return finish((charset<<16)|static_cast<std::uint16_t>(page));
            }
            if(name=="GetTextCharsetInfo" && arg(1)){
                try{
                    memory.check(GuestAddress{arg(1)},24,Access::Write);
                    for(unsigned i=0;i<6;++i)memory.store(GuestAddress{arg(1)+4*i},32,face->signature[i]);
                }catch(const MemoryFault&){return fail(998);}
            }
            return finish(charset);
        }
#include "gdi_character_placement.inc"
        if(name.starts_with("GetOutlineTextMetrics") || name.starts_with("GetTextMetrics"))try{
            const bool outline=name.starts_with("GetOutlineTextMetrics");
            if(outline && (dc==gui_.contexts.end() || dc->second.map_mode!=1 || dc->second.world!=gui_identity))return fail(50);
            const auto metrics=native_gui_?native_gui_->font_metrics(model).value_or(fallback_font_metrics(model)):fallback_font_metrics(model);
            const unsigned tm_size=wide?60:56,selection=(4+tm_size+11+3)&~3U,pointer_size=x86_?4:8;
            const auto pointers=(selection+124+pointer_size-1)&~(pointer_size-1),header=pointers+4*pointer_size;
            auto basic=record(*face,wide,model.charset,u"").metrics;
            basic.resize(tm_size);
            for(const auto [offset,value]:std::array<std::pair<unsigned,std::int32_t>,9>{{{0,metrics.height},{4,metrics.ascent},{8,metrics.descent},{12,std::max(0,metrics.height-static_cast<int>(std::min<std::int64_t>(INT32_MAX,std::abs(static_cast<std::int64_t>(model.height)))))},{16,metrics.external_leading},{20,metrics.average_width},{24,metrics.maximum_width},{28,model.weight?model.weight:face->weight},{32,0}}})number(basic,offset,static_cast<std::uint32_t>(value));
            const auto style=wide?52U:48U;
            basic[style]=model.italic;basic[style+1]=model.underline;basic[style+2]=model.strikeout;
            // TMDIFF 含 ANSI 輪廓資料所需大小，以及該字型的四個 ANSI 字元界限。
            const auto ansi_difference=[&]{
                std::vector<std::uint8_t> diff(8);
                const auto ansi_size=nested_service(state,memory,"gdi32.dll","GetOutlineTextMetricsA",{arg(0),0,0});
                number(diff,0,static_cast<std::uint32_t>(ansi_size));
                const auto ansi=record(*face,false,model.charset,u"").metrics;
                std::copy_n(ansi.begin()+44,4,diff.begin()+4);
                return diff;
            };
            if(!outline){
                const auto capacity=service.symbol=="NtGdiGetTextMetricsW" && arg(2)?static_cast<unsigned>(arg(2)):tm_size;
                if(!arg(1) || capacity>tm_size+8)return fail(87);
                memory.check(GuestAddress{arg(1)},capacity,Access::Write);
                if(capacity>tm_size){const auto diff=ansi_difference();basic.insert(basic.end(),diff.begin(),diff.end());}
                memory.write(GuestAddress{arg(1)},std::span(basic).first(capacity));
                return finish(1);
            }
            const auto diff_out=service.symbol=="NtGdiGetOutlineTextMetricsInternalW"?arg(3):0;
            if(diff_out)memory.check(GuestAddress{diff_out},8,Access::Write);
            std::vector<std::uint8_t> bytes(header);
            std::copy(basic.begin(),basic.end(),bytes.begin()+4);
            const auto os2=native_font_table(*face,0x4f532f32),head=native_font_table(*face,0x68656164),hhea=native_font_table(*face,0x68686561),post=native_font_table(*face,0x706f7374);
            const auto word=[&](const auto& table,unsigned at,bool signed_value=false)->int{if(at+2>table.size())return 0;const auto value=static_cast<std::uint16_t>((unsigned(table[at])<<8)|table[at+1]);return signed_value?static_cast<std::int16_t>(value):value;};
            const double em=model.height<0?-static_cast<double>(model.height):model.height?static_cast<double>(model.height)*face->em/std::max(1,face->ascent+face->descent):13;
            const auto scaled=[&](int value){return static_cast<std::int32_t>(std::lround(static_cast<double>(value)*em/face->em));};
            if(os2.size()>=42)std::copy_n(os2.begin()+32,10,bytes.begin()+5+tm_size);
            number(bytes,selection,word(os2,62));number(bytes,selection+4,word(os2,8));
            number(bytes,selection+8,word(hhea,18,true));number(bytes,selection+12,word(hhea,20,true));
            if(post.size()>=8){const auto angle=static_cast<std::int32_t>((std::uint32_t(post[4])<<24)|(std::uint32_t(post[5])<<16)|(std::uint32_t(post[6])<<8)|post[7]);number(bytes,selection+16,static_cast<std::uint32_t>(std::lround(angle*10.0/65536)));}
            number(bytes,selection+20,face->em);number(bytes,selection+24,scaled(face->ascent));number(bytes,selection+28,static_cast<std::uint32_t>(-scaled(face->descent)));number(bytes,selection+32,scaled(face->line_gap));
            number(bytes,selection+36,scaled(face->design_metrics[4]));number(bytes,selection+40,scaled(face->design_metrics[5]));
            for(unsigned i=0;i<4;++i)number(bytes,selection+44+i*4,scaled(word(head,36+i*2,true)));
            // RECT 採 left/top/right/bottom；SFNT 順序為 xMin/yMin/xMax/yMax。
            number(bytes,selection+48,scaled(word(head,42,true)));number(bytes,selection+56,scaled(word(head,38,true)));
            number(bytes,selection+60,scaled(word(hhea,4,true)));number(bytes,selection+64,scaled(word(hhea,6,true)));number(bytes,selection+68,scaled(word(hhea,8,true)));number(bytes,selection+72,word(head,46));
            for(unsigned i=0;i<8;++i)number(bytes,selection+76+i*4,scaled(word(os2,10+i*2,true)));
            number(bytes,selection+108,scaled(face->design_metrics[9]));number(bytes,selection+112,scaled(face->design_metrics[8]));number(bytes,selection+116,scaled(face->design_metrics[7]));number(bytes,selection+120,scaled(face->design_metrics[6]));
            const std::array<std::u16string,4> names{face->family,outline_face_name(model,*face),face->style,face->full_name};
            for(unsigned i=0;i<names.size();++i){number(bytes,pointers+i*pointer_size,static_cast<std::uint32_t>(bytes.size()),pointer_size);const auto value=wide?utf16_bytes(names[i]):[&](){auto text=utf16_to_ansi(names[i]);std::vector<std::uint8_t> data(text.begin(),text.end());data.push_back(0);return data;}();bytes.insert(bytes.end(),value.begin(),value.end());}
            number(bytes,0,static_cast<std::uint32_t>(bytes.size()));
            const auto count=std::min<std::size_t>(static_cast<std::uint32_t>(arg(1)),bytes.size());
            if(arg(2)){
                if(!count)return fail(87);
                memory.check(GuestAddress{arg(2)},count,Access::Write);
            }
            if(diff_out)memory.write(GuestAddress{diff_out},ansi_difference());
            if(!arg(2))return finish(static_cast<std::uint32_t>(bytes.size()));
            memory.write(GuestAddress{arg(2)},std::span(bytes).first(count));return finish(static_cast<std::uint32_t>(count));
        }catch(const MemoryFault&){return fail(998);}
        const bool native_width=name=="NtGdiGetCharWidthW" || name=="NtGdiGetCharABCWidthsW";
        const bool widths=native_width || name.starts_with("GetCharABCWidths") ||
            (name.starts_with("GetCharWidth") && name!="GetCharWidthInfo");
        if(widths || name.starts_with("GetGlyphOutline") || name=="GetTextExtentPointI" || name=="GetTextExtentExPointI"){
            try {
                if(!widths && !name.starts_with("GetGlyphOutline")){
                    if(dc==gui_.contexts.end() || dc->second.map_mode!=1 || dc->second.world!=gui_identity)return fail(50);
                    if(const auto selected=gui_.fonts.find(dc->second.font);selected!=gui_.fonts.end()){
                        const auto& logfont=selected->second;
                        if(logfont.size()>=16 && std::any_of(logfont.begin()+8,logfont.begin()+16,[](auto byte){return byte!=0;}))return fail(50);
                    }
                }
                const double em=model.height<0?-static_cast<double>(model.height):model.height?static_cast<double>(model.height)*face->em/std::max(1,face->ascent+face->descent):13;
                const double sy=em/face->em,sx=model.width?std::abs(static_cast<double>(model.width))/std::max(1,face->average_width):sy;
                if(em>32768 || std::abs(static_cast<double>(model.width))>32768)return fail(87);
                if(name.starts_with("GetGlyphOutline")){
                    const auto format=static_cast<unsigned>(arg(2)),mode=format&0x7fU;const bool index=(format&0x80)!=0;
                    if(format&~0x1ffU || mode>6 || ((format&0x100) && mode!=2 && mode!=3) || (!native_outline && arg(1)>65535) || !arg(3) || !arg(6))return fail(87);
                    // A 版字元碼：DBCS 的 ACP 下依字型字元集轉成 Unicode（雙位元組碼的高位元組為前導位元組）；UTF-8 只接受 ASCII。
                    const bool narrow_dbcs=!wide && !index && (wow_outline || !process_ansi_is_utf8());
                    if(!wide && !index && !narrow_dbcs && arg(1)>127)return fail(50);
                    const auto character=native_outline?static_cast<std::uint16_t>(arg(1)):
                        narrow_dbcs?decode_gdi_character(static_cast<std::uint32_t>(arg(1)),model.charset,wow_outline):static_cast<std::uint32_t>(arg(1));
                    const auto glyph=index?static_cast<std::uint16_t>(arg(1)):native_font_glyph_indices(*face,std::array<std::uint32_t,1>{character})[0];
                    if(dc==gui_.contexts.end())return fail(6);
                    GuiTransform mat{};
                    for(unsigned i=0;i<4;++i)mat[i]=static_cast<std::int32_t>(memory.load(GuestAddress{arg(6)+i*4},32))/65536.0;
                    std::int32_t angle=0;
                    const auto logical=gui_.fonts.find(dc->second.font);
                    // WOW 保留 ANSI 字元轉換與 MAT2，但略過 LOGFONT 的旋轉。
                    if(!wow_outline && !(native_outline && arg(7)) && logical!=gui_.fonts.end() && logical->second.size()>=16){
                        // 相容模式用 escapement，高階模式讓字形 orientation 獨立於基線。
                        const unsigned field=dc->second.graphics_mode==2?12U:8U;
                        std::int32_t tenths;
                        std::memcpy(&tenths,logical->second.data()+field,sizeof(tenths));
                        angle=tenths%3600;
                    }
                    const double radians=angle*std::numbers::pi/1800.0;
                    const double c=angle%900==0?(angle%1800==0?(angle==0?1.0:-1.0):0.0):std::cos(radians);
                    const double sine=angle%900==0?(angle%1800==0?0.0:(angle==900 || angle==-2700?1.0:-1.0)):std::sin(radians);
                    const auto device=gui_device_transform(dc->second);
                    // 字形座標的 Y 向上，DC 的 Y 向下；平移不改變相對於字形原點的度量。
                    const GuiTransform to_device{device[0],-device[1],-device[2],device[3],0,0};
                    const auto transformed=gui_multiply(gui_multiply({sx*c,sx*sine,-sy*sine,sy*c,0,0},to_device),mat);
                    const std::array<double,4> matrix{transformed[0],transformed[1],transformed[2],transformed[3]};
                    const auto native=native_gdi_glyph(*face,glyph,matrix,mode==1?1:mode>=4?2:0);const auto& box=native.bounds;
                    const auto width=static_cast<unsigned>(box[2]-box[0]),height=static_cast<unsigned>(box[3]-box[1]);
                    const auto dx=std::round(native.advance[0]),dy=-std::round(native.advance[1]);if(dx<INT16_MIN || dx>INT16_MAX || dy<INT16_MIN || dy>INT16_MAX)return fail(534);
                    std::vector<std::uint8_t> metrics(20);number(metrics,0,width);number(metrics,4,height);number(metrics,8,static_cast<unsigned>(box[0]));number(metrics,12,static_cast<unsigned>(box[3]));number(metrics,16,static_cast<std::int16_t>(dx),2);number(metrics,18,static_cast<std::int16_t>(dy),2);
                    std::vector<std::uint8_t> bytes;
                    if(mode==1 || mode>=4){const auto stride=mode==1?((width+31)/32)*4:(width+3)&~3U;bytes.resize(static_cast<std::size_t>(stride)*height);const unsigned levels=mode==4?4:mode==5?16:64;
                        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){const auto alpha=native.alpha[static_cast<std::size_t>(y)*width+x];const auto at=static_cast<std::size_t>(y)*stride;
                            if(mode==1){if(alpha>=128)bytes[at+x/8]|=static_cast<std::uint8_t>(0x80U>>(x&7));}else bytes[at+x]=static_cast<std::uint8_t>((static_cast<unsigned>(alpha)*levels+127)/255);}
                    }else if(mode==2 || mode==3){
                        const auto pointfx=[&](std::size_t at,const std::array<double,2>& p){for(unsigned i=0;i<2;++i){const double value=std::round(p[i]*65536);if(value<INT32_MIN || value>INT32_MAX)throw std::invalid_argument("POINTFX 溢位");number(bytes,at+i*4,static_cast<unsigned>(static_cast<std::int32_t>(value)));}};
                        for(const auto& contour:native.contours){const auto begin=bytes.size();bytes.resize(begin+16);number(bytes,begin+4,24);pointfx(begin+8,contour.start);auto previous=contour.start;
                            for(auto part:contour.segments){if(mode==3 && part.kind==2){const auto control=part.points[0],end=part.points[1];for(unsigned i=0;i<2;++i){part.points[0][i]=previous[i]+(control[i]-previous[i])*2/3;part.points[1][i]=end[i]+(control[i]-end[i])*2/3;part.points[2][i]=end[i];}part.kind=3;}
                                const auto at=bytes.size();if(at+4+part.kind*8>64*1024*1024)throw std::length_error("字形輪廓超出上限");bytes.resize(at+4+part.kind*8);number(bytes,at,part.kind,2);number(bytes,at+2,part.kind,2);for(unsigned i=0;i<part.kind;++i)pointfx(at+4+i*8,part.points[i]);previous=part.points[part.kind-1];}
                            if(previous!=contour.start){const auto at=bytes.size();bytes.resize(at+12);number(bytes,at,1,2);number(bytes,at+2,1,2);pointfx(at+4,contour.start);}number(bytes,begin,static_cast<unsigned>(bytes.size()-begin));}
                    }
                    memory.check(GuestAddress{arg(3)},20,Access::Write);if(mode && arg(5) && arg(4)){if(arg(4)<bytes.size())return fail(122);memory.check(GuestAddress{arg(5)},bytes.size(),Access::Write);}
                    // 診斷（X64ARM_TRACE_GLYPH_OUTLINE=1）：前 40 次呼叫的字元、格式、緩衝大小與結果。
                    if(static const bool trace=std::getenv("X64ARM_TRACE_GLYPH_OUTLINE")!=nullptr;trace){
                        static std::atomic<unsigned> printed{0};
                        if(printed.fetch_add(1,std::memory_order_relaxed)<40)
                            std::fprintf(stderr,"[glyph_outline] char=%#llx glyph=%u format=%#x cb=%llu buffer=%d → %ux%u bytes=%zu advance=%d face=%s em=%.1f\n",static_cast<unsigned long long>(arg(1)),static_cast<unsigned>(glyph),format,
                                static_cast<unsigned long long>(arg(4)),arg(5)?1:0,width,height,bytes.size(),static_cast<int>(dx),utf16_to_utf8(face->full_name).c_str(),em);
                    }
                    memory.write(GuestAddress{arg(3)},metrics);if(mode && arg(5) && arg(4))memory.write(GuestAddress{arg(5)},bytes);return finish(static_cast<unsigned>(bytes.size()));
                }
                const bool extent=!widths,extent_ex=name=="GetTextExtentExPointI";
                const bool abc=name.find("ABCWidths")!=name.npos;
                // 兩個原生呼叫的整數與索引旗標分別使用不同的位元。
                const unsigned flags=native_width?static_cast<unsigned>(arg(4)):0;
                if(native_width && (flags&~(abc?3U:11U)))return fail(87);
                const bool indexed=extent || (native_width?(flags&(abc?2U:8U))!=0:name.ends_with('I'));
                const bool floating=widths && (native_width?!(flags&(abc?1U:2U)):name.find("Float")!=name.npos);
                const unsigned first=static_cast<unsigned>(arg(1)),last_or_count=static_cast<unsigned>(arg(2));
                const bool range=!native_width && !indexed;
                if(range && (last_or_count<first || last_or_count>65535))return fail(87);
                const auto count=range?last_or_count-first+1:last_or_count;
                const auto list=extent?arg(1):(native_width || indexed)?arg(3):0;
                const auto output=arg(native_width?5:extent_ex?6:!extent && indexed?4:3);
                // 明列的字元或字形可以重複，筆數可超過 UTF-16 單位的值域。
                const auto max_count=extent?65536U:output_limit/sizeof(NativeGlyphMetrics);
                if(!output || count>max_count || (extent && count && !list) ||
                   (!list && count && (first>65535 || count>65536-first)))return fail(87);
                if(widths)memory.check(GuestAddress{output},count*(abc?12U:4U),Access::Write);
                if(list && count)memory.check(GuestAddress{list},count*2U,Access::Read);
                std::vector<std::uint16_t> glyphs(count);
                std::vector<std::uint32_t> characters(indexed?0:count);
                const bool ansi=!indexed && !wide;
                const bool dbcs=ansi && !process_ansi_is_utf8();
                const unsigned single_byte_limit=(name=="GetCharWidthA" || name=="GetCharABCWidthsA")?127U:255U;
                for(unsigned i=0;i<count;++i){
                    const auto value=list?static_cast<unsigned>(memory.load(GuestAddress{list+i*2},16)):first+i;
                    if(indexed)glyphs[i]=static_cast<std::uint16_t>(value);
                    else if(wide)characters[i]=value;
                    else if(dbcs)characters[i]=gdi_narrow_character(value,model.charset);
                    else {
                        // 延續公開 A 版 GetCharWidth32／Float 的單位元組轉換。
                        if(value>single_byte_limit)return fail(87);
                        characters[i]=cp1252_to_utf16(std::string(1,static_cast<char>(value)))[0];
                    }
                }
                if(!indexed)glyphs=native_font_glyph_indices(*face,characters);
                const auto metrics=native_font_glyph_metrics(*face,glyphs);
                std::vector<std::int32_t> advances(count);
                for(unsigned i=0;i<count;++i){
                    const auto advance=std::round(metrics[i][1]*sx);
                    if(advance<INT32_MIN || advance>INT32_MAX)return fail(534);
                    advances[i]=static_cast<std::int32_t>(advance);
                }
                if(extent){if(extent_ex && static_cast<std::int32_t>(arg(3))<0)return fail(87);std::int64_t total=0;unsigned fit=0;std::vector<std::uint8_t> distances(count*4);
                    for(unsigned i=0;i<count;++i){total+=advances[i];if(total>INT32_MAX)return fail(534);number(distances,i*4,static_cast<unsigned>(total));if(total<=static_cast<std::int32_t>(arg(3)))fit=i+1;}
                    memory.check(GuestAddress{output},8,Access::Write);if(extent_ex && arg(4))memory.check(GuestAddress{arg(4)},4,Access::Write);if(extent_ex && arg(5))memory.check(GuestAddress{arg(5)},distances.size(),Access::Write);
                    memory.store(GuestAddress{output},32,static_cast<unsigned>(total));memory.store(GuestAddress{output+4},32,count?static_cast<unsigned>(std::round((face->ascent+face->descent)*sy)):0);
                    if(extent_ex && arg(4))memory.store(GuestAddress{arg(4)},32,fit);if(extent_ex && arg(5))memory.write(GuestAddress{arg(5)},distances);return finish(1);
                }
                std::vector<std::uint8_t> bytes(count*(abc?12:4));
                const auto float_bits=[](double v){return std::bit_cast<std::uint32_t>(static_cast<float>(v));};
                for(unsigned i=0;i<count;++i){
                    const auto& m=metrics[i];
                    if(!abc){
                        number(bytes,i*4,floating?float_bits(m[1]*sx):static_cast<unsigned>(advances[i]));
                    }else if(floating){
                        number(bytes,i*12,float_bits(m[0]*sx));
                        number(bytes,i*12+4,float_bits((m[1]-m[0]-m[2])*sx));
                        number(bytes,i*12+8,float_bits(m[2]*sx));
                    }else{
                        const double left=std::floor(m[0]*sx),right=std::ceil((m[1]-m[2])*sx);
                        const double ink=std::max(0.0,right-left),after=advances[i]-left-ink;
                        if(left<INT32_MIN || left>INT32_MAX || ink>UINT32_MAX || after<INT32_MIN || after>INT32_MAX)return fail(534);
                        number(bytes,i*12,static_cast<unsigned>(static_cast<std::int32_t>(left)));
                        number(bytes,i*12+4,static_cast<unsigned>(ink));
                        number(bytes,i*12+8,static_cast<unsigned>(static_cast<std::int32_t>(after)));
                    }
                }
                if(count)memory.write(GuestAddress{output},bytes);
                return finish(1);
            }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(8);}catch(const std::length_error&){return fail(8);}catch(const std::domain_error&){return fail(50);}catch(const std::invalid_argument&){return fail(87);}
        }
        if(name.starts_with("GetKerningPairs") || name=="GetCharWidthInfo")try{
            const double em=model.height<0?-static_cast<double>(model.height):model.height?static_cast<double>(model.height)*face->em/std::max(1,face->ascent+face->descent):13;
            const double sy=em/face->em,sx=model.width?std::abs(static_cast<double>(model.width))/std::max(1,face->average_width):sy;
            const auto u16=[](const std::vector<std::uint8_t>& table,std::size_t at)->std::optional<std::uint32_t>{if(at+2>table.size())return std::nullopt;return static_cast<std::uint32_t>(table[at])<<8|table[at+1];};
            if(name=="GetCharWidthInfo"){
                // CHARWIDTHINFO {lMaxNegA, lMaxNegC, lMinWidthD}：全部字形中最負的 A、C 寬度與最小非零前進寬度（與 GetCharABCWidths 同一換算）。
                if(!arg(1))return fail(87);const auto maxp=native_font_table(*face,0x6d617870);const auto total=u16(maxp,4).value_or(0);if(!total)return fail(50);
                std::vector<std::uint16_t> glyphs(total);std::iota(glyphs.begin(),glyphs.end(),std::uint16_t{0});const auto metrics=native_font_glyph_metrics(*face,glyphs);
                std::int64_t negative_a=0,negative_c=0,minimum=INT32_MAX;
                for(const auto& m:metrics){const auto advance=static_cast<std::int64_t>(std::round(m[1]*sx)),a=static_cast<std::int64_t>(std::floor(m[0]*sx)),right=static_cast<std::int64_t>(std::ceil((m[1]-m[2])*sx));
                    const auto b=std::max<std::int64_t>(0,right-a),c=advance-a-b;negative_a=std::min(negative_a,a);negative_c=std::min(negative_c,c);if(advance>0)minimum=std::min(minimum,advance);}
                if(minimum==INT32_MAX)minimum=0;memory.check(GuestAddress{arg(1)},12,Access::Write);
                memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(static_cast<std::int32_t>(negative_a)));memory.store(GuestAddress{arg(1)+4},32,static_cast<std::uint32_t>(static_cast<std::int32_t>(negative_c)));memory.store(GuestAddress{arg(1)+8},32,static_cast<std::uint32_t>(minimum));
                return finish(1);
            }
            // 'kern' 表：Microsoft 版本 0 與 Apple 版本 1.0 的水平 format 0 子表（略過最小值、跨串流與變體子表；override 位元取代累加）。
            const auto kern=native_font_table(*face,0x6b65726e);std::map<std::pair<std::uint16_t,std::uint16_t>,std::int32_t> pairs;
            const auto read_pairs=[&](std::size_t at,bool replace){const auto count=u16(kern,at).value_or(0);for(std::uint32_t i=0;i<count;++i){const auto p=at+8+i*6;const auto left=u16(kern,p),right=u16(kern,p+2),value=u16(kern,p+4);if(!left || !right || !value)break;
                auto& slot=pairs[{static_cast<std::uint16_t>(*left),static_cast<std::uint16_t>(*right)}];slot=(replace?0:slot)+static_cast<std::int16_t>(*value);}};
            if(const auto version=u16(kern,0);version && *version==0){
                std::size_t at=4;for(std::uint32_t table=0,tables=u16(kern,2).value_or(0);table<tables;++table){const auto length=u16(kern,at+2),coverage=u16(kern,at+4);if(!length || !coverage || *length<6)break;
                    if((*coverage>>8)==0 && (*coverage&1U) && !(*coverage&6U))read_pairs(at+6,(*coverage&8U)!=0);at+=*length;}
            }else if(version && *version==1 && u16(kern,2).value_or(1)==0){
                const auto tables=(u16(kern,4).value_or(0)<<16)|u16(kern,6).value_or(0);std::size_t at=8;
                for(std::uint32_t table=0;table<tables && table<256;++table){const auto length=(u16(kern,at).value_or(0)<<16)|u16(kern,at+2).value_or(0),coverage=u16(kern,at+4).value_or(0);if(length<8)break;
                    if((coverage&0xffU)==0 && !(coverage&0xe000U))read_pairs(at+8,false);at+=length;}
            }
            // 字形→字元碼：W 版為 UTF-16（BMP），A 版為字型字元集碼頁（單位元組或雙位元組 DBCS），取最小的字碼。
            std::vector<std::uint32_t> characters;characters.reserve(0xffe0);for(std::uint32_t c=0x20;c<0x10000;++c)if(c<0xd800 || c>0xdfff)characters.push_back(c);
            const auto glyphs=native_font_glyph_indices(*face,characters);const auto page=gdi_charset_code_page(model.charset);std::map<std::uint16_t,std::uint16_t> codes;
            for(std::size_t i=0;i<characters.size();++i){if(!glyphs[i] || codes.contains(glyphs[i]))continue;std::uint32_t code=characters[i];
                if(!wide){const std::u16string text(1,static_cast<char16_t>(code));
                    if(!page){if(code>0xff && !(code>=0xf000 && code<=0xf0ff))continue;code&=0xffU;}
                    else {const auto encoded=windows_nls_encode(text,page,true,"?",true);if(!encoded || encoded->used_default || encoded->bytes.empty() || encoded->bytes.size()>2)continue;code=encoded->bytes.size()==1?encoded->bytes[0]:(static_cast<std::uint32_t>(encoded->bytes[0])<<8|encoded->bytes[1]);}}
                codes.emplace(glyphs[i],static_cast<std::uint16_t>(code));}
            std::vector<std::tuple<std::uint16_t,std::uint16_t,std::int32_t>> out;
            for(const auto& [key,value]:pairs){const auto first=codes.find(key.first),second=codes.find(key.second);if(first==codes.end() || second==codes.end())continue;
                const auto amount=static_cast<std::int32_t>(std::lround(value*sx));if(amount)out.emplace_back(first->second,second->second,amount);}
            std::sort(out.begin(),out.end());
            if(!arg(2))return finish(static_cast<std::uint32_t>(out.size()));
            const auto count=std::min<std::size_t>(static_cast<std::uint32_t>(arg(1)),out.size());memory.check(GuestAddress{arg(2)},count*8,Access::Write);
            for(std::size_t i=0;i<count;++i){const auto& [first,second,amount]=out[i];memory.store(GuestAddress{arg(2)+i*8},16,first);memory.store(GuestAddress{arg(2)+i*8+2},16,second);memory.store(GuestAddress{arg(2)+i*8+4},32,static_cast<std::uint32_t>(amount));}
            return finish(static_cast<std::uint32_t>(count));
        }
        catch(const MemoryFault&){return fail(998);}
        if(name=="FontIsLinked"){
            // 字型連結：HKLM\...\FontLink\SystemLink 有該字面名稱的 REG_MULTI_SZ 時為已連結。
            GuestScratch scratch(*this,memory,state);const auto key=scratch.text(u"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink");
            const auto value=scratch.text(model.face.empty()?face->family:model.face),size=scratch.allocate(4);if(!key || !value || !size)return fail(8);
            const auto root=x86_?std::uint64_t{0x80000002U}:UINT64_C(0xffffffff80000002);
            return finish(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegGetValueW",{root,key,value,0x20,0,0,size}))==0?1U:0U);
        }
        if(name=="GetFontData")try{
            const auto tag=static_cast<std::uint32_t>(arg(1)),offset=static_cast<std::uint32_t>(arg(2)),capacity=static_cast<std::uint32_t>(arg(4));
            // Windows tag 為 little-endian DWORD，CoreText 使用 OpenType big-endian tag。
            const auto swapped=((tag&255U)<<24)|((tag&0xff00U)<<8)|((tag>>8)&0xff00U)|(tag>>24);
            // 分段讀取整份檔案時沿用匯出快取，不為每段複製一次。
            const auto file=tag?NativeFontBytes{}:native_font_file(*face);
            const auto table=tag?native_font_table(*face,swapped):std::vector<std::uint8_t>{};
            const std::span<const std::uint8_t> bytes=file?std::span<const std::uint8_t>(*file):std::span<const std::uint8_t>(table);
            if(bytes.empty() || offset>=bytes.size())return fail(87);
            const auto available=static_cast<std::uint32_t>(bytes.size()-offset);
            if(!arg(3) || !capacity)return finish(available);
            const auto count=std::min(capacity,available);memory.check(GuestAddress{arg(3)},count,Access::Write);memory.write(GuestAddress{arg(3)},bytes.subspan(offset,count));return finish(count);
        }catch(const MemoryFault&){return fail(998);}
        if(name.starts_with("GetTextFace"))try{
            const auto capacity=static_cast<std::int32_t>(arg(1));if(capacity<0)return fail(87);
            const auto& text=service.symbol=="NtGdiGetTextFaceW" && arg(3) && !model.face.empty() && windows_ui_font_alias(model.face)?model.face:face->family;
            if(wide){if(!arg(2))return finish(static_cast<std::uint32_t>(text.size()+1));if(!capacity)return fail(87);
                auto count=std::min(text.size(),static_cast<std::size_t>(capacity-1));if(count && text[count-1]>=0xd800 && text[count-1]<=0xdbff)--count;
                memory.check(GuestAddress{arg(2)},(count+1)*2,Access::Write);memory.write(GuestAddress{arg(2)},utf16_bytes(text.substr(0,count)));return finish(static_cast<std::uint32_t>(count+1));}
            const auto ansi=utf16_to_ansi(text);if(!arg(2))return finish(static_cast<std::uint32_t>(ansi.size()+1));if(!capacity)return fail(87);
            const auto count=ansi_prefix_length(ansi,static_cast<std::size_t>(capacity-1));
            std::vector<std::uint8_t> bytes(ansi.begin(),ansi.begin()+static_cast<std::ptrdiff_t>(count));bytes.push_back(0);memory.check(GuestAddress{arg(2)},bytes.size(),Access::Write);memory.write(GuestAddress{arg(2)},bytes);return finish(static_cast<std::uint32_t>(bytes.size()));
        }catch(const MemoryFault&){return fail(998);}
        if(name=="GetGlyphIndicesW")try{
            const auto count=static_cast<std::int32_t>(arg(2));if(count<0 || count>1048576 || (arg(4)&~UINT64_C(1)) || (count && (!arg(1) || !arg(3))))return fail(87);
            if(!count){
                if(!arg(1) && !arg(3) && !arg(4)){
                    const auto maxp=native_font_table(*face,0x6d617870U);
                    if(maxp.size()<6)return fail(13);
                    return finish((static_cast<unsigned>(maxp[4])<<8)|maxp[5]);
                }
                return native_glyph_indices?fail(87):finish(0);
            }
            memory.check(GuestAddress{arg(1)},static_cast<std::size_t>(count)*2,Access::Read);
            memory.check(GuestAddress{arg(3)},static_cast<std::size_t>(count)*2,Access::Write);
            std::vector<std::uint32_t> chars(static_cast<std::size_t>(count));for(std::size_t i=0;i<chars.size();++i)chars[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+i*2},16));
            auto glyphs=native_font_glyph_indices(*face,chars);const auto replacement=arg(4)?std::uint16_t{0xffff}:native_font_glyph_indices(*face,std::array<std::uint32_t,1>{face->default_character})[0];
            for(std::size_t i=0;i<glyphs.size();++i)memory.store(GuestAddress{arg(3)+i*2},16,glyphs[i]?glyphs[i]:replacement);return finish(static_cast<std::uint32_t>(count));
        }
        catch(const MemoryFault&){return fail(998);}
        if(name=="GetFontUnicodeRanges")try{
            std::vector<std::uint32_t> chars(65536);for(unsigned i=0;i<chars.size();++i)chars[i]=i;
            const auto glyphs=native_font_glyph_indices(*face,chars);std::vector<std::pair<std::uint16_t,std::uint16_t>> ranges;unsigned supported=0;
            for(unsigned at=0;at<glyphs.size();){if(!glyphs[at]){++at;continue;}const auto first=at;while(at<glyphs.size() && glyphs[at] && at-first<65535){++at;++supported;}ranges.emplace_back(static_cast<std::uint16_t>(first),static_cast<std::uint16_t>(at-first));}
            std::vector<std::uint8_t> bytes(16+ranges.size()*4);number(bytes,0,static_cast<std::uint32_t>(bytes.size()));number(bytes,8,supported);number(bytes,12,static_cast<std::uint32_t>(ranges.size()));
            for(std::size_t i=0;i<ranges.size();++i){number(bytes,16+i*4,ranges[i].first,2);number(bytes,18+i*4,ranges[i].second,2);}
            if(arg(1)){memory.check(GuestAddress{arg(1)},bytes.size(),Access::Write);memory.write(GuestAddress{arg(1)},bytes);}
            return finish(static_cast<std::uint32_t>(bytes.size()));
        }
        catch(const MemoryFault&){return fail(998);}
        return fail(50);
    }
    const auto enumerate=[&](std::u16string_view family,bool wide_records,std::uint8_t charset,bool extended_charset){
        if(!runtime_.network.external_io)throw HostCallFault("原生字型列舉不支援 deterministic compare");
        auto faces=native_font_faces(family);
        for(const auto& [key,handles]:gui_.file_fonts){
            if((key.second&0x20U) || handles.empty())continue;
            for(const auto& face:gui_.memory_fonts.at(handles.back()))
                if(family.empty() || family==face.family)faces.push_back(face);
        }
        const bool all_styles=!family.empty() || charset!=1;
        return enumerate_font_records(std::move(faces),wide_records,charset,all_styles,all_styles && extended_charset);
    };
    if(native_enumeration)try{
        const auto type=static_cast<std::uint32_t>(arg(1)),length=static_cast<std::uint32_t>(arg(3));
        const auto charset=static_cast<std::uint32_t>(arg(5));
        const auto count=arg(6),output=arg(7);
        if(type<1 || type>3 || length>32 || (length && !arg(4)) || charset>255 ||
           !valid_charset(static_cast<std::uint8_t>(charset)) || !count){last_error_=87;return finish(0);}
        auto family=length?read_utf16_counted(memory,GuestAddress{arg(4)},length):std::u16string{};
        const auto terminator=family.find(u'\0');
        if(terminator!=family.npos)family.resize(terminator);
        memory.check(GuestAddress{count},4,Access::Write);
        const auto capacity=output?memory.load(GuestAddress{count},32):0;
        const auto records=enumerate(family,true,static_cast<std::uint8_t>(charset),type==3);
        // ENUMFONTDATAW 以前置大小及相對位移定位 NTMW_INTERNAL。
        // 已列舉的具體字面沒有可變軸值，DESIGNVECTOR 只需兩個 DWORD 標頭欄位。
        constexpr std::size_t header=12,logical_size=348,design_header=8,metric_diff=8,metric_size=100;
        constexpr auto metrics_offset=header+logical_size+design_header,record_size=metrics_offset+metric_diff+metric_size;
        if(records.size()>UINT32_MAX/record_size){last_error_=534;return finish(0);}
        const auto required=static_cast<std::uint32_t>(records.size()*record_size);
        if(output && capacity<required){
            memory.store(GuestAddress{count},32,required);
            last_error_=122;
            return finish(0);
        }
        if(output && required){
            std::vector<std::uint8_t> bytes(required);
            std::size_t at=0;
            for(const auto& entry:records){
                number(bytes,at,record_size);
                number(bytes,at+4,metrics_offset);
                number(bytes,at+8,entry.type);
                std::memcpy(bytes.data()+at+header,entry.logical.data(),logical_size);
                for(std::size_t i=0;i<4;++i){
                    const auto ch=44+i*2;
                    bytes[at+metrics_offset+4+i]=entry.metrics[ch+1]?255:entry.metrics[ch];
                }
                std::memcpy(bytes.data()+at+metrics_offset+metric_diff,entry.metrics.data(),metric_size);
                at+=record_size;
            }
            memory.write(GuestAddress{output},bytes);
        }
        memory.store(GuestAddress{count},32,required);
        return finish(1);
    }catch(const MemoryFault&){last_error_=998;return finish(0);}
     catch(const std::bad_alloc&){last_error_=8;return finish(0);}
    if(!arg(2) || (extended && (!arg(1) || static_cast<std::uint32_t>(arg(4))))){last_error_=87;return finish(0);}
    std::uint8_t charset=1;std::u16string family;
    if(extended){memory.check(GuestAddress{arg(1)},wide?92:60,Access::Read);charset=static_cast<std::uint8_t>(memory.load(GuestAddress{arg(1)+23},8));if(memory.load(GuestAddress{arg(1)+27},8) || !valid_charset(charset)){last_error_=87;return finish(0);}}
    if(arg(1)){const auto pointer=arg(1)+(extended?28U:0U);std::string narrow;bool terminated=false;
        for(unsigned i=0;i<32;++i){const auto value=memory.load(GuestAddress{pointer+i*(wide?2U:1U)},wide?16:8);if(!value){terminated=true;break;}if(wide)family.push_back(static_cast<char16_t>(value));else narrow.push_back(static_cast<char>(value));}
        if(!terminated){last_error_=87;return finish(0);}if(!wide)family=ansi_to_utf16_lossy(narrow);}
    if(!handles(GuestAddress{arg(2)}))memory.check(GuestAddress{arg(2)},1,Access::Execute);
    FontEnumeration operation;operation.callback=arg(2);operation.parameter=arg(3);operation.thread=threads_.current;
    try{
        operation.records=enumerate(family,wide,charset,true);
        if(operation.records.empty())return finish(0);
        operation.logical=allocate_gui_scratch(memory,operation.scratch,{},348);operation.metrics=allocate_gui_scratch(memory,operation.scratch,{},100);
    }catch(const std::bad_alloc&){release_gui_scratch(memory,state,operation.scratch);last_error_=8;return finish(0);}catch(...){release_gui_scratch(memory,state,operation.scratch);throw;}
    const auto token=operation.logical;
    try{font_enumerations_.emplace(token,std::move(operation));}
    catch(const std::bad_alloc&){release_gui_scratch(memory,state,operation.scratch);last_error_=8;return finish(0);}
    try{return advance_font_enumeration(state,memory,token);}
    catch(const std::bad_alloc&){discard_font_enumeration(token,memory,state);last_error_=8;return finish(0);}
    catch(...){discard_font_enumeration(token,memory,state);throw;}
}
std::optional<std::uint32_t> WindowsServices::advance_font_enumeration(GuestState& state,GuestMemory& memory,std::uint64_t token){
    const auto& operation=font_enumerations_.at(token);const auto& item=operation.records.at(operation.index);
    memory.write(GuestAddress{operation.logical},item.logical);memory.write(GuestAddress{operation.metrics},item.metrics);
    start_callbacks(state,memory,{{operation.callback,{operation.logical,operation.metrics,item.type,operation.parameter}}},Continuation::FontEnumeration,token);return std::nullopt;
}
void WindowsServices::discard_font_enumeration(std::uint64_t token,GuestMemory& memory,const GuestState& state){
    const auto found=font_enumerations_.find(token);if(found==font_enumerations_.end())return;
    release_gui_scratch(memory,state,found->second.scratch);font_enumerations_.erase(found);
}
std::optional<std::uint32_t> WindowsServices::resume_font_enumeration(GuestState& state,GuestMemory& memory,const CallbackFrame& frame,std::uint64_t result){
    auto& operation=font_enumerations_.at(frame.value);const auto value=static_cast<std::uint32_t>(result);
    if(!value || ++operation.index==operation.records.size()){discard_font_enumeration(frame.value,memory,state);complete_call(state,memory,value);return std::nullopt;}
    try{return advance_font_enumeration(state,memory,frame.value);}
    catch(const std::bad_alloc&){discard_font_enumeration(frame.value,memory,state);last_error_=8;complete_call(state,memory,0);return std::nullopt;}
    catch(...){discard_font_enumeration(frame.value,memory,state);throw;}
}
}
