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
static inline void mf_video_write_guid(MfImageByte *output,MfImageWord code,const MfImageByte *tail)
{
    mf_video_write32(output,code);
    for(unsigned i=0;i<12;++i)output[i+4]=tail[i];
}
enum { MF_VIDEO_SUBTYPE_OFFSET=120, MF_VIDEO_SURFACE_OFFSET=160, MF_VIDEO_FORMAT_SIZE=176 };

static inline void mf_video_init_surface(MfImageByte *output, MfImageWord format, MfImageWord width, MfImageWord height)
{
    for(unsigned i=0;i<MF_VIDEO_FORMAT_SIZE;++i)output[i]=0;
    mf_video_write32(output,MF_VIDEO_FORMAT_SIZE);
    mf_video_write32(output+8,width);
    mf_video_write32(output+12,height);
    mf_video_write_guid(output+MF_VIDEO_SUBTYPE_OFFSET,format,mf_media_guid_tail);
    mf_video_write32(output+MF_VIDEO_SURFACE_OFFSET,format);
}

/* DirectShow 的非 FOURCC 色彩子型別。相同 GUID 的 D3D 30／26 反查採 26。 */
typedef struct {MfImageWord code;MfImageByte guid[16];} MfDshowSubtype;
static const MfDshowSubtype mf_dshow_subtypes[]={
    {21,{0xc0,0x9a,0x3c,0x77,0x74,0x32,0xd0,0x11,0xb7,0x24,0,0xaa,0,0x6c,0x1a,1}},
    {25,{0xaf,0x55,0x7c,0x29,0x09,0xe2,0xb3,0x4c,0xb7,0x57,0xc7,0x6d,0x6b,0x9c,0x88,0xa8}},
    {26,{0xe6,0x15,0x64,0x6e,0x24,0x5c,0x5f,0x42,0x93,0xcd,0x80,0x10,0x2b,0x3d,0x1c,0xca}},
    {31,{0x93,0x78,0x6f,0x57,0xf6,0xbd,0xc4,0x48,0x87,0x5f,0xae,0x7b,0x81,0x83,0x45,0x67}},
    {35,{0x6d,0xb7,0x8b,0x2f,0x44,0xb6,0x50,0x45,0xac,0xf3,0xd3,0x0c,0xaa,0x65,0xd5,0xc5}},
};

static inline void mf_am_subtype_from_d3d(MfImageWord code,MfImageByte *output)
{
    if(!code){for(unsigned i=0;i<16;++i)output[i]=0;return;}
    for(unsigned i=0;i<sizeof mf_rgb_formats/sizeof mf_rgb_formats[0];++i){
        if(code==mf_rgb_formats[i]){mf_video_write_guid(output,mf_rgb_guid_start+i,mf_rgb_guid_tail);return;}
    }
    for(unsigned i=0;i<sizeof mf_dshow_subtypes/sizeof mf_dshow_subtypes[0];++i){
        const MfDshowSubtype *subtype=&mf_dshow_subtypes[i];
        if((code==30?26:code)==subtype->code){
            for(unsigned n=0;n<16;++n)output[n]=subtype->guid[n];
            return;
        }
    }
    mf_video_write_guid(output,code,mf_media_guid_tail);
}

static inline MfImageWord mf_d3d_from_subtype(const MfImageByte *guid)
{
    const MfImageWord code=mf_image_guid_format(guid);
    if(code)return code;
    for(unsigned i=0;i<sizeof mf_dshow_subtypes/sizeof mf_dshow_subtypes[0];++i){
        if(mf_format_bytes_equal(guid,mf_dshow_subtypes[i].guid,16))return mf_dshow_subtypes[i].code;
    }
    return 0;
}

static inline unsigned mf_wave_read16(const MfImageByte *p){return (unsigned)p[0]|(unsigned)p[1]<<8;}
enum {MF_WAVE_PCM=1,MF_WAVE_FLOAT=3,MF_WAVE_EXTENSIBLE=0xfffe,MF_WAVE_EXTENSION_SIZE=22};

static inline unsigned mf_wave_tag(const MfImageByte *format)
{
    const unsigned tag=mf_wave_read16(format);
    if(tag!=MF_WAVE_EXTENSIBLE)return tag;
    if(mf_wave_read16(format+16)<MF_WAVE_EXTENSION_SIZE || mf_wave_read16(format+26) ||
       !mf_format_bytes_equal(format+28,mf_media_guid_tail,12))return 0;
    return mf_wave_read16(format+24);
}

