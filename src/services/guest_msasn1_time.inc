/* X.680 的 UTCTime 使用兩位數年份，GeneralizedTime 使用四位數年份。 */
typedef struct {
    int year,month,day,hour,minute,second,millis;
    int utc,offset;
} AsnDate;

static int month_days(int year,int month){
    static const Octet days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    int leap=year%4==0 && (year%100!=0 || year%400==0);
    return days[month-1]+(month==2 && leap);
}
static int valid_date(const AsnDate *v){
    return v->year>=0 && v->year<=9999 && v->month>=1 && v->month<=12 &&
           v->day>=1 && v->day<=month_days(v->year,v->month) &&
           v->hour>=0 && v->hour<=24 && v->minute>=0 && v->minute<=59 &&
           v->second>=0 && v->second<=60 && v->millis>=0 && v->millis<=999 &&
           (v->hour!=24 || (!v->minute && !v->second && !v->millis)) &&
           v->offset>=-1439 && v->offset<=1439;
}
static int shift_date(AsnDate *v,int minutes){
    int clock=v->hour*60+v->minute+minutes;
    while(clock<0){
        clock+=1440;
        if(--v->day==0){
            if(--v->month==0){v->month=12;if(--v->year<0)return 0;}
            v->day=month_days(v->year,v->month);
        }
    }
    while(clock>=1440){
        clock-=1440;
        if(++v->day>month_days(v->year,v->month)){
            v->day=1;
            if(++v->month>12){v->month=1;if(++v->year>9999)return 0;}
        }
    }
    v->hour=clock/60;v->minute=clock%60;
    return 1;
}
static int compare_field(int a,int b){return (a>b)-(a<b);}
static int utc_date(AsnDate *v,int short_year){
    if(!valid_date(v) || !shift_date(v,v->utc?0:-v->offset))return 0;
    if(!v->utc && !v->offset && !short_year){
        /* 無時差的 GeneralizedTime 可表示客體當地時間，沿用 Windows 時區服務。 */
        SYSTEMTIME local={.wYear=(WORD)v->year,.wMonth=(WORD)v->month,.wDay=(WORD)v->day,
                          .wHour=(WORD)v->hour,.wMinute=(WORD)v->minute,.wSecond=(WORD)(v->second==60?59:v->second)};
        SYSTEMTIME utc;
        if(v->year>=1601){
            if(!TzSpecificLocalTimeToSystemTime(NULL,&local,&utc))return 0;
            v->year=utc.wYear;v->month=utc.wMonth;v->day=utc.wDay;v->hour=utc.wHour;v->minute=utc.wMinute;
        }else{
            TIME_ZONE_INFORMATION zone;
            if(GetTimeZoneInformation(&zone)==TIME_ZONE_ID_INVALID || !shift_date(v,zone.Bias+zone.StandardBias))return 0;
        }
    }
    v->utc=1;v->offset=0;
    return 1;
}
static AsnDate from_utc_time(const ASN1utctime_t *v){
    return (AsnDate){v->year+(v->year<50?2000:1900),v->month,v->day,
                     v->hour,v->minute,v->second,0,v->universal,v->diff};
}
static AsnDate from_general_time(const ASN1generalizedtime_t *v){
    return (AsnDate){v->year,v->month,v->day,v->hour,v->minute,v->second,v->millisecond,v->universal,v->diff};
}
static void put_decimal(Octet **out,int value,int digits){
    Octet *end=*out+digits;
    for(int i=digits;i>0;--i){(*out)[i-1]=(Octet)('0'+value%10);value/=10;}
    *out=end;
}
static int encode_date(ASN1encoding_t e,U32 tag,AsnDate v,int short_year,int canonical){
    if(!valid_date(&v) || (short_year && (v.year<1950 || v.year>2049 || v.hour==24)))return enc_fail(e,ASN1_ERR_CONSTRAINT);
    if(canonical && (!utc_date(&v,short_year) || (short_year && (v.year<1950 || v.year>2049))))
        return enc_fail(e,ASN1_ERR_CONSTRAINT);
    Octet text[26],*out=text;
    put_decimal(&out,short_year?v.year%100:v.year,short_year?2:4);
    put_decimal(&out,v.month,2);put_decimal(&out,v.day,2);put_decimal(&out,v.hour,2);
    put_decimal(&out,v.minute,2);put_decimal(&out,v.second,2);
    if(!short_year && v.millis){
        *out++='.';put_decimal(&out,v.millis,3);
        while(out[-1]=='0')--out;
    }
    if(v.utc)*out++='Z';
    else if(v.offset || short_year){
        int offset=v.offset;
        *out++=offset<0?'-':'+';
        if(offset<0)offset=-offset;
        put_decimal(&out,offset/60,2);put_decimal(&out,offset%60,2);
    }
    return write_primitive(e,tag?tag:(short_year?23:24),text,(U32)(out-text));
}
static int encode_general_time(ASN1encoding_t e,U32 tag,ASN1generalizedtime_t *v,int canonical){
    if(!v)return enc_fail(e,ASN1_ERR_BADARGS);
    return encode_date(e,tag,from_general_time(v),0,canonical);
}
static int encode_utc_time(ASN1encoding_t e,U32 tag,ASN1utctime_t *v,int canonical){
    if(!v)return enc_fail(e,ASN1_ERR_BADARGS);
    if(v->year>99)return enc_fail(e,ASN1_ERR_CONSTRAINT);
    return encode_date(e,tag,from_utc_time(v),1,canonical);
}
int PUBLIC(ASN1BEREncGeneralizedTime)(ASN1encoding_t e,U32 tag,ASN1generalizedtime_t *v){return encode_general_time(e,tag,v,0);}
int PUBLIC(ASN1CEREncGeneralizedTime)(ASN1encoding_t e,U32 tag,ASN1generalizedtime_t *v){return encode_general_time(e,tag,v,1);}
int PUBLIC(ASN1BEREncUTCTime)(ASN1encoding_t e,U32 tag,ASN1utctime_t *v){return encode_utc_time(e,tag,v,0);}
int PUBLIC(ASN1CEREncUTCTime)(ASN1encoding_t e,U32 tag,ASN1utctime_t *v){return encode_utc_time(e,tag,v,1);}

