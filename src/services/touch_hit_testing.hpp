#pragma once
// 觸控命中測試的鄰近評估（user32 EvaluateProximityToRect／EvaluateProximityToPolygon／PackTouchHitTestingProximityEvaluation）。
// 純運算：輸入為 TOUCH_HIT_TESTING_INPUT 的接觸點與接觸範圍，輸出 TOUCH_HIT_TESTING_PROXIMITY_EVALUATION 的分數與調整後的點。
// 分數 0（TOUCH_HIT_TESTING_PROXIMITY_CLOSEST）表示接觸點落在控制項內；不在內部時，調整點是控制項與接觸範圍交集中最接近接觸點的
// 像素，分數依距離相對於接觸點到接觸範圍最遠角落的比例換算到 1～0xFFE；交集為空時為 0xFFF（TOUCH_HIT_TESTING_PROXIMITY_FARTHEST）。
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

namespace x64arm::touch_hit_testing {
struct Point {std::int32_t x{},y{};};
struct Rect {std::int32_t left{},top{},right{},bottom{};bool empty()const{return right<=left || bottom<=top;}};
struct Input {Point point;Rect contact;};
struct Evaluation {std::uint16_t score{};Point adjusted;};
inline constexpr std::uint16_t closest=0,farthest=0xfff;

// 接觸範圍：優先用未被遮蔽的範圍，空白時退回完整範圍。
inline Rect contact_area(const Rect& bounding,const Rect& non_occluded){return non_occluded.empty()?bounding:non_occluded;}

inline std::uint16_t score_for(const Input& input,double distance){
    const auto corner=[&](std::int32_t x,std::int32_t y){return std::hypot(double(x)-input.point.x,double(y)-input.point.y);};
    const auto& c=input.contact;
    const double reach=std::max({corner(c.left,c.top),corner(c.right,c.top),corner(c.left,c.bottom),corner(c.right,c.bottom),1.0});
    const auto scaled=std::lround(distance*double(farthest)/reach);
    return static_cast<std::uint16_t>(std::clamp<long>(scaled,1,farthest-1));
}

inline Evaluation evaluate_rect(const Rect& control,const Input& input){
    const auto& p=input.point;
    if(!control.empty() && p.x>=control.left && p.x<control.right && p.y>=control.top && p.y<control.bottom)return {closest,p};
    const Rect target{std::max(control.left,input.contact.left),std::max(control.top,input.contact.top),
                      std::min(control.right,input.contact.right),std::min(control.bottom,input.contact.bottom)};
    if(target.empty())return {farthest,p};
    const Point adjusted{std::clamp(p.x,target.left,target.right-1),std::clamp(p.y,target.top,target.bottom-1)};
    return {score_for(input,std::hypot(double(adjusted.x)-p.x,double(adjusted.y)-p.y)),adjusted};
}

// 偶奇規則；落在邊上視為內部（與命中測試的「接觸到邊界即命中」一致）。
inline bool inside_polygon(std::span<const Point> polygon,double x,double y){
    bool inside=false;
    for(std::size_t i=0,j=polygon.size()-1;i<polygon.size();j=i++){
        const double xi=polygon[i].x,yi=polygon[i].y,xj=polygon[j].x,yj=polygon[j].y;
        const double cross=(xj-xi)*(y-yi)-(yj-yi)*(x-xi);
        if(std::abs(cross)<1e-9 && x>=std::min(xi,xj) && x<=std::max(xi,xj) && y>=std::min(yi,yj) && y<=std::max(yi,yj))return true;
        if((yi>y)!=(yj>y) && x<(xj-xi)*(y-yi)/(yj-yi)+xi)inside=!inside;
    }
    return inside;
}

inline Evaluation evaluate_polygon(std::span<const Point> polygon,const Input& input){
    const auto& p=input.point;
    if(polygon.size()<3)return {farthest,p};
    if(inside_polygon(polygon,p.x,p.y))return {closest,p};
    // 接觸點在多邊形外時，多邊形∩接觸範圍中最近的點落在（多邊形邊界∩接觸範圍）∪（接觸範圍邊界∩多邊形）上：先逐邊以 Liang–Barsky
    // 裁成接觸範圍內的線段取最近點，再補接觸範圍四邊上離接觸點最近的點與四角中落在多邊形內者（接觸點在接觸範圍外時需要）。
    const auto& c=input.contact;const double cl=c.left,ct=c.top,cr=c.right-1.0,cb=c.bottom-1.0;
    if(c.empty())return {farthest,p};
    double best=std::numeric_limits<double>::infinity(),bx=0,by=0;
    for(std::size_t i=0;i<polygon.size();++i){
        const auto& a=polygon[i];const auto& b=polygon[(i+1)%polygon.size()];
        double x0=a.x,y0=a.y;const double dx=double(b.x)-a.x,dy=double(b.y)-a.y;
        double t0=0,t1=1;bool visible=true;
        const auto clip=[&](double pp,double q){
            if(pp==0){if(q<0)visible=false;return;}
            const double r=q/pp;
            if(pp<0){if(r>t1)visible=false;else if(r>t0)t0=r;}
            else {if(r<t0)visible=false;else if(r<t1)t1=r;}
        };
        clip(-dx,x0-cl);if(visible)clip(dx,cr-x0);if(visible)clip(-dy,y0-ct);if(visible)clip(dy,cb-y0);
        if(!visible)continue;
        const double sx=x0+t0*dx,sy=y0+t0*dy,ex=x0+t1*dx,ey=y0+t1*dy,lx=ex-sx,ly=ey-sy,len=lx*lx+ly*ly;
        const double t=len>0?std::clamp(((p.x-sx)*lx+(p.y-sy)*ly)/len,0.0,1.0):0.0;
        const double qx=sx+t*lx,qy=sy+t*ly,d=std::hypot(qx-p.x,qy-p.y);
        if(d<best){best=d;bx=qx;by=qy;}
    }
    const auto consider=[&](double x,double y){
        if(!inside_polygon(polygon,x,y))return;
        const double d=std::hypot(x-p.x,y-p.y);if(d<best){best=d;bx=x;by=y;}
    };
    const double px=std::clamp<double>(p.x,cl,cr),py=std::clamp<double>(p.y,ct,cb);
    consider(px,ct);consider(px,cb);consider(cl,py);consider(cr,py);
    consider(cl,ct);consider(cr,ct);consider(cl,cb);consider(cr,cb);
    if(!std::isfinite(best))return {farthest,p};
    // 取整後可能差一個像素落在外面：在 3×3 鄰域中選仍在多邊形與接觸範圍內、離接觸點最近的像素。
    const auto rx=static_cast<std::int32_t>(std::lround(bx)),ry=static_cast<std::int32_t>(std::lround(by));
    Point adjusted{rx,ry};double nearest=std::numeric_limits<double>::infinity();
    for(int oy=-1;oy<=1;++oy)for(int ox=-1;ox<=1;++ox){
        const std::int32_t x=rx+ox,y=ry+oy;
        if(x<c.left || x>=c.right || y<c.top || y>=c.bottom || !inside_polygon(polygon,x,y))continue;
        const double d=std::hypot(double(x)-p.x,double(y)-p.y);
        if(d<nearest){nearest=d;adjusted={x,y};}
    }
    if(!std::isfinite(nearest))nearest=std::hypot(double(rx)-p.x,double(ry)-p.y);
    return {score_for(input,nearest),adjusted};
}

// WM_TOUCHHITTESTING 的回傳值：Windows 未公開打包格式，本引擎（唯一的解讀者）定為
// 位元 0～11 分數、12～21 調整點相對接觸點的 dx、22～31 dy（各為 10 位元有號數，截在 -512～511）。
inline std::uint32_t pack(const Input& input,const Evaluation& evaluation){
    const auto delta=[](std::int64_t value){return static_cast<std::uint32_t>(std::clamp<std::int64_t>(value,-512,511))&0x3ffU;};
    return (std::uint32_t{evaluation.score}&0xfffU)|(delta(std::int64_t{evaluation.adjusted.x}-input.point.x)<<12)|
           (delta(std::int64_t{evaluation.adjusted.y}-input.point.y)<<22);
}
}
