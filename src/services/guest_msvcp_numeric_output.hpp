#pragma once
#include "msvcp_ios_access.hpp"
namespace {
extern "C" __declspec(dllimport) int __cdecl WithOutputGrouping(unsigned,unsigned,void*,void*,bool);
extern "C" __declspec(dllimport) int __cdecl WithOutputStorage(void*,FieldSize,bool);

struct NumericOutput {
    alignas(void*) unsigned char grouping[40];
    unsigned version,kind,fill;
    const TimeConversion* conversion;
    unsigned char* ios;
    // VC8 外層迭代器多出的容器指標在傳回呼叫端時原樣保留。
    NumDest dest;
    x64arm::msvcp_ios::Layout layout() const {return {sizeof(void*),version};}
    unsigned flags() const {return *reinterpret_cast<const unsigned*>(ios+layout().flags());}
    long long width() const {
        auto at=ios+layout().width();
        return layout().count_bytes()==4?*reinterpret_cast<int*>(at):*reinterpret_cast<long long*>(at);
    }
    void reset_width() {
        auto at=ios+layout().width();
        if(layout().count_bytes()==4)*reinterpret_cast<int*>(at)=0;
        else *reinterpret_cast<long long*>(at)=0;
    }
};

static FacetObject* output_punct(NumericOutput& f,bool decimal=false){
    auto ver=f.version;
    FacetObject* imp;
    if(ver>=100)imp=stream_locimp(ver,f.ios);
    else{
        auto loc_at=f.layout().locale();
        auto loc=ver==60?reinterpret_cast<FacetObject**>(f.ios+loc_at):*reinterpret_cast<FacetObject***>(f.ios+loc_at);
        imp=*loc;
    }
    _lock_locales();
    auto punct=LookupFieldPunct(ver,f.kind,imp,decimal);
    _unlock_locales();
    if(ver>=100)release_stream_locimp(ver,imp);
    if(punct==1)ThrowFieldBadCast();
    return reinterpret_cast<FacetObject*>(punct);
}
template<class Unit> static auto numeric_writer(unsigned ver){
    if constexpr(sizeof(Unit)==1)return ver==60?npstream60d:ver<100?npstream90d:ver==100?npstream100d:npstream140d;
    else return ver==60?npstream60w:ver<100?npstream90w:ver==100?npstream100w:npstream140w;
}
template<class Unit> static Unit output_byte(const NumericOutput& f,char c){
    if constexpr(sizeof(Unit)==1)return static_cast<unsigned char>(c);
    if(f.version<=70)return time_current_btowc(static_cast<int>(c));
    return time_legacy_wide(*f.conversion,c);
}
template<class Visit> static FieldSize walk_numeric_groups(FieldSize edge,FieldSize prefix,const signed char* groups,
        FieldSize length,Visit visit){
    FieldSize index=0,count=0;
    while(index<length && groups[index]>0 && groups[index]!=127 && edge>prefix && static_cast<unsigned>(groups[index])<edge-prefix){
        const auto next=edge-static_cast<unsigned>(groups[index]);
        visit(edge,next);edge=next;++count;
        if(index+1<length && groups[index+1]>0)++index;
    }
    return count;
}
template<class Unit> static FieldSize insert_groups(Unit* data,FieldSize count,FieldSize boundary,FieldSize prefix,Unit separator,
        const signed char* groups,FieldSize length,bool terminated){
    // 先計算組數，再由右往左移動各組；不另行配置，也不重複搬動長欄位。
    const auto separators=walk_numeric_groups(boundary,prefix,groups,length,[](FieldSize,FieldSize){});
    if(!separators)return count;
    const auto size=count+separators;
    if(terminated)data[size]=data[count];
    auto out=size;
    for(auto i=count;i>boundary;)data[--out]=data[--i];
    walk_numeric_groups(boundary,prefix,groups,length,[&](FieldSize edge,FieldSize next){
        while(edge>next)data[--out]=data[--edge];
        data[--out]=separator;
    });
    return size;
}
inline FieldSize output_padding(const NumericOutput& f,FieldSize count){
    const auto width=f.width();
    return width>0 && static_cast<FieldSize>(width)>count?static_cast<FieldSize>(width)-count:0;
}
template<class Unit> static Unit punctuation_unit(FacetObject* punct,unsigned slot,Unit fallback){
    using Method=Unit (MEMBER *)(FacetObject*);
    return punct?reinterpret_cast<Method>((*punct)[slot])(punct):fallback;
}
}