static int decimal_digit(Octet c){return c>='0' && c<='9';}
static int read_decimal(BerCursor *c,U32 width,int *out){
    if(c->left<width)return 0;
    int value=0;
    for(U32 i=0;i<width;++i){
        if(!decimal_digit(c->p[i]))return 0;
        value=value*10+c->p[i]-'0';
    }
    c->p+=width;c->left-=width;*out=value;return 1;
}
static int parse_date(BerCursor c,int short_year,int canonical,AsnDate *v){
    if(!read_decimal(&c,short_year?2:4,&v->year) || !read_decimal(&c,2,&v->month) ||
       !read_decimal(&c,2,&v->day) || !read_decimal(&c,2,&v->hour))return 0;
    if(short_year)v->year+=v->year<50?2000:1900;
    U32 place=3600000;
    if(short_year || canonical || (c.left && decimal_digit(c.p[0]))){
        if(!read_decimal(&c,2,&v->minute))return 0;
        place=60000;
        if(canonical || (c.left && decimal_digit(c.p[0]))){
            if(!read_decimal(&c,2,&v->second))return 0;
            place=1000;
        }
    }
    if(c.left && (c.p[0]=='.' || c.p[0]==',')){
        if(short_year || (canonical && c.p[0]!= '.'))return 0;
        ++c.p;--c.left;
        const Octet *begin=c.p;
        while(c.left && decimal_digit(c.p[0])){++c.p;--c.left;}
        if(c.p==begin || (canonical && c.p[-1]=='0'))return 0;
        /* 向左累積可完整處理任意長度的小數，最後依公開結構精度保留毫秒。 */
        U32 fraction=0;
        for(const Octet *pos=c.p;pos!=begin;){--pos;fraction=((U32)(*pos-'0')*place+fraction)/10;}
        v->minute+=(int)(fraction/60000);v->second+=(int)(fraction%60000/1000);v->millis=(int)(fraction%1000);
    }
    if(c.left && c.p[0]=='Z'){++c.p;--c.left;v->utc=1;}
    else if(canonical)return 0;
    else if(c.left && (c.p[0]=='+' || c.p[0]=='-')){
        int sign=c.p[0]=='-'?-1:1,hours,minutes=0;
        ++c.p;--c.left;
        if(!read_decimal(&c,2,&hours) || hours>23)return 0;
        if((short_year || c.left) && (!read_decimal(&c,2,&minutes) || minutes>59))return 0;
        v->offset=sign*(hours*60+minutes);
    }else if(short_year)return 0;
    if(c.left || ((canonical || short_year) && v->hour==24))return 0;
    return valid_date(v);
}
static int decode_date(ASN1decoding_t d,U32 tag,int short_year,AsnDate *v){
    BerCursor text,after;Octet *scratch;
    tag=tag?tag:(short_year?23:24);
    ASN1error_e status=contiguous_string(d,tag,UINT32_MAX,&text,&after,&scratch);
    if(status<0)return dec_fail(d,status);
    int canonical=d->eRule==ASN1_BER_RULE_DER || d->eRule==ASN1_BER_RULE_CER;
    if(!parse_date(text,short_year,canonical,v))status=ASN1_ERR_CORRUPT;
    release_mem(scratch);
    if(status<0)return dec_fail(d,status);
    accept_cursor(d,&after);return 1;
}
int PUBLIC(ASN1BERDecGeneralizedTime)(ASN1decoding_t d,U32 tag,ASN1generalizedtime_t *out){
    if(!out)return dec_fail(d,ASN1_ERR_BADARGS);
    AsnDate v={0};
    if(!decode_date(d,tag,0,&v))return 0;
    *out=(ASN1generalizedtime_t){v.year,v.month,v.day,v.hour,v.minute,v.second,v.millis,v.utc,v.offset};
    return 1;
}
int PUBLIC(ASN1BERDecUTCTime)(ASN1decoding_t d,U32 tag,ASN1utctime_t *out){
    if(!out)return dec_fail(d,ASN1_ERR_BADARGS);
    AsnDate v={0};
    if(!decode_date(d,tag,1,&v))return 0;
    *out=(ASN1utctime_t){v.year%100,v.month,v.day,v.hour,v.minute,v.second,v.utc,v.offset};
    return 1;
}
static int compare_date(AsnDate a,AsnDate b,int short_year){
    AsnDate utc_a=a,utc_b=b;
    if(utc_date(&utc_a,short_year) && utc_date(&utc_b,short_year)){a=utc_a;b=utc_b;}
    const int left[]={a.year,a.month,a.day,a.hour,a.minute,a.second,a.millis,a.utc,a.offset};
    const int right[]={b.year,b.month,b.day,b.hour,b.minute,b.second,b.millis,b.utc,b.offset};
    for(U32 i=0;i<sizeof(left)/sizeof(*left);++i){
        if(left[i]!=right[i])return compare_field(left[i],right[i]);
    }
    return 0;
}
int PUBLIC(ASN1generalizedtime_cmp)(ASN1generalizedtime_t *a,ASN1generalizedtime_t *b){
    if(!a || !b)return (a!=NULL)-(b!=NULL);
    return compare_date(from_general_time(a),from_general_time(b),0);
}
int PUBLIC(ASN1utctime_cmp)(ASN1utctime_t *a,ASN1utctime_t *b){
    if(!a || !b)return (a!=NULL)-(b!=NULL);
    return compare_date(from_utc_time(a),from_utc_time(b),1);
}
