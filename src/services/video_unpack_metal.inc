R"msl(
#include <metal_stdlib>
using namespace metal;

// 影片像素解包（MF 視訊呈現與 D3D11 影片處理器共用）。
// pixels：width、height、stride、來源格式；flags：位元 0 由下而上、位元 1 全範圍、位元 2 BT.709；plane_rows：亮度平面列數。
float4 unpack_video_pixel(device const uchar *bytes, uint2 coordinate, uint4 pixels, uint flags, uint plane_rows) {
    const uint width=pixels.x, height=pixels.y, stride=pixels.z, format=pixels.w;
    const uint x=coordinate.x, y=(flags & 1) ? height-1-coordinate.y : coordinate.y;
    const uint row=y*stride;
    if (format <= 1 || format >= 7) {
        // 0 BGRX、1 BGRA、7 BGR24、8 RGBA、9 RGBX。
        const uint offset=row + x*(format==7 ? 3 : 4);
        const float alpha=(format==1 || format==8) ? float(bytes[offset+3])/255.0 : 1.0;
        const float3 color=float3(bytes[offset+2],bytes[offset+1],bytes[offset])/255.0;
        return float4(format>=8 ? color.bgr : color,alpha);
    }
    float yy, cb, cr;
    if (format == 3 || format == 4) {
        const uint base=row+(x & ~1u)*2;
        const bool uyvy=format==4;
        yy=bytes[base+2*(x & 1)+(uyvy ? 1 : 0)];
        cb=bytes[base+(uyvy ? 0 : 1)];
        cr=bytes[base+(uyvy ? 2 : 3)];
    } else {
        yy=bytes[row+x];
        const uint luma_size=stride*plane_rows;
        if (format==2) {
            const uint base=luma_size+(y/2)*stride+(x & ~1u);
            cb=bytes[base]; cr=bytes[base+1];
        } else {
            const uint base=luma_size + (y/2)*(stride/2) + x/2;
            const uint second=base+(stride/2)*(plane_rows/2);
            cb=bytes[format==5 ? base : second]; cr=bytes[format==5 ? second : base];
        }
    }
    const bool full=flags & 2, hd=flags & 4;
    const float l=(yy - (full ? 0.0 : 16.0)) / (full ? 255.0 : 219.0);
    const float u=(cb-128.0)/(full ? 255.0 : 224.0), v=(cr-128.0)/(full ? 255.0 : 224.0);
    const float3 rgb=hd ? float3(l+1.5748*v,l-0.187324*u-0.468124*v,l+1.8556*u)
        : float3(l+1.402*v,l-0.344136*u-0.714136*v,l+1.772*u);
    return float4(saturate(rgb),1);
}
)msl"
