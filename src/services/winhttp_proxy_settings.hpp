#pragma once
#include "http_proxy_configuration.hpp"
#include "registry_text_view.hpp"
#include "x64arm/unicode.hpp"
#include <array>
#include <optional>
#include <span>

namespace x64arm::http_proxy {
using Values = std::map<std::u16string,RegistryValue>;
enum TextField { Connection, Proxy, Bypass, Script, Secondary, LastKnown };
using NetworkKey = std::array<std::uint8_t,128>;
struct Settings {
    std::uint32_t flags{1},version{},discovery{},reload{};
    std::uint64_t detected_at{};
    std::array<std::u16string,6> text;
    std::vector<std::uint32_t> addresses;
    std::vector<NetworkKey> keys;
};
struct SettingsAbi {
    unsigned size, discovery, reload, detected_at, address_count, addresses, key_count, keys;
    std::array<unsigned,6> text;
};
inline constexpr SettingsAbi settings_abi(bool x86){
    return x86 ? SettingsAbi{68,32,40,44,52,56,60,64,{12,16,20,24,28,36}}
               : SettingsAbi{112,56,72,76,84,88,96,104,{16,24,32,40,48,64}};
}

inline constexpr std::u16string_view connection_prefix=u"winhttpsettings:";
inline constexpr std::uint32_t settings_extension=0x31504357U;
inline std::u16string settings_value(std::u16string_view connection){
    return connection.empty()?std::u16string(value_name):std::u16string(connection_prefix)+registry_text_fold(std::u16string(connection));
}
inline std::uint32_t settings_word(std::span<const std::uint8_t> bytes,unsigned offset){
    std::uint32_t word=0;
    for(unsigned i=0;i<4;++i)word|=std::uint32_t{bytes[offset+i]}<<(8*i);
    return word;
}
inline std::uint32_t settings_version(const Values& values){
    std::uint32_t version=0;
    for(const auto& [name,value]:values){
        if((name==value_name || name.starts_with(connection_prefix)) && value.type==3 &&
           value.bytes.size()>=20 && settings_word(value.bytes,0)==0x18)
            version=std::max(version,settings_word(value.bytes,4));
    }
    return version;
}
inline std::string legacy_proxy_text(std::u16string_view text){
    std::string ascii;
    ascii.reserve(text.size());
    for(const auto c:text){if(c>127 || c==u'\r' || c==u'\n')throw Error{87};ascii.push_back(static_cast<char>(c));}
    return ascii;
}
inline std::vector<std::uint8_t> encode_settings(const Settings& settings,bool extended){
    // 舊 WinHTTP 讀取器只使用相同的標頭、Proxy 及 Bypass 欄位。
    auto bytes=encode({legacy_proxy_text(settings.text[Proxy]),legacy_proxy_text(settings.text[Bypass])},(settings.flags&2)!=0);
    for(unsigned i=0;i<4;++i){
        bytes[4+i]=static_cast<std::uint8_t>(settings.version>>(8*i));
        bytes[8+i]=static_cast<std::uint8_t>(settings.flags>>(8*i));
    }
    if(!extended)return bytes;
    const auto word=[&](std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
    word(settings_extension);word(settings.discovery);word(settings.reload);
    word(static_cast<std::uint32_t>(settings.detected_at));word(static_cast<std::uint32_t>(settings.detected_at>>32));
    for(const auto field:{Connection,Script,Secondary,LastKnown}){
        const auto& text=settings.text[field];word(static_cast<std::uint32_t>(text.size()));
        for(const auto c:text){bytes.push_back(static_cast<std::uint8_t>(c));bytes.push_back(static_cast<std::uint8_t>(c>>8));}
    }
    word(static_cast<std::uint32_t>(settings.addresses.size()));for(const auto value:settings.addresses)word(value);
    word(static_cast<std::uint32_t>(settings.keys.size()));
    for(const auto& key:settings.keys)bytes.insert(bytes.end(),key.begin(),key.end());
    return bytes;
}
inline std::optional<Settings> decode_settings(const Values& values,std::u16string_view name){
    const auto it=values.find(std::u16string(name));if(it==values.end())return {};
    const auto bytes=std::span<const std::uint8_t>(it->second.bytes);
    if(it->second.type!=3 || bytes.size()<20 || settings_word(bytes,0)!=0x18)throw Error{13};
    auto rest=bytes.subspan(12);
    const auto slice=[&](std::size_t size){
        if(size>rest.size())throw Error{13};
        const auto value=rest.first(size);rest=rest.subspan(size);return value;
    };
    const auto word=[&]{return settings_word(slice(4),0);};
    Settings settings;
    settings.version=settings_word(bytes,4);settings.flags=settings_word(bytes,8);
    for(const auto field:{Proxy,Bypass}){
        const auto raw=slice(word());
        for(const auto c:raw){if(!c || c>127)throw Error{13};settings.text[field].push_back(static_cast<char16_t>(c));}
    }
    if(rest.size()<4 || settings_word(rest,0)!=settings_extension)return settings;
    (void)word();settings.discovery=word();settings.reload=word();
    settings.detected_at=word();settings.detected_at|=std::uint64_t{word()}<<32;
    for(const auto field:{Connection,Script,Secondary,LastKnown}){
        const auto raw=slice(std::uint64_t{word()}*2);
        for(std::size_t i=0;i<raw.size();i+=2){
            const auto c=static_cast<char16_t>(raw[i]|(std::uint16_t{raw[i+1]}<<8));if(!c)throw Error{13};
            settings.text[field].push_back(c);
        }
    }
    const auto addresses=slice(std::uint64_t{word()}*4);
    for(unsigned i=0;i<addresses.size();i+=4)settings.addresses.push_back(settings_word(addresses,i));
    const auto keys=slice(std::uint64_t{word()}*NetworkKey{}.size());
    settings.keys.resize(keys.size()/NetworkKey{}.size());
    for(std::size_t i=0;i<settings.keys.size();++i){
        const auto item=keys.subspan(i*NetworkKey{}.size(),NetworkKey{}.size());
        std::copy(item.begin(),item.end(),settings.keys[i].begin());
    }
    if(!rest.empty())throw Error{13};
    return settings;
}
}
