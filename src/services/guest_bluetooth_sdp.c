#include "bluetooth_sdp_wire.h"

#if defined(__i386__)
#define WINAPI __attribute__((stdcall))
#else
#define WINAPI
#endif
#define EXPORT __declspec(dllexport)
#define IMPORT __declspec(dllimport)
IMPORT void WINAPI SetLastError(uint32_t error);
IMPORT uint32_t WINAPI GetThreadLocale(void);
IMPORT int WINAPI GetLocaleInfoW(uint32_t locale,uint32_t type,uint16_t *text,int count);
IMPORT int WINAPI MultiByteToWideChar(unsigned cp,unsigned flags,const char *source,int length,uint16_t *dest,int capacity);
typedef int (WINAPI *EnumAttribute)(uint32_t,uint8_t*,uint32_t,void*);

static int reader_for(const uint8_t *bytes,uint32_t size,SdpReader *r){
    if(!bytes || !size || size>16U*1024*1024 || (uintptr_t)bytes>UINTPTR_MAX-size)return 0;
    r->bytes=bytes;r->size=size;r->remaining=65536;return 1;
}
static uint32_t find_attr(SdpReader *r,SdpElement root,unsigned wanted,SdpElement *out){
    unsigned found=0;
    for(size_t at=root.body;at<root.end;){
        unsigned id;SdpElement value;if(!sdp_attribute(r,at,root.end,&id,&value))return 87;
        if(!found && id==wanted){*out=value;found=1;}at=value.end;
    }
    return found?0:2;
}
EXPORT uint32_t WINAPI GuestBluetoothSdpGetElementData(uint8_t *bytes,uint32_t size,uint8_t *out){
    SdpReader r;SdpElement value;
    if(!out || !reader_for(bytes,size,&r) || !sdp_read(&r,0,size,0,&value))return 87;
    sdp_packet(bytes,value,(uintptr_t)bytes,sizeof(void*),out);return 0;
}
EXPORT uint32_t WINAPI GuestBluetoothSdpGetAttributeValue(uint8_t *bytes,uint32_t size,uint16_t wanted,uint8_t *out){
    SdpReader r;SdpElement root,value;
    if(!out || !reader_for(bytes,size,&r) || !sdp_record(&r,&root))return 87;
    const uint32_t status=find_attr(&r,root,wanted,&value);if(status)return status;
    sdp_packet(bytes,value,(uintptr_t)bytes,sizeof(void*),out);return 0;
}
EXPORT uint32_t WINAPI GuestBluetoothSdpGetContainerElementData(uint8_t *bytes,uint32_t size,uintptr_t *cookie,uint8_t *out){
    SdpReader r;SdpElement root,value;
    if(!out || !cookie || !reader_for(bytes,size,&r) || !sdp_read(&r,0,size,0,&root) || (root.type!=6 && root.type!=7))return 87;
    const uintptr_t base=(uintptr_t)bytes,target=*cookie?*cookie:base+root.body;
    if(target<base+root.body || target>base+root.end)return 87;
    size_t at=root.body;
    while(base+at<target){if(!sdp_read(&r,at,root.end,0,&value))return 87;at=value.end;}
    if(base+at!=target)return 87;
    if(at==root.end)return 259;
    if(!sdp_read(&r,at,root.end,0,&value))return 87;
    sdp_packet(bytes,value,base,sizeof(void*),out);*cookie=base+value.end;return 0;
}
EXPORT int WINAPI GuestBluetoothSdpEnumAttributes(uint8_t *bytes,uint32_t size,EnumAttribute callback,void *context){
    SdpReader r;SdpElement root;
    if(!bytes || !callback){SetLastError(87);return 0;}
    if(!reader_for(bytes,size,&r) || !sdp_record(&r,&root)){SetLastError(13);return 0;}
    for(size_t at=root.body;at<root.end;){
        unsigned id;SdpElement value;
        if(!sdp_attribute(&r,at,root.end,&id,&value)){SetLastError(13);return 0;}
        if(!callback(id,bytes+value.start,(uint32_t)(value.end-value.start),context))break;
        at=value.end;
    }
    return 1;
}

