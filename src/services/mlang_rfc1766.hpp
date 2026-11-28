#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unicode/uloc.h>

namespace x64arm::mlang {

// MLang 對英語、阿拉伯語及中文保留獨立的中性標籤，其預設地區也須帶國別。
inline bool separate_default_region(std::uint32_t language){
    return language==0x09 || language==0x01 || language==0x04;
}

inline std::string rfc1766_tag(std::uint32_t lcid){
    if(!lcid || lcid>0xfffff)return {};
    if(lcid==0x7f)return "iv";
    char locale[ULOC_FULLNAME_CAPACITY]{};
    UErrorCode error=U_ZERO_ERROR;
    uloc_getLocaleForLCID(lcid,locale,sizeof(locale),&error);
    // ICU 可能把未知的子語言退回中性語言，不可為這些 LCID 建立標籤。
    if(U_FAILURE(error) || uloc_getLCID(locale)!=lcid)return {};
    char language[ULOC_LANG_CAPACITY]{},country[ULOC_COUNTRY_CAPACITY]{};
    uloc_getLanguage(locale,language,sizeof(language),&error);
    uloc_getCountry(locale,country,sizeof(country),&error);
    if(U_FAILURE(error) || !*language)return {};
    std::string tag(language);
    const auto sublanguage=(lcid&0xffff)>>10;
    if(*country && (sublanguage>1 || (sublanguage==1 && separate_default_region(lcid&0x3ff)))){
        const std::string region(country);
        // RFC1766INFO 的固定欄位有六個字元，含結尾 NUL。
        if(tag.size()+1+region.size()<6){
            tag+='-';
            for(char c:region)tag+=c>='A' && c<='Z'?static_cast<char>(c-'A'+'a'):c;
        }
    }
    return tag;
}

struct LanguageMatch {std::uint32_t lcid; bool exact;};

inline std::optional<LanguageMatch> rfc1766_lcid(std::string tag){
    std::size_t part=0;
    for(char& c:tag){
        if(c=='-'){
            if(!part)return {};
            part=0;
        }else{
            if(c>='A' && c<='Z')c=static_cast<char>(c-'A'+'a');
            if(c<'a' || c>'z' || ++part>8)return {};
        }
    }
    if(!part)return {};
    const auto separator=tag.find('-');
    const auto language=tag.substr(0,separator);
    if(separator!=tag.npos){
        // 部分地區有正式 LCID，但該語言本身沒有中性 LCID。
        char locale[ULOC_FULLNAME_CAPACITY]{};
        UErrorCode error=U_ZERO_ERROR;
        std::int32_t consumed=0;
        uloc_forLanguageTag(tag.c_str(),locale,sizeof(locale),&consumed,&error);
        if(U_SUCCESS(error) && static_cast<std::size_t>(consumed)==tag.size()){
            const auto regional=uloc_getLCID(locale);
            if(regional && rfc1766_tag(regional)==tag)return LanguageMatch{regional,true};
        }
    }
    if(language=="iv")return LanguageMatch{0x7f,tag==language};
    const auto primary=uloc_getLCID(language.c_str())&0x3ffU;
    if(!primary)return {};
    // 同一主語言可包含多種 script 與地區。用正向轉換逐一核對，避免 ICU
    // 對未知地區的回退被誤判成精確命中。預設地區的優先順序高於中性 LCID。
    std::optional<LanguageMatch> fallback;
    for(unsigned i=0;i<64;++i){
        const unsigned sublanguage=i<2?1-i:i;
        const auto candidate=(sublanguage<<10)|primary;
        const auto candidate_tag=rfc1766_tag(candidate);
        if(candidate_tag==tag)return LanguageMatch{candidate,true};
        if(!fallback && candidate_tag==language)fallback=LanguageMatch{candidate,false};
    }
    return fallback;
}

}
