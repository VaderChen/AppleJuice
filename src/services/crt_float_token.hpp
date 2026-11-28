#pragma once
#include "x64arm/memory.hpp"
#include "windows_locale_data.hpp"
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace x64arm::crt_float {
// 以客體映射的可讀前綴向前掃描。第一個分隔符可位於頁尾，無需讀取後方字串。
class Reader {
    const GuestMemory& memory_;
    const unsigned width_;
    std::span<const std::uint8_t> window_;
    std::uint64_t start_{};
public:
    Reader(const GuestMemory& memory,unsigned width):memory_(memory),width_(width){}
    unsigned at(std::uint64_t address){
        if(address<start_ || address-start_>=window_.size() || window_.size()-(address-start_)<width_){
            start_=address;window_=memory_.readable_prefix(GuestAddress{address},256);
            if(window_.size()<width_)return static_cast<unsigned>(memory_.load(GuestAddress{address},static_cast<std::uint8_t>(width_*8)));
        }
        const auto* p=window_.data()+(address-start_);
        return width_==1?p[0]:p[0]|(static_cast<unsigned>(p[1])<<8);
    }
};
struct Token {std::string text;std::uint64_t end;};
inline Token read_token(const GuestMemory& memory,std::uint64_t source,unsigned width,const CrtLocaleObject& locale,bool modern){
    Reader reader(memory,width);
    auto pos=source;
    unsigned c=reader.at(pos);
    const auto advance=[&]{pos+=width;c=reader.at(pos);};
    unsigned radix='.';
    if(locale.categories[4].codepage){
        const auto separator=windows_crt_numeric(locale.categories[4]).decimal;
        if(width==2 && !separator.empty())radix=separator.front();
        if(width==1)if(const auto text=windows_crt_encode(separator,locale.categories[4].codepage);text && !text->empty())radix=text->front();
    }
    const auto space=[&](unsigned unit){
        if(unit<128)return unit==' ' || (unit>=9 && unit<=13);
        if(width==2)return (windows_nls_character_type(static_cast<char16_t>(unit),1)&8)!=0;
        const auto& category=locale.categories[2];
        return category.codepage && (windows_crt_character_table(category).masks[unit+1]&8);
    };
    while(space(c))advance();
    std::string token;
    if(c=='+' || c=='-'){token.push_back(static_cast<char>(c));advance();}
    const auto lower=[](unsigned c){return c>='A' && c<='Z'?c+32:c;};
    if(modern && (lower(c)=='i' || lower(c)=='n')){
        const auto word=[&](std::string_view wanted){
            for(std::size_t i=0;i<wanted.size();++i)if(lower(reader.at(pos+i*width))!=static_cast<unsigned>(wanted[i]))return false;
            pos+=wanted.size()*width;return true;
        };
        if(lower(c)=='i' && word("inf")){
            (void)word("inity");token+="inf";return {std::move(token),pos};
        }
        if(lower(c)=='n' && word("nan")){
            token+="nan";
            if(reader.at(pos)=='('){
                const auto start=pos;pos+=width;
                for(;;pos+=width){
                    const auto v=lower(reader.at(pos));
                    if(v==')'){
                        const auto length=(pos-start)/width-1;
                        const auto payload=[&](std::string_view kind){
                            if(length!=kind.size())return false;
                            for(std::size_t i=0;i<length;++i)
                                if(lower(reader.at(start+(i+1)*width))!=static_cast<unsigned>(kind[i]))return false;
                            return true;
                        };
                        if(payload("snan"))token+="(snan)";
                        else if(payload("ind"))token+="(ind)";
                        pos+=width;break;
                    }
                    if(!(v>='a' && v<='z') && !(v>='0' && v<='9') && v!='_'){pos=start;break;}
                }
            }
            return {std::move(token),pos};
        }
        return {{},source};
    }
    const auto prefix=pos;
    const bool hex=modern && c=='0' && lower(reader.at(pos+width))=='x';
    if(hex){token+="0x";pos+=2*width;c=reader.at(pos);}
    const auto digits=[&]{
        const auto first=pos;
        while((c>='0' && c<='9') || (hex && lower(c)>='a' && lower(c)<='f')){
            token.push_back(static_cast<char>(c));advance();
        }
        return pos!=first;
    };
    const bool whole=digits();
    bool fraction=false;
    if(c==radix){token.push_back('.');advance();fraction=digits();}
    if(!whole && !fraction){
        if(hex){token.resize(token.find('0')+1);return {std::move(token),prefix+width};}
        return {{},source};
    }
    auto end=pos;
    if(hex?lower(c)=='p':(lower(c)=='e' || (!modern && lower(c)=='d'))){
        const auto mantissa=token.size();
        token.push_back(hex?'p':'e');advance();
        if(c=='+' || c=='-'){token.push_back(static_cast<char>(c));advance();}
        const auto start=pos;
        while(c>='0' && c<='9'){token.push_back(static_cast<char>(c));advance();}
        if(pos!=start)end=pos;else token.resize(mantissa);
    }
    return {std::move(token),end};
}
}
