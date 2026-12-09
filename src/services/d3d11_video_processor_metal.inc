R"msl(
struct VideoProcessorParameters {
    uint4 pixels;        // 來源 width、height、stride、格式
    uint4 options;       // x 像素旗標、y 亮度平面列數、z 模式旗標、w 順時針旋轉（90° 的倍數）
    float4 source;       // 來源矩形（來源像素）
    float4 destination;  // 串流的目的矩形（輸出像素）
    float4 target;       // 輸出目標矩形；以外的像素保留原內容
    float4 background;   // 背景色（輸出色彩空間）
    float4 blend;        // x 串流的平面 alpha、y 輸出 alpha 的來源（0 不透明、1 背景、2 保留原值、3 本串流）
};

// 模式旗標：1 第一層（目標矩形內以背景色為底）、2 沒有串流（只填背景）、4 來源 RGB 為 16～235、8 輸出 RGB 為 16～235。
kernel void process_video(constant VideoProcessorParameters& p [[buffer(0)]],
                          device const uchar *bytes [[buffer(1)]],
                          texture2d<float,access::read> previous [[texture(0)]],
                          texture2d<float,access::write> output [[texture(1)]],
                          uint2 pixel [[thread_position_in_grid]]) {
    if (pixel.x>=output.get_width() || pixel.y>=output.get_height()) return;
    const float4 before=previous.read(pixel);
    const float2 center=float2(pixel)+0.5;
    if (any(center<p.target.xy) || any(center>=p.target.zw)) { output.write(before,pixel); return; }
    const uint mode=p.options.z;
    float4 color=(mode & 1) ? p.background : before;
    float coverage=0;
    const float2 offset=center-p.destination.xy;
    const float2 extent=p.destination.zw-p.destination.xy;
    if (!(mode & 2) && all(offset>=0) && all(offset<extent)) {
        float2 t=offset/extent;
        switch (p.options.w & 3) {
        case 1: t=float2(t.y,1-t.x); break;
        case 2: t=1-t; break;
        case 3: t=float2(1-t.y,t.x); break;
        default: break;
        }
        const float2 low=p.source.xy, high=max(p.source.zw-1,p.source.xy);
        const float2 index=clamp(mix(p.source.xy,p.source.zw,t)-0.5,low,high);
        const uint2 first=uint2(index), last=min(first+1,uint2(high));
        const float2 amount=fract(index);
        const float4 top=mix(unpack_video_pixel(bytes,first,p.pixels,p.options.x,p.options.y),
                             unpack_video_pixel(bytes,uint2(last.x,first.y),p.pixels,p.options.x,p.options.y),amount.x);
        const float4 bottom=mix(unpack_video_pixel(bytes,uint2(first.x,last.y),p.pixels,p.options.x,p.options.y),
                                unpack_video_pixel(bytes,last,p.pixels,p.options.x,p.options.y),amount.x);
        float4 source=mix(top,bottom,amount.y);
        if (mode & 4) source.rgb=saturate((source.rgb-16.0/255.0)*(255.0/219.0));
        if (mode & 8) source.rgb=source.rgb*(219.0/255.0)+16.0/255.0;
        coverage=source.a*p.blend.x;
        color.rgb=mix(color.rgb,source.rgb,coverage);
    }
    const uint action=uint(p.blend.y);
    color.a=action==0 ? 1.0 : action==1 ? p.background.a : action==2 ? before.a : coverage;
    output.write(color,pixel);
}
)msl"
