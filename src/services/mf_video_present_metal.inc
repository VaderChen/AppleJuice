R"msl(
struct VideoRenderParameters {
    uint4 pixels;           // width, height, stride, source format
    uint4 options;          // pixel flags, plane rows, overlay, unused
    float4 source;
    float4 destination;
    float4 border;
};

float4 unpack_video(device const uchar *bytes, uint2 coordinate, constant VideoRenderParameters& p) {
    return unpack_video_pixel(bytes,coordinate,p.pixels,p.options.x,p.options.y);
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
