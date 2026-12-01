#ifndef X64ARM_BLUETOOTH_SDP_WIRE_H
#define X64ARM_BLUETOOTH_SDP_WIRE_H
#include <stddef.h>
#include <stdint.h>

/* 客體與宿主共用 SDP 網路序欄位、容器邊界，以及 SDP_ELEMENT_DATA 的兩種指標寬度。 */
typedef struct {unsigned type,specific;size_t start,body,end;} SdpElement;
typedef struct {const uint8_t *bytes;size_t size,remaining;} SdpReader;
static inline int sdp_read(SdpReader *r,size_t at,size_t limit,unsigned depth,SdpElement *element){
    if(depth>64 || !r->remaining || at>=limit || limit>r->size)return 0;
    --r->remaining;
    const unsigned descriptor=r->bytes[at],type=descriptor>>3,form=descriptor&7;
    SdpElement result={type,0,at,at+1,0};size_t count=0;
    if(!type){if(form)return 0;}
    else if(type<=3){
        if(form>4 || (type==3 && form!=1 && form!=2 && form!=4))return 0;
        count=(size_t)1<<form;result.specific=(form<<8)|(type<<4);
    }else if(type==5){if(form)return 0;count=1;}
    else if(type==4 || type==6 || type==7 || type==8){
        if(form<5)return 0;
        const unsigned field=1U<<(form-5);
        if(field>limit-result.body)return 0;
        for(unsigned i=0;i<field;++i)count=(count<<8)|r->bytes[result.body++];
    }else return 0;
    if(count>limit-result.body)return 0;
    result.end=result.body+count;
    if(type==6 || type==7)for(size_t cursor=result.body;cursor<result.end;){
        SdpElement child;if(!sdp_read(r,cursor,result.end,depth+1,&child))return 0;
        cursor=child.end;
    }
    *element=result;return 1;
}
static inline void sdp_put(uint8_t *out,unsigned width,uint64_t value){
    for(unsigned i=0;i<width;++i)out[i]=(uint8_t)(value>>(8*i));
}
static inline void sdp_packet(const uint8_t *bytes,SdpElement item,uint64_t base,unsigned unit,uint8_t *out){
    for(unsigned i=0;i<24;++i)out[i]=0;
    sdp_put(out,4,item.type);sdp_put(out+4,4,item.specific);
    const size_t count=item.end-item.body;
    if(item.type>=1 && item.type<=3){
        if(item.type==3 && count==16){
            for(unsigned i=0;i<4;++i)out[8+i]=bytes[item.body+3-i];
            for(unsigned i=0;i<2;++i){out[12+i]=bytes[item.body+5-i];out[14+i]=bytes[item.body+7-i];}
            for(unsigned i=0;i<8;++i)out[16+i]=bytes[item.body+8+i];
        }else for(size_t i=0;i<count;++i)out[8+i]=bytes[item.end-i-1];
    }else if(item.type==5)out[8]=bytes[item.body];
    else if(item.type){
        const size_t start=(item.type==6 || item.type==7)?item.start:item.body;
        sdp_put(out+8,unit,base+start);sdp_put(out+8+unit,4,item.end-start);
    }
}
static inline int sdp_record(SdpReader *r,SdpElement *root){
    return sdp_read(r,0,r->size,0,root) && root->type==6 && root->end==r->size;
}
static inline int sdp_attribute(SdpReader *r,size_t at,size_t end,unsigned *id,SdpElement *value){
    SdpElement key;
    if(!sdp_read(r,at,end,0,&key) || key.specific!=0x110 || !sdp_read(r,key.end,end,0,value))return 0;
    *id=((unsigned)r->bytes[key.body]<<8)|r->bytes[key.body+1];return 1;
}
#endif