static inline int mf_wave_validate(const MfImageByte *format)
{
    const unsigned tag=mf_wave_read16(format),subtype=mf_wave_tag(format);
    if(subtype==MF_WAVE_PCM || subtype==MF_WAVE_FLOAT){
        const unsigned channels=mf_wave_read16(format+2),bits=mf_wave_read16(format+14);
        const MfImageWord rate=mf_video_read32(format+4);
        if(!channels || !rate)return 0;
        if(tag==MF_WAVE_PCM && bits!=8 && bits!=16 && bits!=24 && bits!=32)return 0;
        if(tag==MF_WAVE_FLOAT && bits!=32 && bits!=64)return 0;
        const unsigned alignment=mf_wave_read16(format+12);
        if(alignment!=channels*(bits/8) || mf_video_read32(format+8)!=rate*alignment)return 0;
    }
    return tag!=MF_WAVE_EXTENSIBLE || (mf_wave_read16(format+16)>=MF_WAVE_EXTENSION_SIZE &&
                                      mf_wave_read16(format+18)<=mf_wave_read16(format+14));
}

static inline int mf_platform_little_endian(void)
{
    const MfImageWord marker=1;
    return *(const MfImageByte *)&marker==1;
}

static inline MfImageWord mf_video_init_rgb(MfImageByte *output, MfImageWord width, MfImageWord height, MfImageWord format)
{
    if(!output)return MF_IMAGE_POINTER;
    if(!format)format=22; /* D3DFMT_X8R8G8B8 */
    if(!mf_image_layout(format,width).rgb)return MF_IMAGE_TYPE;
    mf_video_init_surface(output,format,width,height);
    mf_video_write32(output+16,1); /* 方形像素 */
    mf_video_write32(output+20,1);
    mf_video_write32(output+28,2); /* Progressive */
    mf_video_write32(output+32,7); /* sRGB */
    mf_video_write32(output+36,2); /* BT.709 */
    mf_video_write32(output+56,1); /* 0–255 */
    return 0;
}

typedef struct {
    MfImageWord width,height,format,pixel_numerator,pixel_denominator,frame_numerator,frame_denominator;
    MfImageWord interlace,chroma,primaries,matrix;
} MfStandardVideoLayout;

static inline MfImageWord mf_video_init_standard(MfImageByte *output, MfImageWord format)
{
    /* MFStandardVideoFormat 使用類比／數位來源解碼後的畫面。SD 採 BT.601，HD 採 BT.709。 */
    static const MfStandardVideoLayout standards[]={
        {720,480,MF_IMAGE_FOURCC('Y','U','Y','2'),8,9,30000,1001,3,5,5,2},  /* NTSC */
        {720,576,MF_IMAGE_FOURCC('Y','U','Y','2'),16,15,25,1,3,5,4,2},      /* PAL */
        {720,480,MF_IMAGE_FOURCC('N','V','1','2'),8,9,30000,1001,7,5,5,2},  /* DVD NTSC */
        {720,576,MF_IMAGE_FOURCC('N','V','1','2'),16,15,25,1,7,5,4,2},      /* DVD PAL */
        {720,576,MF_IMAGE_FOURCC('N','V','1','2'),16,15,25,1,4,6,4,2},      /* DV PAL */
        {720,480,MF_IMAGE_FOURCC('Y','4','1','P'),8,9,30000,1001,4,5,5,2},  /* DV NTSC */
        {704,480,MF_IMAGE_FOURCC('N','V','1','2'),10,11,30000,1001,3,5,5,2},/* ATSC 480i */
        {1920,1080,MF_IMAGE_FOURCC('N','V','1','2'),1,1,30000,1001,3,5,2,1},/* ATSC 1080i */
        {1280,720,MF_IMAGE_FOURCC('N','V','1','2'),1,1,60000,1001,2,13,2,1}  /* ATSC 720p */
    };
    if(!output)return MF_IMAGE_POINTER;
    if(!format || format>sizeof standards/sizeof standards[0])return MF_IMAGE_INVALID;
    const MfStandardVideoLayout *profile=&standards[format-1];
    mf_video_init_surface(output,profile->format,profile->width,profile->height);
    mf_video_write32(output+16,profile->pixel_numerator);
    mf_video_write32(output+20,profile->pixel_denominator);
    mf_video_write32(output+24,profile->chroma);
    mf_video_write32(output+28,profile->interlace);
    mf_video_write32(output+32,5); /* BT.709 與 BT.601 的基準轉換曲線 */
    mf_video_write32(output+36,profile->primaries);
    mf_video_write32(output+40,profile->matrix);
    mf_video_write32(output+48,profile->frame_numerator);
    mf_video_write32(output+52,profile->frame_denominator);
    mf_video_write32(output+56,2); /* 16–235 */
    mf_video_write32(output+68,profile->width); /* GeometricAperture.Area */
    mf_video_write32(output+72,profile->height);
    return 0;
}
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

typedef enum {
    MF_BLOCK_UNKNOWN, MF_BLOCK_VIDEO_INFO, MF_BLOCK_WAVE, MF_BLOCK_MPEG1, MF_BLOCK_MPEG_STREAMS,
    MF_BLOCK_DV, MF_BLOCK_VIDEO_INFO2, MF_BLOCK_MPEG2, MF_BLOCK_MF_VIDEO
} MfMediaBlockKind;

