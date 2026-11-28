#pragma once
#include <array>
#include <string_view>

namespace x64arm::msvcp_ctype_lifetime {
using std::string_view;
enum class Kind : unsigned { Base, Char, Short, Wide };
enum class Op { Category, Info, Construct, Named, Closure, Init, Tidy, Destroy, Term, Classic };
struct Entry {
    Op op;
    Kind kind;
    string_view win32,win64;
    unsigned first,last,args;
    bool member;
};
#define CTYPE_ENTRY(op,kind,prefix,type,x86,x64,min,max,args,member) \
    {Op::op,Kind::kind,prefix type "@std@@" x86,prefix type "@std@@" x64,min,max,args,member}
#define CTYPE_OBJECT(kind,type,min) \
    CTYPE_ENTRY(Closure,kind,"??_F",type,"QAEXXZ","QEAAXXZ",min,100,0,true), \
    CTYPE_ENTRY(Info,kind,"??0",type,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z",min,100,2,true), \
    CTYPE_ENTRY(Init,kind,"?_Init@",type,"IAEXABV_Locinfo@2@@Z","IEAAXAEBV_Locinfo@2@@Z",min,100,1,true), \
    CTYPE_ENTRY(Destroy,kind,"??1",type,"MAE@XZ","MEAA@XZ",70,100,0,true), \
    CTYPE_ENTRY(Category,kind,"?_Getcat@",type,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z",70,80,1,false), \
    CTYPE_ENTRY(Category,kind,"?_Getcat@",type,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",90,100,2,false)
inline constexpr Entry entries[]{
    CTYPE_OBJECT(Char,"?$ctype@D",60),CTYPE_OBJECT(Short,"?$ctype@G",60),CTYPE_OBJECT(Wide,"?$ctype@_W",70),
    CTYPE_ENTRY(Destroy,Char,"??1","?$ctype@D","UAE@XZ","UEAA@XZ",60,60,0,true),
    CTYPE_ENTRY(Destroy,Short,"??1","?$ctype@G","UAE@XZ","UEAA@XZ",60,60,0,true),
    CTYPE_ENTRY(Category,Char,"?_Getcat@","?$ctype@D","SAIXZ","SA_KXZ",60,60,0,false),
    CTYPE_ENTRY(Category,Short,"?_Getcat@","?$ctype@G","SAIXZ","SA_KXZ",60,60,0,false),
    CTYPE_ENTRY(Construct,Char,"??0","?$ctype@D","QAE@PBF_NI@Z","QEAA@PEBF_N_K@Z",60,100,3,true),
    CTYPE_ENTRY(Construct,Short,"??0","?$ctype@G","QAE@I@Z","QEAA@_K@Z",60,100,1,true),
    CTYPE_ENTRY(Construct,Wide,"??0","?$ctype@_W","QAE@I@Z","QEAA@_K@Z",70,100,1,true),
    CTYPE_ENTRY(Named,Short,"??0","?$ctype@G","IAE@PBDI@Z","IEAA@PEBD_K@Z",80,90,2,true),
    CTYPE_ENTRY(Tidy,Char,"?_Tidy@","?$ctype@D","IAEXXZ","IEAAXXZ",70,100,0,true),
    CTYPE_ENTRY(Term,Char,"?_Term@","?$ctype@D","KAXXZ","KAXXZ",60,60,0,false),
    CTYPE_ENTRY(Classic,Char,"?classic_table@","?$ctype@D","KAPBFXZ","KAPEBFXZ",60,60,0,false),
    CTYPE_ENTRY(Construct,Base,"??0","ctype_base","QAE@I@Z","QEAA@_K@Z",60,100,1,true),
    CTYPE_ENTRY(Closure,Base,"??_F","ctype_base","QAEXXZ","QEAAXXZ",60,100,0,true),
    CTYPE_ENTRY(Destroy,Base,"??1","ctype_base","UAE@XZ","UEAA@XZ",60,100,0,true)
};
#undef CTYPE_OBJECT
#undef CTYPE_ENTRY
inline constexpr std::array<string_view,4> tables{"??_7ctype_base@std@@6B@","??_7?$ctype@D@std@@6B@","??_7?$ctype@G@std@@6B@","??_7?$ctype@_W@std@@6B@"};
inline constexpr std::array<string_view,2> cltab{"?_Cltab@?$ctype@D@std@@0PBFB","?_Cltab@?$ctype@D@std@@0PEBFEB"};
inline constexpr string_view deleters[4][2]{
    {"internal-msvcp-ctype-base32","internal-msvcp-ctype-base64"},{"internal-msvcp-ctype-byte32","internal-msvcp-ctype-byte64"},
    {"internal-msvcp-ctype-short32","internal-msvcp-ctype-short64"},{"internal-msvcp-ctype-wide32","internal-msvcp-ctype-wide64"}};
inline constexpr int deletion(string_view family,bool win32){
    if(!family.starts_with("internal-msvcp-ctype-"))return -1;
    for(unsigned i=0;i<tables.size();++i)if(family==deleters[i][!win32])return static_cast<int>(i);
    return -1;
}
inline constexpr const Entry* find(unsigned ver,string_view name,bool win32){
    if(ver<60 || ver>100 || !name.starts_with('?') || name.find("ctype")==name.npos)return nullptr;
    for(const auto& e:entries)if(ver>=e.first && ver<=e.last && name==(win32?e.win32:e.win64))return &e;
    return nullptr;
}
inline constexpr const Entry* modern_member(unsigned ver,string_view name,bool win32){
    if(ver!=110 && ver!=120 && ver!=140)return nullptr;
    const auto* entry=find(100,name,win32);
    return entry && entry->op!=Op::Category?entry:nullptr;
}
inline constexpr bool wide(Kind kind){return kind==Kind::Wide || kind==Kind::Short;}
inline constexpr unsigned kinds(unsigned ver){return ver==60?3:4;}
inline constexpr unsigned slots(unsigned ver,Kind kind){
    if(ver>=110)return kind==Kind::Base?3:11+4*wide(kind);
    if(kind==Kind::Base)return 1;
    if(ver==60 && kind==Kind::Char)return 5;
    return 9+4*wide(kind)+2*(ver==80 || ver==90);
}
template<class Mem,class Release>
void tidy_modern(const Mem& mem,typename Mem::Word facet,unsigned p,typename Mem::Word classic_mask,Release release){
    const auto table_at=facet+3*p,flag=table_at+p,name=flag+p;
    const auto table=mem.pointer(table_at);
    if(table && mem.count(flag) && table!=classic_mask)release(table);
    if(const auto label=mem.pointer(name))release(label);
    mem.put_count(flag,0);mem.put_pointer(name,0);
}
inline constexpr unsigned size(Kind kind,unsigned p,unsigned ver){
    if(kind==Kind::Base)return 2*p;
    if(ver>=110)return (6*p+44*wide(kind)+p-1)/p*p;
    return 4*p+8+8*(ver!=60 && wide(kind));
}
}
