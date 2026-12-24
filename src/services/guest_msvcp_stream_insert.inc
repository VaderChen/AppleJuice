// operator<< 的整數、布林與指標多載。內建 facet、沒有分組且輸出區足夠時，格式化與寫入都在客體完成。
// 輸出區不足時只把排好的文字交給宿主逐字元 sputc，由宿主承接 overflow 的例外；其餘情形交回原宿主服務。
// 表格由載入器填入後設為唯讀，順序見 msvcp_stream_insert.hpp。
EXPORT __attribute__((section(".rdata"))) const volatile Size insert_facets[3][3][9]{};
EXPORT __attribute__((section(".rdata"))) const volatile Size insert_hosts[3][3][10]{};
EXPORT __attribute__((section(".rdata"))) const volatile Size insert_ctype_hosts[3]{};
EXPORT __attribute__((section(".rdata"))) const volatile Size insert_text_host{};
namespace {
enum class Insert : unsigned {Boolean,Short,UShort,Int,UInt,Long,ULong,Int64,UInt64,Pointer};
constexpr unsigned insert_limit=128;
template<unsigned ver> Size insert_locale(Size ios){
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),ver};
    return DirectStreamMemory::pointer(DirectStreamMemory::pointer(ios+layout.locale())+(ver==140?sizeof(Size):0));
}
// 已安裝於 _Locimp 的 facet。編號尚未配發、超出範圍或空格都回傳零，由宿主處理延後建立與全域退回。
Size insert_facet(Size imp,Size cell){
    constexpr Size p=sizeof(Size);
    const Size id=DirectStreamMemory::pointer(cell);
    return id && id<DirectStreamMemory::pointer(imp+3*p)?DirectStreamMemory::pointer(DirectStreamMemory::pointer(imp+2*p)+id*p):0;
}
bool insert_builtin(Size facet,const volatile Size* tables,unsigned count){
    if(!facet)return false;
    const Size table=DirectStreamMemory::pointer(facet);
    for(unsigned i=0;i<count;++i)if(table==tables[i])return true;
    return false;
}
// num_put、numpunct 與 ctype 都是內建實作，而且沒有分組。
bool insert_plain(Size imp,const volatile Size* row){
    if(!insert_builtin(insert_facet(imp,row[1]),row+4,2))return false;
    const Size punct=insert_facet(imp,row[2]);
    if(!insert_builtin(punct,row+6,3))return false;
    const Size group=DirectStreamMemory::pointer(punct+2*sizeof(Size));
    if(group){
        const auto first=*reinterpret_cast<const signed char*>(group);
        if(first>0 && first!=127)return false;
    }
    return insert_builtin(insert_facet(imp,row[0]),row+3,1);
}
unsigned insert_decimal(unsigned long long& value){
#if defined(__i386__)
    // 32 位元客體沒有 64 位元除法輔助函式，以 16 位元分段求商與餘數。
    unsigned rest=0;
    unsigned long long quotient=0;
    for(int shift=48;shift>=0;shift-=16){
        const unsigned part=(rest<<16)|(static_cast<unsigned>(value>>shift)&0xffffU);
        quotient|=static_cast<unsigned long long>(part/10)<<shift;
        rest=part%10;
    }
    value=quotient;return rest;
#else
    const auto rest=static_cast<unsigned>(value%10);
    value/=10;return rest;
#endif
}
// 依 printf 的整數規格排出符號、基底前置與數字，再依 adjustfield 補上填充字元。呼叫端已確認欄寬不超過暫存容量。
template<class Unit> unsigned insert_text(Unit* out,unsigned long long value,bool negative,bool is_signed,bool pointer,
        unsigned flags,long long width,Unit fill){
    char digits[24],prefix[2];
    unsigned count=0,head=0;
    const unsigned base=flags&0xe00U;
    if(pointer)for(;count<2*sizeof(Size);value>>=4)digits[count++]="0123456789ABCDEF"[value&15];
    else if(base==0x800U){
        const bool upper=(flags&4U)!=0;
        if((flags&8U) && value){prefix[0]='0';prefix[1]=upper?'X':'x';head=2;}
        do{digits[count++]=(upper?"0123456789ABCDEF":"0123456789abcdef")[value&15];value>>=4;}while(value);
    }else if(base==0x400U){
        const bool zero=(flags&8U) && value;
        do{digits[count++]=static_cast<char>('0'+(value&7));value>>=3;}while(value);
        if(zero)digits[count++]='0';
    }else{
        if(negative)value=0-value;
        if(negative)prefix[head++]='-';
        else if(is_signed && (flags&0x20U))prefix[head++]='+';
        do digits[count++]=static_cast<char>('0'+insert_decimal(value));while(value);
    }
    const unsigned length=head+count;
    const unsigned padding=width>static_cast<long long>(length)?static_cast<unsigned>(width)-length:0;
    const unsigned align=flags&0x1c0U;
    unsigned size=0;
    const auto pad=[&]{for(unsigned i=0;i<padding;++i)out[size++]=fill;};
    if(align!=0x40U && align!=0x100U)pad();
    for(unsigned i=0;i<head;++i)out[size++]=static_cast<Unit>(prefix[i]);
    if(align==0x100U)pad();
    while(count)out[size++]=static_cast<Unit>(digits[--count]);
    if(align==0x40U)pad();
    return size;
}
// 內建 facet、緩衝區就緒且沒有 tie、unitbuf 或 boolalpha 時回傳串流本身；其餘回傳零，由呼叫端改走宿主服務。
// 同一版面與字元寬度的各多載共用這段程式。raw 是呼叫端傳入的原始位元，窄整數在此截取與延伸。
template<unsigned ver,class Unit,class Int>
__attribute__((noinline)) Size insert_number(Size self,unsigned long long raw,Insert op,unsigned kind,const volatile Size* row){
    using IO=GuestStreamIO<ver,Unit,Int,long long>;
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),ver};
    const Size ios=self+static_cast<Size>(static_cast<__PTRDIFF_TYPE__>(DirectStreamMemory::count(DirectStreamMemory::pointer(self)+4)));
    const Size buf=DirectStreamMemory::pointer(ios+layout.buffer());
    const auto flags_at=[&]{return static_cast<unsigned>(DirectStreamMemory::count(ios+layout.flags()));};
    const auto width_at=[&]{return *reinterpret_cast<const long long*>(ios+layout.width());};
    const auto simple=[&]{
        return !DirectStreamMemory::count(ios+layout.state()) && !DirectStreamMemory::pointer(ios+layout.tie()) &&
            !(flags_at()&(op==Insert::Boolean?0x4002U:2U)) && width_at()<=static_cast<long long>(insert_limit) &&
            insert_plain(insert_locale<ver>(ios),row);
    };
    if(!buf || !simple())return 0;
    Unit text[insert_limit];
    unsigned size=0;
    bool done=false;
    stream_virtual<ver,1,void>(buf);
    // 取得緩衝區鎖後重讀狀態；期間被改動就放棄，由宿主重新執行整個 sentry。
    if(simple()){
        const unsigned flags=flags_at(),base=flags&0xe00U;
        const bool is_signed=op==Insert::Boolean || op==Insert::Short || op==Insert::Int || op==Insert::Long || op==Insert::Int64;
        const unsigned bits=op==Insert::Boolean?8:op==Insert::Short || op==Insert::UShort?16:
            op==Insert::Int64 || op==Insert::UInt64 || (op==Insert::Pointer && sizeof(Size)==8)?64:32;
        const unsigned long long mask=bits==64?~0ULL:(1ULL<<bits)-1;
        unsigned long long number=raw&mask;
        if(op==Insert::Boolean)number=number?1:0;
        const bool negative=is_signed && op!=Insert::Boolean && base!=0x400U && base!=0x800U && ((number>>(bits-1))&1);
        if(negative)number|=~mask;
        size=insert_text<Unit>(text,number,negative,is_signed,op==Insert::Pointer,flags,
            width_at(),*reinterpret_cast<const Unit*>(ios+layout.fill()));
        const auto io=IO::buffer(buf);
        if(io.cursor.available(true)>=static_cast<int>(size)){
            io.copy_buffered(true,reinterpret_cast<Size>(text),size);
            *reinterpret_cast<long long*>(ios+layout.width())=0;
            done=true;
        }
    }
    // 輸出區不足：連同已取得的緩衝區鎖交給宿主，由宿主在正常或例外結束時解鎖。
    if(size && !done)return reinterpret_cast<Size (__cdecl *)(Size,Size,unsigned,unsigned)>(insert_text_host)(
        self,reinterpret_cast<Size>(text),size,ver*4+kind);
    stream_virtual<ver,2,void>(buf);
    return done?self:0;
}
}
#define INSERT_ONE(ver,row,k,n,op,CHAR,META,WIRE) \
    EXPORT Size MEMBER insert##ver##_##k##_##n(Size s,WIRE v){ \
        const Size done=insert_number<ver,CHAR,META>(s,static_cast<unsigned long long>(v),Insert::op,k,insert_facets[row][k]); \
        return done?done:reinterpret_cast<Size (MEMBER *)(Size,WIRE)>(insert_hosts[row][k][n])(s,v);}