static inline MfMediaBlockKind mf_media_block_kind(const MfImageByte *guid)
{
    const MfImageWord prefix=mf_video_read32(guid);
    static const MfImageWord direct_show_tail[]={0x11cec356U,0xaa0001bfU,0x5a595500U};
    if(prefix>=0x05589f80U && prefix<=0x05589f84U && mf_video_read32(guid+4)==direct_show_tail[0] &&
       mf_video_read32(guid+8)==direct_show_tail[1] && mf_video_read32(guid+12)==direct_show_tail[2])
        return (MfMediaBlockKind)(MF_BLOCK_VIDEO_INFO+prefix-0x05589f80U);
    if(prefix==0xf72a76a0U && mf_video_read32(guid+4)==0x11d0eb0aU &&
       mf_video_read32(guid+8)==0x0000e4acU && mf_video_read32(guid+12)==0xba16ccc0U)return MF_BLOCK_VIDEO_INFO2;
    if(prefix==0xe06d80e3U && mf_video_read32(guid+4)==0x11cfdb46U &&
       mf_video_read32(guid+8)==0x8000d1b4U && mf_video_read32(guid+12)==0xeabb6c5fU)return MF_BLOCK_MPEG2;
    if(prefix==0xaed4ab2dU && mf_video_read32(guid+4)==0x43cb7326U &&
       mf_video_read32(guid+8)==0x79c86494U && mf_video_read32(guid+12)==0x3dc4b9caU)return MF_BLOCK_MF_VIDEO;
    return MF_BLOCK_UNKNOWN;
}

typedef int (*MfMediaBlockReader)(const void *context, MfImageWord offset, MfImageByte *bytes, unsigned size);

static inline MfImageWord mf_media_validate(MfMediaBlockKind kind, MfMediaBlockReader read, const void *context,
                                           MfImageWord size, int x86)
{
    const MfImageWord unsupported=0xc00d3e98U;
    if(kind==MF_BLOCK_UNKNOWN)return unsupported;
    if(!context)return MF_IMAGE_TYPE;
    MfImageByte field[40];
    if(kind==MF_BLOCK_DV)return size>=32?0:MF_IMAGE_TYPE;
    if(kind==MF_BLOCK_WAVE){
        if(size<16 || !read(context,0,field,2))return MF_IMAGE_TYPE;
        const unsigned tag=(unsigned)field[0]|(unsigned)field[1]<<8;
        if(tag==1)return 0; /* PCM 可使用不含 cbSize 的 PCMWAVEFORMAT。 */
        if(size<18 || !read(context,16,field,2))return MF_IMAGE_TYPE;
        const unsigned extra=(unsigned)field[0]|(unsigned)field[1]<<8;
        if(tag==0xfffe && extra<22)return MF_IMAGE_TYPE; /* WAVE_FORMAT_EXTENSIBLE */
        return extra<=size-18?0:MF_IMAGE_TYPE;
    }
    if(kind==MF_BLOCK_MF_VIDEO){
        if(size<MF_VIDEO_FORMAT_SIZE || !read(context,0,field,4))return MF_IMAGE_TYPE;
        const MfImageWord declared=mf_video_read32(field);
        if(declared<MF_VIDEO_FORMAT_SIZE || declared>size || !read(context,164,field,4))return MF_IMAGE_TYPE;
        const MfImageWord colors=mf_video_read32(field);
        return colors<=256 && colors<=(declared-168)/4?0:MF_IMAGE_TYPE;
    }
    if(kind==MF_BLOCK_MPEG_STREAMS){
        /* AM_MPEGSYSTEMTYPE 的內嵌記錄各自包含 AM_MEDIA_TYPE 與其格式資料。 */
        if(size<8 || !read(context,4,field,4))return MF_IMAGE_TYPE;
        const MfImageWord count=mf_video_read32(field),entry=x86?80:96;
        if(count>(size-8)/entry)return MF_IMAGE_TYPE;
        MfImageWord offset=8;
        for(MfImageWord index=0;index<count;++index){
            if(entry>size-offset || !read(context,offset+(x86?72:80),field,4))return MF_IMAGE_TYPE;
            const MfImageWord length=mf_video_read32(field);
            offset+=entry;
            if(length>size-offset)return MF_IMAGE_TYPE;
            offset+=length;
        }
        return 0;
    }
    const unsigned bitmap=(kind==MF_BLOCK_VIDEO_INFO2 || kind==MF_BLOCK_MPEG2)?72:48;
    if(size<bitmap+40 || !read(context,bitmap,field,40))return MF_IMAGE_TYPE;
    MfImageWord bitmap_size=0;
    if(mf_bitmap_required_bytes(field,&bitmap_size) || bitmap_size>size-bitmap)return MF_IMAGE_TYPE;
    if(kind==MF_BLOCK_MPEG1 || kind==MF_BLOCK_MPEG2){
        const unsigned sequence=kind==MF_BLOCK_MPEG1?96:132;
        if(size<sequence || !read(context,bitmap+44,field,4) || mf_video_read32(field)>size-sequence)return MF_IMAGE_TYPE;
    }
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
