#pragma once

#include "ansi_codepage.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/wintrust.hpp"
#include <algorithm>
#include <charconv>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace x64arm::catalog_definition {
inline std::u16string_view trim(std::u16string_view text){
    constexpr std::u16string_view whitespace=u" \t\r\n";
    const auto start=text.find_first_not_of(whitespace);
    if(start==text.npos)return {};
    return text.substr(start,text.find_last_not_of(whitespace)-start+1);
}
inline std::u16string_view unquote(std::u16string_view text){
    return text.size()>=2 && text.front()==u'"' && text.back()==u'"'?text.substr(1,text.size()-2):text;
}
inline std::u16string fold(std::u16string_view text){
    std::u16string key(text);
    for(auto& c:key)if(c>=u'A' && c<=u'Z')c+=u'a'-u'A';
    return key;
}
inline std::optional<std::uint32_t> number(std::u16string_view text){
    auto value=utf16_to_utf8(trim(text));
    const bool hex=value.starts_with("0x") || value.starts_with("0X");
    const auto end=value.data()+value.size();
    std::uint32_t result{};
    const auto parsed=std::from_chars(value.data()+(hex?2:0),end,result,hex?16:10);
    if(parsed.ec==std::errc{} && parsed.ptr==end)return result;
    return std::nullopt;
}
struct Input {
    CatalogDefinition definition;
    std::u16string name,result_directory;
    std::uint32_t version{0x100},encoding{0x10001},flags{1};
    bool has_header{},explicit_hash{};
    std::u16string invalid_header;
};
inline bool digits(std::u16string_view suffix){
    return !suffix.empty() && std::ranges::all_of(suffix,[](char16_t c){return c>=u'0' && c<=u'9';});
}
inline Input parse(std::span<const std::uint8_t> bytes){
    Input input;
    input.definition.size=static_cast<std::uint32_t>(bytes.size());
    const bool little=bytes.size()>=2 && bytes[0]==0xff && bytes[1]==0xfe;
    const bool big=bytes.size()>=2 && bytes[0]==0xfe && bytes[1]==0xff;
    const bool utf8=bytes.size()>=3 && bytes[0]==0xef && bytes[1]==0xbb && bytes[2]==0xbf;
    const unsigned width=little || big?2:1;
    const auto code=[&](std::size_t at)->char16_t{
        if(width==1)return bytes[at];
        return static_cast<char16_t>(little?bytes[at]|(bytes[at+1]<<8):(bytes[at]<<8)|bytes[at+1]);
    };
    enum class Section {Other,Header,Files};
    Section section=Section::Other;
    std::vector<std::pair<std::u16string,CatalogDefinitionLine>> files;
    for(std::size_t at=width==2?2:utf8?3:0;at+width<=bytes.size();){
        const auto start=at;
        while(at+width<=bytes.size() && code(at)!=u'\n')at+=width;
        std::u16string line;
        if(width==2){for(auto pos=start;pos<at;pos+=width)line.push_back(code(pos));}
        else {
            const std::string_view encoded(reinterpret_cast<const char*>(bytes.data()+start),at-start);
            line=utf8?utf8_to_utf16_lossy(encoded):ansi_to_utf16_lossy(encoded);
        }
        if(at+width<=bytes.size())at+=width;
        auto text=trim(line);
        if(text.empty() || text.front()==u';' || text.front()==u'#')continue;
        if(text.front()==u'[' && text.back()==u']'){
            const auto name=fold(trim(text.substr(1,text.size()-2)));
            section=name==u"catalogheader"?Section::Header:name==u"catalogfiles"?Section::Files:Section::Other;
            input.has_header|=section==Section::Header;
            continue;
        }
        const auto equals=text.find(u'=');
        auto key=fold(trim(text.substr(0,equals)));
        auto value=equals==text.npos?std::u16string_view{}:trim(text.substr(equals+1));
        CatalogDefinitionLine row{std::u16string(text),std::u16string(value),static_cast<std::uint32_t>(start),static_cast<std::uint32_t>(at)};
        if(section==Section::Files){files.emplace_back(std::move(key),std::move(row));continue;}
        if(section!=Section::Header)continue;
        if(key==u"name")input.name=unquote(value);
        else if(key==u"resultdir")input.result_directory=unquote(value);
        else if(key==u"publicversion" || key==u"catalogversion"){
            const auto version=number(value);
            if(version==1 || version==0x100)input.version=0x100;
            else if(version==2 || version==0x200)input.version=0x200;
            else input.invalid_header=row.text;
        }else if(key==u"encodingtype"){
            const auto encoding=number(value);
            if(encoding)input.encoding=*encoding;
            else input.invalid_header=row.text;
        }else if(key==u"hashalgorithms"){
            const auto hash=fold(value);
            if(hash==u"sha256" || hash==u"sha1"){input.explicit_hash=true;input.definition.sha256=hash==u"sha256";}
            else input.invalid_header=row.text;
        }else if(key==u"pagehashes"){
            const auto page=fold(value);
            if(page==u"true" || page==u"false")input.flags|=page==u"true"?0x20000U:0x10000U;
            else input.invalid_header=row.text;
        }else if(key.starts_with(u"catattr") && digits(std::u16string_view(key).substr(7)))input.definition.attributes.push_back(std::move(row));
    }
    if(!input.explicit_hash)input.definition.sha256=input.version==0x200;
    std::unordered_set<std::u16string> all;
    for(const auto& [key,row]:files){(void)row;all.insert(key);}
    const auto qualifier=[&](std::u16string_view key){
        auto pos=key.rfind(u"attr");
        if(key.ends_with(u"altsipid"))pos=key.size()-8;
        else if(pos==key.npos || !digits(key.substr(pos+4)))return key.npos;
        return all.contains(std::u16string(key.substr(0,pos)))?pos:key.npos;
    };
    std::unordered_map<std::u16string,std::size_t> members;
    for(auto& [key,row]:files){
        if(qualifier(key)!=key.npos)continue;
        const auto [found,inserted]=members.emplace(key,input.definition.members.size());
        auto tag=trim(std::u16string_view(row.text).substr(0,row.text.find(u'=')));
        CatalogDefinitionMember member;
        member.tag=unquote(tag);member.line=std::move(row);member.duplicate=!inserted;
        input.definition.members.push_back(std::move(member));
    }
    for(auto& [key,row]:files){
        const auto pos=qualifier(key);
        if(pos==key.npos)continue;
        const auto found=members.find(key.substr(0,pos));
        if(found==members.end())continue;
        auto& member=input.definition.members[found->second];
        if(key.ends_with(u"altsipid"))member.subject=std::move(row.value);
        else member.attributes.push_back(std::move(row));
    }
    return input;
}
}
