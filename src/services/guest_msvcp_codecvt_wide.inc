#include "msvcp_legacy_codecvt_range.hpp"
EXPORT __attribute__((section(".rdata"))) const volatile Address wide_codecvt_services[6]{};
namespace {
struct ClassicConversion {
    using Word=Address;
    static int decode(Word,Word at,Word,unsigned& unit){unit=*reinterpret_cast<const unsigned char*>(at);return 1;}
    static unsigned encode(unsigned unit,unsigned char* bytes){
        if(unit<=255){bytes[0]=static_cast<unsigned char>(unit);return 1;}
        using Errno=int* (__cdecl *)();
        *reinterpret_cast<Errno>(wide_codecvt_services[5])()=42;
        return 0;
    }
    static unsigned read_unit(Word at){return *reinterpret_cast<const Wide*>(at);}
    static void write_unit(Word at,unsigned n){*reinterpret_cast<Wide*>(at)=static_cast<Wide>(n);}
    static void write_byte(Word at,unsigned n){*reinterpret_cast<unsigned char*>(at)=static_cast<unsigned char>(n);}
    static void pointer(Word at,Word p){*reinterpret_cast<Word*>(at)=p;}
};
static bool named_conversion(const void* obj){
    return *reinterpret_cast<const unsigned*>(static_cast<const unsigned char*>(obj)+2*sizeof(void*))!=0;
}
using WideTransfer=int (MEMBER *)(const void*,Address,Address,Address,Address,Address,Address,Address);
using WideLength=int (MEMBER *)(const void*,Address,Address,Address,Size);
using WideFinish=int (MEMBER *)(const void*,Address,Address,Address,Address);
}
EXPORT int MEMBER cvt_wide_zero(const void*){return 0;}
EXPORT int MEMBER cvt_wide_max(const void*){return 5;}
EXPORT int MEMBER cvt_wide_in(const void* obj,Address state,Address first,Address last,Address next,Address out,Address limit,Address end){
    if(named_conversion(obj))return reinterpret_cast<WideTransfer>(wide_codecvt_services[0])(obj,state,first,last,next,out,limit,end);
    ClassicConversion mem;
    return x64arm::msvcp_legacy_cvt::read_units(mem,state,first,last,next,out,limit,end);
}
EXPORT int MEMBER cvt_wide_out(const void* obj,Address state,Address first,Address last,Address next,Address out,Address limit,Address end){
    if(named_conversion(obj))return reinterpret_cast<WideTransfer>(wide_codecvt_services[1])(obj,state,first,last,next,out,limit,end);
    ClassicConversion mem;
    return x64arm::msvcp_legacy_cvt::write_units(mem,first,last,next,out,limit,end);
}
EXPORT int MEMBER cvt_wide_length(const void* obj,Address state,Address first,Address last,Size maximum){
    if(named_conversion(obj))return reinterpret_cast<WideLength>(wide_codecvt_services[2])(obj,state,first,last,maximum);
    const auto count=last-first;return static_cast<int>(count<maximum?count:maximum);
}
EXPORT int MEMBER cvt_wide_length60(const void* obj,Address state,Address first,Address last,Size budget){
    if(named_conversion(obj))return reinterpret_cast<WideLength>(wide_codecvt_services[3])(obj,state,first,last,budget);
    ClassicConversion mem;
    return x64arm::msvcp_legacy_cvt::measure_units(mem,first,last,budget);
}
EXPORT int MEMBER cvt_wide_unshift(const void* obj,Address state,Address first,Address last,Address next){
    if(named_conversion(obj))return reinterpret_cast<WideFinish>(wide_codecvt_services[4])(obj,state,first,last,next);
    ClassicConversion::pointer(next,first);return 0;
}

#include "msvcp_streambuf_cursor.hpp"
enum class LegacyFacetId : unsigned {
#define FACET_ID(tag,scope) tag,
#include "msvcp_legacy_facet_ids.inc"
#undef FACET_ID
    count
};
EXPORT __attribute__((section(".rdata"))) const volatile Address legacy_facet_ids[2][unsigned(LegacyFacetId::count)]{};
#define FACET_ID(tag,scope) \
    EXPORT Address __cdecl facet_id80_##tag(){return legacy_facet_ids[0][unsigned(LegacyFacetId::tag)];} \
    EXPORT Address __cdecl facet_id90_##tag(){return legacy_facet_ids[1][unsigned(LegacyFacetId::tag)];}
#include "msvcp_legacy_facet_ids.inc"
#undef FACET_ID
namespace {
struct CvtBufferMemory {
    using Word=Address;
    static void put_pointer(Word at,Word value){*reinterpret_cast<Word*>(at)=value;}
    static void put_count(Word at,unsigned value){*reinterpret_cast<unsigned*>(at)=value;}
};
}
EXPORT void MEMBER init_file_codecvt(Address buffer,ConversionFacet* facet){
    const bool trivial=dispatch_noconv(facet);
    constexpr x64arm::msvcp_streambuf::Layout layout{sizeof(Address),true};
    CvtBufferMemory mem;
    mem.put_pointer(buffer+layout.locale()+sizeof(Address),trivial?0:reinterpret_cast<Address>(facet));
    if(!trivial)x64arm::msvcp_streambuf::Cursor<CvtBufferMemory>{mem,buffer,layout,1}.reset();
}