/* IANA MIBenum 與 Windows NLS 碼頁。UTF-16、UTF-32 的位元序另依各自的 BOM 規則處理。 */
static unsigned code_page(unsigned mib){
    if(mib>=4 && mib<=12)return 28591U+mib-4;
    if(mib>=109 && mib<=112)return 28603U+mib-109;
    if(mib>=2250 && mib<=2258)return 1250U+mib-2250;
    switch(mib){
    case 3:return 20127;case 13:return 28600;
    case 17:return 932;case 18:return 51932;case 37:return 50225;case 38:return 51949;
    case 39:return 50220;case 40:return 50221;case 81:case 82:return 28596;case 84:return 28598;case 85:return 38598;
    case 103:case 1012:return 65000;case 104:return 50227;case 106:return 65001;
    case 113:case 2025:return 936;case 114:return 54936;case 2026:return 950;
    case 2000:case 2001:return 1252;case 2002:return 1250;case 2003:return 1254;
    case 2009:return 850;case 2010:return 852;case 2011:return 437;case 2013:return 862;
    case 2046:return 855;case 2047:return 857;case 2048:return 860;case 2049:return 861;
    case 2050:return 863;case 2051:return 864;case 2052:return 865;case 2054:return 869;
    case 2084:return 20866;case 2086:return 866;case 2088:return 21866;
    default:return 0;
    }
}
static int unicode_text(unsigned mib,const uint8_t *s,size_t n,uint16_t *out,size_t *units){
    const unsigned width=mib==1001 || (mib>=1017 && mib<=1019)?4U:2U;
    int little=mib==1014 || mib==1019;
    if(n%width)return 0;
    if(mib==1015 || mib==1017){
        if(width==2 && n>=2 && ((s[0]==0xff && s[1]==0xfe) || (s[0]==0xfe && s[1]==0xff))){
            little=s[0]==0xff;s+=2;n-=2;
        }else if(width==4 && n>=4 && ((s[0]==0xff && s[1]==0xfe && !s[2] && !s[3]) ||
                (!s[0] && !s[1] && s[2]==0xfe && s[3]==0xff))){little=s[0]==0xff;s+=4;n-=4;}
    }
    size_t count=0;int high=0;
    for(size_t at=0;at<n;at+=width){
        uint32_t value=0;
        for(unsigned i=0;i<width;++i)value=(value<<8)|s[at+(little?width-1-i:i)];
        if(width==2){
            const int low=value>=0xdc00 && value<=0xdfff;
            if(high!=low || (mib==1000 && value>=0xd800 && value<=0xdfff))return 0;
            high=value>=0xd800 && value<=0xdbff;
        }else{
            if(value>0x10ffff || (value>=0xd800 && value<=0xdfff))return 0;
            if(value>=0x10000){
                value-=0x10000;if(out)out[count]=(uint16_t)(0xd800+(value>>10));++count;
                value=0xdc00+(value&1023);
            }
        }
        if(out)out[count]=(uint16_t)value;
        ++count;
    }
    if(high)return 0;
    *units=count;return 1;
}
static uint32_t language_base(SdpReader *r,SdpElement root,unsigned *mib,unsigned *base){
    SdpElement languages;const uint32_t status=find_attr(r,root,6,&languages);
    if(status==2){*mib=106;*base=0x100;return 0;}
    if(status || languages.type!=6)return 87;
    uint16_t name[9];
    if(GetLocaleInfoW(GetThreadLocale(),0x59,name,9)<3)return 13;
    const unsigned language=((unsigned)name[0]<<8)|name[1];
    for(size_t at=languages.body;at<languages.end;){
        unsigned values[3];
        for(unsigned i=0;i<3;++i){
            SdpElement e;if(!sdp_read(r,at,languages.end,0,&e) || e.specific!=0x110)return 87;
            values[i]=((unsigned)r->bytes[e.body]<<8)|r->bytes[e.body+1];at=e.end;
        }
        if(values[0]==language){*mib=values[1];*base=values[2];return 0;}
    }
    return 87;
}
EXPORT uint32_t WINAPI GuestBluetoothSdpGetString(uint8_t *bytes,uint32_t size,const uint16_t *language,uint16_t offset,uint16_t *out,uint32_t *capacity){
    SdpReader r;SdpElement root,value;
    if(!capacity || !reader_for(bytes,size,&r) || !sdp_record(&r,&root))return 87;
    unsigned mib,base;
    if(language){mib=language[1];base=language[2];}
    else{const uint32_t status=language_base(&r,root,&mib,&base);if(status)return status;}
    if(base+offset>0xffff || find_attr(&r,root,base+offset,&value) || value.type!=4)return 87;
    const unsigned n=(unsigned)(value.end-value.body);const uint8_t *text=bytes+value.body;
    const int unicode=mib==1000 || mib==1001 || (mib>=1013 && mib<=1015) || (mib>=1017 && mib<=1019);
    const unsigned cp=code_page(mib),flags=cp==65001 || cp==54936?8U:0U;
    size_t count=0;
    if(unicode){if(!unicode_text(mib,text,n,0,&count))return 13;}
    else{
        if(!cp)return 13;
        if(n){
            const int chars=MultiByteToWideChar(cp,flags,(const char*)text,(int)n,0,0);
            if(chars<=0)return 13;
            count=(unsigned)chars;
        }
    }
    if(!out || *capacity<=count){*capacity=(uint32_t)count+1;return 234;}
    if(unicode){if(!unicode_text(mib,text,n,out,&count))return 13;}
    else if(count && !MultiByteToWideChar(cp,flags,(const char*)text,(int)n,out,(int)count))return 13;
    out[count]=0;*capacity=(uint32_t)count+1;return 0;
}
