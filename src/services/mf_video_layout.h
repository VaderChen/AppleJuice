#pragma once
#include "mf_image_layout.h"

/* Windows 的 MFVIDEOFORMAT 與 BITMAPINFOHEADER 在兩種客體 ABI 都使用小端序。 */
static inline MfImageWord mf_video_read32(const MfImageByte *p)
{
    return (MfImageWord)p[0] | (MfImageWord)p[1]<<8 | (MfImageWord)p[2]<<16 | (MfImageWord)p[3]<<24;
}
static inline void mf_video_write32(MfImageByte *p,MfImageWord value)
{
    for(unsigned i=0;i<4;++i)p[i]=(MfImageByte)(value>>(8*i));
}
enum { MF_VIDEO_SUBTYPE_OFFSET=120, MF_VIDEO_SURFACE_OFFSET=160 };
typedef struct { unsigned offset,shift,mask; } MfDxvaColorField;
/* DXVA2_ExtendedFormat 的低八位是 SampleFormat，寫回色彩資料時保留原本的交錯掃描方式。 */
static const MfDxvaColorField mf_dxva_color_fields[]={
    {24,8,15}, {56,12,7}, {40,15,7}, {44,18,15}, {36,22,31}, {32,27,31}
};
static inline void mf_video_unpack_color(MfImageByte *format,MfImageWord dxva)
{
    for(unsigned i=0;i<sizeof mf_dxva_color_fields/sizeof mf_dxva_color_fields[0];++i){
        const MfDxvaColorField field=mf_dxva_color_fields[i];
        mf_video_write32(format+field.offset,(dxva>>field.shift)&field.mask);
    }
}
static inline MfImageWord mf_video_pack_color(const MfImageByte *format)
{
    MfImageWord dxva=mf_video_read32(format+28)&255;
    for(unsigned i=0;i<sizeof mf_dxva_color_fields/sizeof mf_dxva_color_fields[0];++i){
        const MfDxvaColorField field=mf_dxva_color_fields[i];
        dxva|=(mf_video_read32(format+field.offset)&field.mask)<<field.shift;
    }
    return dxva;
}
static inline int mf_evr_yuv_format(MfImageWord format)
{
    /* EVR 接受的 YUV 表面格式是所有可計算平面配置的格式中的一部分。 */
    static const MfImageWord formats[]={
        MF_IMAGE_FOURCC('N','V','1','2'), MF_IMAGE_FOURCC('N','V','1','1'),
        MF_IMAGE_FOURCC('Y','U','Y','2'), MF_IMAGE_FOURCC('U','Y','V','Y'),
        MF_IMAGE_FOURCC('A','Y','U','V'), MF_IMAGE_FOURCC('Y','V','1','2'),
        MF_IMAGE_FOURCC('I','M','C','1'), MF_IMAGE_FOURCC('I','M','C','2'),
        MF_IMAGE_FOURCC('Y','2','1','0'), MF_IMAGE_FOURCC('Y','2','1','6')
    };
    for(unsigned i=0;i<sizeof formats/sizeof formats[0];++i)if(formats[i]==format)return 1;
    return 0;
}
static inline int mf_video_has_layout(MfImageWord format)
{
    return mf_image_layout(format,1).stride!=0;
}
static inline MfImageWord mf_video_uncompressed_format(const MfImageByte *format)
{
    if(mf_video_read32(format)<MF_VIDEO_SURFACE_OFFSET+4)return 0;
    const MfImageWord surface=mf_video_read32(format+MF_VIDEO_SURFACE_OFFSET);
    const MfImageWord code=surface?surface:mf_image_guid_format(format+MF_VIDEO_SUBTYPE_OFFSET);
    return mf_video_has_layout(code)?code:0;
}
/* 基礎 DIB 的遮罩在標頭後方，V4/V5 的遮罩已在標頭內；兩者的色盤都接在最後。 */
static inline MfImageWord mf_bitmap_required_bytes(const MfImageByte *bitmap,MfImageWord *extent)
{
    const MfImageWord header=mf_video_read32(bitmap),compression=mf_video_read32(bitmap+16);
    const MfImageWord bits=(MfImageWord)bitmap[14]|(MfImageWord)bitmap[15]<<8;
    MfImageWord start=header,colors=mf_video_read32(bitmap+32);
    if(header<40)return MF_IMAGE_INVALID;
    if(compression==3 || compression==6){
        const MfImageWord mask_end=compression==6?56U:52U;
        if(header==40)start=mask_end;
        else if(header<mask_end)return MF_IMAGE_INVALID;
    }
    if(compression<=2 && bits && bits<=8){
        if(colors>(1U<<bits))return MF_IMAGE_INVALID;
        if(!colors)colors=1U<<bits;
    }
    if(colors>(0xffffffffU-start)/4)return MF_IMAGE_INVALID;
    *extent=start+4*colors;
    return 0;
}
static inline MfImageWord mf_bitmap_image_size(const MfImageByte *bitmap,MfImageWord bytes,
                                              MfImageWord *result,MfImageWord *known)
{
    *result=0;*known=0;
    if(bytes<40)return MF_IMAGE_INVALID;
    const MfImageWord width=mf_video_read32(bitmap+4);
    const MfImageWord height=mf_video_read32(bitmap+8),rows=height>>31?0U-height:height;
    const MfImageWord bits=(MfImageWord)bitmap[14]|(MfImageWord)bitmap[15]<<8;
    const MfImageWord compression=mf_video_read32(bitmap+16);
    MfImageWord extent=0;
    if(mf_bitmap_required_bytes(bitmap,&extent) || extent>bytes || !width || width>0x7fffffffU || !rows)return MF_IMAGE_INVALID;

    const int masked=compression==3 || compression==6;
    if(!compression || masked){
        if(masked ? bits!=16 && bits!=32 :
           bits!=1 && bits!=4 && bits!=8 && bits!=16 && bits!=24 && bits!=32)return MF_IMAGE_INVALID;
        const MfImageWide stride=(((MfImageWide)width*bits+31)>>5)*4;
        if(stride>0xffffffffU || stride*rows>0xffffffffU)return MF_IMAGE_OVERFLOW;
        *result=(MfImageWord)(stride*rows);*known=1;return 0;
    }
    if(compression==4 || compression==5)return MF_IMAGE_INVALID; /* BI_JPEG、BI_PNG */
    if(compression==1 || compression==2){
        if((height>>31) || bits!=(compression==1?8U:4U))return MF_IMAGE_INVALID;
    }else if(mf_video_has_layout(compression)){
        const MfImageWord status=mf_image_size(compression,width,rows,1,result);
        if(!status)*known=1;
        return status;
    }
    *result=mf_video_read32(bitmap+20);
    return 0;
}
