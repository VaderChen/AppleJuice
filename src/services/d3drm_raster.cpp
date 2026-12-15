// Direct3D Retained Mode 的 CPU 點陣化（見 d3drm_raster.hpp）。
#include "d3drm_raster.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace x64arm::d3drm::raster {
namespace {
constexpr float near_w=1e-5f;

Vertex lerp(const Vertex& a,const Vertex& b,float t){
    Vertex r;
    const auto mix=[t](float x,float y){return x+(y-x)*t;};
    r.x=mix(a.x,b.x);r.y=mix(a.y,b.y);r.z=mix(a.z,b.z);r.w=mix(a.w,b.w);
    r.r=mix(a.r,b.r);r.g=mix(a.g,b.g);r.b=mix(a.b,b.b);r.a=mix(a.a,b.a);
    r.sr=mix(a.sr,b.sr);r.sg=mix(a.sg,b.sg);r.sb=mix(a.sb,b.sb);
    r.u=mix(a.u,b.u);r.v=mix(a.v,b.v);r.fog=mix(a.fog,b.fog);
    return r;
}
float distance(const Plane& p,const Vertex& v){return p.a*v.x+p.b*v.y+p.c*v.z+p.d*v.w;}
// Sutherland–Hodgman：依序對各平面裁切凸多邊形。
std::vector<Vertex> clip_polygon(std::vector<Vertex> poly,const std::vector<Plane>& planes){
    std::vector<Vertex> out;
    for(const auto& plane:planes){
        if(poly.empty())break;
        out.clear();
        for(std::size_t i=0;i<poly.size();++i){
            const auto& a=poly[i];const auto& b=poly[(i+1)%poly.size()];
            const float da=distance(plane,a),db=distance(plane,b);
            if(da>=0)out.push_back(a);
            // 只在兩點確實位於平面兩側時插入交點（頂點恰在平面上時不產生重複頂點）。
            if((da>0 && db<0) || (da<0 && db>0)){const float t=da/(da-db);out.push_back(lerp(a,b,t));}
        }
        poly.swap(out);
    }
    return poly;
}
std::vector<Plane> frustum(const State& s){
    // w>=0（呼叫端先把 w 位移 ε，等於 w>=ε）、z>=0、z<=w。
    std::vector<Plane> planes{{0,0,0,1},{0,0,1,0},{0,0,-1,1}};
    planes.insert(planes.end(),s.planes.begin(),s.planes.end());
    // x、y 也裁切到稍大於螢幕的範圍，避免極端座標溢位。
    planes.push_back({1,0,0,4});planes.push_back({-1,0,0,4});planes.push_back({0,1,0,4});planes.push_back({0,-1,0,4});
    return planes;
}
struct Screen {float x,y,z,iw;Vertex v;};
Screen project(const Target& t,const Vertex& v){
    const float w=std::max(v.w,near_w),iw=1.0f/w;
    Screen s;
    s.x=static_cast<float>(t.x0)+(v.x*iw+1.0f)*0.5f*static_cast<float>(t.x1-t.x0);
    s.y=static_cast<float>(t.y0)+(1.0f-v.y*iw)*0.5f*static_cast<float>(t.y1-t.y0);
    s.z=std::clamp(v.z*iw,0.0f,1.0f);s.iw=iw;s.v=v;
    return s;
}
float to_unit(std::uint32_t c,unsigned shift){return static_cast<float>((c>>shift)&255U)/255.0f;}
std::uint32_t pack(float r,float g,float b,float a){
    const auto q=[](float x){return static_cast<std::uint32_t>(std::lround(std::clamp(x,0.0f,1.0f)*255.0f));};
    return q(a)<<24|q(r)<<16|q(g)<<8|q(b);
}
std::uint32_t texel(const Texture& t,int x,int y){
    x%=t.width;if(x<0)x+=t.width;
    y%=t.height;if(y<0)y+=t.height;
    return t.pixels[static_cast<std::size_t>(y)*static_cast<std::size_t>(t.width)+static_cast<std::size_t>(x)];
}
// 取樣：回傳 ARGB 與是否透明（色鍵）。
bool sample(const Texture& t,float u,float v,std::array<float,4>& out){
    const float fx=u*static_cast<float>(t.width)-0.5f,fy=v*static_cast<float>(t.height)-0.5f;
    if(!t.bilinear){
        const auto c=texel(t,static_cast<int>(std::floor(fx+0.5f)),static_cast<int>(std::floor(fy+0.5f)));
        if(t.color_key && (c&0xffffffU)==(t.key&0xffffffU))return false;
        out={to_unit(c,16),to_unit(c,8),to_unit(c,0),t.alpha?to_unit(c,24):1.0f};
        return true;
    }
    const int x0=static_cast<int>(std::floor(fx)),y0=static_cast<int>(std::floor(fy));
    const float ax=fx-static_cast<float>(x0),ay=fy-static_cast<float>(y0);
    std::array<float,4> acc{};float weight=0;
    for(int k=0;k<4;++k){
        const auto c=texel(t,x0+(k&1),y0+(k>>1));
        const float wgt=((k&1)?ax:1-ax)*((k>>1)?ay:1-ay);
        if(t.color_key && (c&0xffffffU)==(t.key&0xffffffU))continue;
        acc[0]+=to_unit(c,16)*wgt;acc[1]+=to_unit(c,8)*wgt;acc[2]+=to_unit(c,0)*wgt;acc[3]+=(t.alpha?to_unit(c,24):1.0f)*wgt;weight+=wgt;
    }
    if(weight<0.5f)return false;
    for(auto& x:acc)x/=weight;
    return true;
}
void shade_pixel(const Target& t,const State& s,int x,int y,float z,const Vertex& v){
    const auto at=static_cast<std::size_t>(y)*static_cast<std::size_t>(t.width)+static_cast<std::size_t>(x);
    if(s.depth_test && t.depth && z>t.depth[at])return;
    float r=v.r,g=v.g,b=v.b,a=v.a;
    if(s.texture && s.texture->pixels){
        std::array<float,4> tex{};
        if(!sample(*s.texture,v.u,v.v,tex))return;
        r*=tex[0];g*=tex[1];b*=tex[2];a*=tex[3];
    }
    r+=v.sr;g+=v.sg;b+=v.sb;
    if(s.fog){
        const float f=std::clamp(v.fog,0.0f,1.0f);
        r=r*f+to_unit(s.fog_color,16)*(1-f);g=g*f+to_unit(s.fog_color,8)*(1-f);b=b*f+to_unit(s.fog_color,0)*(1-f);
    }
    auto& dst=t.color[at];
    if((s.blend || (s.texture && s.texture->alpha)) && a<1.0f){
        if(a<=0.0f)return;
        r=r*a+to_unit(dst,16)*(1-a);g=g*a+to_unit(dst,8)*(1-a);b=b*a+to_unit(dst,0)*(1-a);
        dst=pack(r,g,b,1);
    }else dst=pack(r,g,b,1);
    if(s.depth_write && t.depth)t.depth[at]=z;
}
// 透視校正內插：以 1/w 加權。
Vertex interpolate(const Screen& a,const Screen& b,const Screen& c,float l0,float l1,float l2,bool flat){
    const float iw=l0*a.iw+l1*b.iw+l2*c.iw;
    const float k0=l0*a.iw/iw,k1=l1*b.iw/iw,k2=l2*c.iw/iw;
    Vertex v;
    const auto mix=[&](float Vertex::*f){return a.v.*f*k0+b.v.*f*k1+c.v.*f*k2;};
    v.u=mix(&Vertex::u);v.v=mix(&Vertex::v);v.fog=mix(&Vertex::fog);
    if(flat){v.r=a.v.r;v.g=a.v.g;v.b=a.v.b;v.a=a.v.a;v.sr=a.v.sr;v.sg=a.v.sg;v.sb=a.v.sb;}
    else{v.r=mix(&Vertex::r);v.g=mix(&Vertex::g);v.b=mix(&Vertex::b);v.a=mix(&Vertex::a);v.sr=mix(&Vertex::sr);v.sg=mix(&Vertex::sg);v.sb=mix(&Vertex::sb);}
    return v;
}
void fill_triangle(const Target& t,const State& s,const Screen& a,const Screen& b,const Screen& c){
    const float area=(b.x-a.x)*(c.y-a.y)-(c.x-a.x)*(b.y-a.y);
    if(std::fabs(area)<1e-12f)return;
    const int minx=std::max(t.x0,static_cast<int>(std::floor(std::min({a.x,b.x,c.x}))));
    const int maxx=std::min(t.x1-1,static_cast<int>(std::ceil(std::max({a.x,b.x,c.x}))));
    const int miny=std::max(t.y0,static_cast<int>(std::floor(std::min({a.y,b.y,c.y}))));
    const int maxy=std::min(t.y1-1,static_cast<int>(std::ceil(std::max({a.y,b.y,c.y}))));
    if(minx>maxx || miny>maxy)return;
    const float inv=1.0f/area;
    // 左上規則：邊上的像素只屬於一個三角形。
    const auto edge=[&](const Screen& p,const Screen& q,float x,float y){return (q.x-p.x)*(y-p.y)-(x-p.x)*(q.y-p.y);};
    const auto top_left=[&](const Screen& p,const Screen& q){
        const float dy=q.y-p.y,dx=q.x-p.x;
        return area>0?(dy<0 || (dy==0 && dx>0)):(dy>0 || (dy==0 && dx<0));
    };
    const bool tl0=top_left(b,c),tl1=top_left(c,a),tl2=top_left(a,b);
    for(int y=miny;y<=maxy;++y){
        const float py=static_cast<float>(y)+0.5f;
        for(int x=minx;x<=maxx;++x){
            const float px=static_cast<float>(x)+0.5f;
            float w0=edge(b,c,px,py)*inv,w1=edge(c,a,px,py)*inv,w2=edge(a,b,px,py)*inv;
            const auto inside=[](float w,bool tl){return w>0 || (w==0 && tl);};
            if(!inside(w0,tl0) || !inside(w1,tl1) || !inside(w2,tl2))continue;
            const float z=w0*a.z+w1*b.z+w2*c.z;
            shade_pixel(t,s,x,y,z,interpolate(a,b,c,w0,w1,w2,s.flat));
        }
    }
}
void draw_line(const Target& t,const State& s,const Screen& a,const Screen& b){
    const float dx=b.x-a.x,dy=b.y-a.y;
    const int steps=std::max(1,static_cast<int>(std::ceil(std::max(std::fabs(dx),std::fabs(dy)))));
    if(steps>1<<16)return;
    for(int i=0;i<=steps;++i){
        const float k=static_cast<float>(i)/static_cast<float>(steps);
        const int x=static_cast<int>(std::floor(a.x+dx*k)),y=static_cast<int>(std::floor(a.y+dy*k));
        if(x<t.x0 || x>=t.x1 || y<t.y0 || y>=t.y1)continue;
        shade_pixel(t,s,x,y,a.z+(b.z-a.z)*k,interpolate(a,b,b,1-k,k,0,s.flat));
    }
}
void draw_point(const Target& t,const State& s,const Screen& a){
    const int x=static_cast<int>(std::floor(a.x)),y=static_cast<int>(std::floor(a.y));
    if(x<t.x0 || x>=t.x1 || y<t.y0 || y>=t.y1)return;
    shade_pixel(t,s,x,y,a.z,a.v);
}
}

