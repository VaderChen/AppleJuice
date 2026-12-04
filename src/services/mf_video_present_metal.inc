R"msl(
#include <metal_stdlib>
using namespace metal;

struct VideoRenderParameters {
    uint4 pixels;           // width, height, stride, source format
    uint4 options;          // pixel flags, plane rows, overlay, unused
    float4 source;
    float4 destination;
    float4 border;
};

float4 unpack_video(device const uchar *bytes, uint2 coordinate, constant VideoRenderParameters& p) {
    const uint width=p.pixels.x, height=p.pixels.y, stride=p.pixels.z, format=p.pixels.w;
    const uint x=coordinate.x, y=(p.options.x & 1) ? height-1-coordinate.y : coordinate.y;
    const uint row=y*stride;
    if (format <= 1 || format == 7) {
        const uint offset=row + x*(format==7 ? 3 : 4);
        const float alpha=format==1 ? float(bytes[offset+3])/255.0 : 1.0;
        return float4(float3(bytes[offset+2],bytes[offset+1],bytes[offset])/255.0,alpha);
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
        const uint luma_size=stride*p.options.y;
        if (format==2) {
            const uint base=luma_size+(y/2)*stride+(x & ~1u);
            cb=bytes[base]; cr=bytes[base+1];
        } else {
            const uint base=luma_size + (y/2)*(stride/2) + x/2;
            const uint second=base+(stride/2)*(p.options.y/2);
            cb=bytes[format==5 ? base : second]; cr=bytes[format==5 ? second : base];
        }
    }
    const bool full=p.options.x & 2, hd=p.options.x & 4;
    const float l=(yy - (full ? 0.0 : 16.0)) / (full ? 255.0 : 219.0);
    const float u=(cb-128.0)/(full ? 255.0 : 224.0), v=(cr-128.0)/(full ? 255.0 : 224.0);
    const float3 rgb=hd ? float3(l+1.5748*v,l-0.187324*u-0.468124*v,l+1.8556*u)
        : float3(l+1.402*v,l-0.344136*u-0.714136*v,l+1.772*u);
    return float4(saturate(rgb),1);
}

kernel void present_video(constant VideoRenderParameters& p [[buffer(0)]],
                          device const uchar *bytes [[buffer(1)]],
                          texture2d<float,access::read> previous [[texture(0)]],
                          texture2d<float,access::write> output [[texture(1)]],
                          uint2 pixel [[thread_position_in_grid]]) {
    if (pixel.x>=output.get_width() || pixel.y>=output.get_height()) return;
    const bool overlay=p.options.z!=0;
    float4 color=overlay ? previous.read(pixel) : p.border;
    const float2 offset=float2(pixel)+0.5-p.destination.xy;
    const float2 extent=p.destination.zw-p.destination.xy;
    if (all(offset>=0) && all(offset<extent)) {
        const float2 uv=mix(p.source.xy,p.source.zw,offset/extent);
        const float2 index=clamp(uv*float2(p.pixels.xy)-0.5,float2(0),float2(p.pixels.xy-1));
        const uint2 first=uint2(index), last=min(first+1,p.pixels.xy-1);
        const float2 amount=fract(index);
        const float4 top=mix(unpack_video(bytes,first,p),unpack_video(bytes,uint2(last.x,first.y),p),amount.x);
        const float4 bottom=mix(unpack_video(bytes,uint2(first.x,last.y),p),unpack_video(bytes,last,p),amount.x);
        const float4 source=mix(top,bottom,amount.y);
        color=float4(overlay ? mix(color.rgb,source.rgb,source.a) : source.rgb,1);
    }
    output.write(color,pixel);
}
)msl"
