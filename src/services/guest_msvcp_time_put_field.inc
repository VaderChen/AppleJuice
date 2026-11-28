// 固定寬度的數字欄位只依賴 tm，先取出所有位數，再逐字寫入客體 streambuf。
// 語系名稱、時區及無效格式交給同版 CRT 的完整格式器。
namespace {
template<class It,class Unit,class Write>
bool write_time_field(It& dest,const int* date,char spec,char modifier,Write write){
    if(!date || (modifier && modifier!='#'))return false;
    unsigned field,width=2;
    int bias=0;
    switch(spec){
    case 'Y':case 'C':case 'y':field=5;bias=1900;width=spec=='Y'?4:2;break;
    case 'm':field=4;bias=1;break;
    case 'd':case 'e':field=3;break;
    case 'H':case 'I':field=2;break;
    case 'M':field=1;break;
    case 'S':field=0;break;
    case 'j':field=7;bias=1;width=3;break;
    case 'w':case 'u':field=6;width=1;break;
    case '%':case 'n':case 't':
        emit_numeric_unit(dest,static_cast<Unit>(spec=='n'?'\n':spec=='t'?'\t':'%'),write);return true;
    default:return false;
    }
    if(!valid_time_fields(date,1U<<field))return false;
    unsigned value=static_cast<unsigned>(date[field]+bias);
    if(spec=='C')value/=100;
    if(spec=='y')value%=100;
    if(spec=='I'){value%=12;if(!value)value=12;}
    if(spec=='u' && !value)value=7;
    Unit buffer[4];unsigned at=4;
    do{buffer[--at]=static_cast<Unit>('0'+value%10);value/=10;}while(value);
    if(!modifier)while(4-at<width)buffer[--at]=static_cast<Unit>(spec=='e'?' ':'0');
    while(at<4)emit_numeric_unit(dest,buffer[at++],write);
    return true;
}
}
#define FIELD(row,k,It,Unit,write) \
    EXPORT It* MEMBER pf##row##k(TimeFacet* self,It* result,It dest,void* ios,Unit fill,const int* date,char spec,char mod){ \
        if(write_time_field<It,Unit>(dest,date,spec,mod,write)){*result=dest;return result;} \
        const auto slow=reinterpret_cast<decltype(&pf##row##k)>(time_format_hosts[row][k]); \
        return slow(self,result,dest,ios,fill,date,spec,mod); \
    }
#define FIELD60(k,Unit,write) \
    EXPORT NumDest* MEMBER pf0##k(TimeFacet* self,NumDest* result,NumDest dest,void* ios,const int* date,char spec,char mod){ \
        if(write_time_field<NumDest,Unit>(dest,date,spec,mod,write)){*result=dest;return result;} \
        const auto slow=reinterpret_cast<decltype(&pf0##k)>(time_format_hosts[0][k]); \
        return slow(self,result,dest,ios,date,spec,mod); \
    }
#define FIELD_SET(row,It,buf) FIELD(row,0,It,unsigned char,npstream##buf##d) FIELD(row,1,It,Wide,npstream##buf##w) FIELD(row,2,It,Wide,npstream##buf##w)
FIELD60(0,unsigned char,npstream60d)
FIELD60(1,Wide,npstream60w)
#ifdef __i386__
FIELD_SET(1,NumDest,90)
FIELD_SET(2,NumDest,90)
#endif
FIELD_SET(3,NumDest80,90)
FIELD_SET(4,NumDest,90)
FIELD_SET(5,NumDest,100)
FIELD_SET(6,NumDest,140)
FIELD_SET(7,NumDest,140)
FIELD_SET(8,NumDest,140)
FIELD_SET(9,NumDest,140)
FIELD_SET(10,NumDest,140)
#undef FIELD_SET
#undef FIELD60
#undef FIELD