void clear(const Target& t,bool color,std::uint32_t value,bool depth){
    if(t.gpu && t.gpu->usable())t.gpu->clear(t,color,value,depth);
    if(t.gpu){if(t.gpu->usable())return;t.gpu->recover(t);} // GPU 失敗：接手保存的內容後由 CPU 完成
    for(int y=std::max(t.y0,0);y<std::min(t.y1,t.height);++y)
        for(int x=std::max(t.x0,0);x<std::min(t.x1,t.width);++x){
            const auto at=static_cast<std::size_t>(y)*static_cast<std::size_t>(t.width)+static_cast<std::size_t>(x);
            if(color)t.color[at]=value|0xff000000U;
            if(depth && t.depth)t.depth[at]=1.0f;
        }
}

std::uint32_t draw(const Target& t,const State& s,std::span<const Vertex> vertices,std::span<const std::uint32_t> indices){
    if(!t.color || t.x1<=t.x0 || t.y1<=t.y0)return 0;
    const auto planes=frustum(s);
    std::uint32_t drawn=0;
    for(std::size_t i=0;i+2<indices.size();i+=3){
        if(indices[i]>=vertices.size() || indices[i+1]>=vertices.size() || indices[i+2]>=vertices.size())continue;
        std::vector<Vertex> poly{vertices[indices[i]],vertices[indices[i+1]],vertices[indices[i+2]]};
        // w 必須大於 ε：把 w>=0 平面位移成 w>=ε。
        for(auto& v:poly)v.w-=near_w;
        poly=clip_polygon(std::move(poly),planes);
        for(auto& v:poly)v.w+=near_w;
        if(poly.size()<3)continue;
        std::vector<Screen> sp;sp.reserve(poly.size());
        for(const auto& v:poly)sp.push_back(project(t,v));
        // 背面剔除以裁切後整個多邊形的有號面積判斷（y 向下時順時針為正）。
        float area=0;
        for(std::size_t k=0;k<sp.size();++k){const auto& p=sp[k];const auto& q=sp[(k+1)%sp.size()];area+=p.x*q.y-q.x*p.y;}
        if(s.cull==Cull::CounterClockwise && area<=0)continue;
        if(s.cull==Cull::Clockwise && area>=0)continue;
        ++drawn;
        if(t.gpu && t.gpu->usable()){
            // GPU 填色：裁切與剔除結果相同，只把逐像素工作交給 Metal。
            if(s.flat)for(auto& v:poly){v.r=vertices[indices[i]].r;v.g=vertices[indices[i]].g;v.b=vertices[indices[i]].b;v.a=vertices[indices[i]].a;
                v.sr=vertices[indices[i]].sr;v.sg=vertices[indices[i]].sg;v.sb=vertices[indices[i]].sb;}
            t.gpu->polygon(t,s,poly);
            if(t.gpu->usable())continue;
        }
        if(t.gpu)t.gpu->recover(t);
        // 平面著色時整個多邊形沿用原始第一個頂點的顏色。
        if(s.flat)for(auto& p:sp){p.v.r=vertices[indices[i]].r;p.v.g=vertices[indices[i]].g;p.v.b=vertices[indices[i]].b;p.v.a=vertices[indices[i]].a;
            p.v.sr=vertices[indices[i]].sr;p.v.sg=vertices[indices[i]].sg;p.v.sb=vertices[indices[i]].sb;}
        switch(s.fill){
        case Fill::Solid:for(std::size_t k=1;k+1<sp.size();++k)fill_triangle(t,s,sp[0],sp[k],sp[k+1]);break;
        case Fill::Wireframe:for(std::size_t k=0;k<sp.size();++k)draw_line(t,s,sp[k],sp[(k+1)%sp.size()]);break;
        case Fill::Points:for(const auto& p:sp)draw_point(t,s,p);break;
        }
    }
    return drawn;
}