#define INSERT_KIND(ver,row,k,CHAR,META) \
    INSERT_ONE(ver,row,k,0,Boolean,CHAR,META,unsigned) INSERT_ONE(ver,row,k,1,Short,CHAR,META,unsigned) \
    INSERT_ONE(ver,row,k,2,UShort,CHAR,META,unsigned) INSERT_ONE(ver,row,k,3,Int,CHAR,META,unsigned) \
    INSERT_ONE(ver,row,k,4,UInt,CHAR,META,unsigned) INSERT_ONE(ver,row,k,5,Long,CHAR,META,unsigned) \
    INSERT_ONE(ver,row,k,6,ULong,CHAR,META,unsigned) INSERT_ONE(ver,row,k,7,Int64,CHAR,META,unsigned long long) \
    INSERT_ONE(ver,row,k,8,UInt64,CHAR,META,unsigned long long) INSERT_ONE(ver,row,k,9,Pointer,CHAR,META,Size)
// 數值輸出與 widen／getline 共用的 ctype 查找。直接讀取已安裝的 facet，不必為一次查表取得語系鎖。
#define INSERT_VERSION(ver,row) \
    INSERT_KIND(ver,row,0,unsigned char,int) INSERT_KIND(ver,row,1,unsigned short,unsigned short) \
    INSERT_KIND(ver,row,2,unsigned short,unsigned short) \
    EXPORT Size __cdecl insert_ctype##ver(Size ios,unsigned kind){ \
        if(kind<3){const Size facet=insert_facet(insert_locale<ver>(ios),insert_facets[row][kind][0]);if(facet)return facet;} \
        return reinterpret_cast<Size (__cdecl *)(Size,unsigned)>(insert_ctype_hosts[row])(ios,kind); \
    }
INSERT_VERSION(110,0) INSERT_VERSION(120,1) INSERT_VERSION(140,2)
#undef INSERT_VERSION
#undef INSERT_KIND
#undef INSERT_ONE