void draw_polygon_cpu(const Target& t,const State& s,std::span<const Vertex> poly){
    if(!t.color || t.x1<=t.x0 || t.y1<=t.y0 || poly.empty())return;
    std::vector<Screen> sp;sp.reserve(poly.size());
    for(const auto& v:poly)sp.push_back(project(t,v));
    switch(s.fill){
    case Fill::Solid:for(std::size_t k=1;k+1<sp.size();++k)fill_triangle(t,s,sp[0],sp[k],sp[k+1]);break;
    case Fill::Wireframe:if(sp.size()>=2)for(std::size_t k=0;k<sp.size();++k)draw_line(t,s,sp[k],sp[(k+1)%sp.size()]);break;
    case Fill::Points:for(const auto& p:sp)draw_point(t,s,p);break;
    }
}
void blit_scaled(const Target& t,const std::uint32_t* pixels,int width,int height){
    if(!pixels || width<=0 || height<=0)return;
    const int w=t.x1-t.x0,h=t.y1-t.y0;
    if(w<=0 || h<=0)return;
    if(t.gpu && t.gpu->usable())t.gpu->blit(t,pixels,width,height);
    if(t.gpu){if(t.gpu->usable())return;t.gpu->recover(t);}
    for(int y=std::max(t.y0,0);y<std::min(t.y1,t.height);++y){
        const int sy=std::min(height-1,static_cast<int>(static_cast<long long>(y-t.y0)*height/h));
        for(int x=std::max(t.x0,0);x<std::min(t.x1,t.width);++x){
            const int sx=std::min(width-1,static_cast<int>(static_cast<long long>(x-t.x0)*width/w));
            t.color[static_cast<std::size_t>(y)*static_cast<std::size_t>(t.width)+static_cast<std::size_t>(x)]=
                pixels[static_cast<std::size_t>(sy)*static_cast<std::size_t>(width)+static_cast<std::size_t>(sx)]|0xff000000U;
        }
    }
}
}
