// XPS 軟體畫布（見 xps_canvas.hpp）。
#include "xps_canvas.hpp"
#include <algorithm>
#include <cmath>

namespace x64arm::xps {
namespace {
constexpr int subsamples=4;
constexpr double coordinate_limit=1e7;
double clamp_coordinate(double v){return std::isfinite(v)?std::clamp(v,-coordinate_limit,coordinate_limit):0.0;}
struct Edge {double x0,y0,x1,y1;int winding;};
}
std::optional<Matrix> Matrix::inverse() const {
    const double det=a*d-b*c;if(!std::isfinite(det) || std::abs(det)<1e-12)return std::nullopt;
    const double ia=d/det,ib=-b/det,ic=-c/det,id=a/det;
    return Matrix{ia,ib,ic,id,-(e*ia+f*ic),-(e*ib+f*id)};
}
double Matrix::scale() const {
    const double sx=std::hypot(a,b),sy=std::hypot(c,d);const double s=std::max(sx,sy);return std::isfinite(s) && s>0?s:1.0;
}
Layer::Layer(int width,int height):width_(std::max(width,0)),height_(std::max(height,0)),
    pixels_(static_cast<std::size_t>(width_)*static_cast<std::size_t>(height_),std::array<float,4>{0,0,0,0}){}
std::array<float,4> Layer::premultiplied(int x,int y) const {
    if(x<0 || y<0 || x>=width_ || y>=height_)return {0,0,0,0};
    return pixels_[static_cast<std::size_t>(y)*static_cast<std::size_t>(width_)+static_cast<std::size_t>(x)];
}
void Layer::fill(const Coverage& coverage,const Paint& paint,float opacity){
    if(coverage.empty() || !(opacity>0))return;
    const int x0=std::max(coverage.x0,0),y0=std::max(coverage.y0,0),x1=std::min(coverage.x1,width_),y1=std::min(coverage.y1,height_);
    for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x){
        const float cov=coverage.at(x,y);if(cov<=0)continue;
        const auto c=paint(x+0.5,y+0.5);const float alpha=std::clamp(c[3],0.0f,1.0f)*std::min(cov,1.0f)*std::min(opacity,1.0f);if(alpha<=0)continue;
        auto& p=pixels_[static_cast<std::size_t>(y)*static_cast<std::size_t>(width_)+static_cast<std::size_t>(x)];
        const float keep=1-alpha;
        for(unsigned i=0;i<3;++i)p[i]=std::clamp(c[i],0.0f,1.0f)*alpha+p[i]*keep;
        p[3]=alpha+p[3]*keep;
    }
}
void Layer::composite(const Layer& source,float opacity,const Coverage* clip,const Paint* mask){
    if(source.width_!=width_ || source.height_!=height_ || !(opacity>0))return;
    const float o=std::min(opacity,1.0f);
    for(int y=0;y<height_;++y)for(int x=0;x<width_;++x){
        const auto i=static_cast<std::size_t>(y)*static_cast<std::size_t>(width_)+static_cast<std::size_t>(x);
        const auto& s=source.pixels_[i];if(s[3]<=0)continue;
        float f=o;if(clip)f*=std::min(clip->at(x,y),1.0f);
        if(mask && f>0)f*=std::clamp((*mask)(x+0.5,y+0.5)[3],0.0f,1.0f);
        if(f<=0)continue;
        auto& d=pixels_[i];const float keep=1-s[3]*f;
        for(unsigned c=0;c<4;++c)d[c]=s[c]*f+d[c]*keep;
    }
}
std::vector<std::uint32_t> Layer::flatten_on_white() const {
    std::vector<std::uint32_t> out(pixels_.size());
    for(std::size_t i=0;i<pixels_.size();++i){
        const auto& p=pixels_[i];std::uint32_t v=0;
        for(unsigned c=0;c<3;++c){const float value=std::clamp(p[c]+(1-std::clamp(p[3],0.0f,1.0f)),0.0f,1.0f);v|=static_cast<std::uint32_t>(std::lround(value*255.0f))<<(8*c);}
        out[i]=v;
    }
    return out;
}
Coverage full(int width,int height){
    Coverage c;c.x0=0;c.y0=0;c.x1=std::max(width,0);c.y1=std::max(height,0);
    c.alpha.assign(static_cast<std::size_t>(c.x1)*static_cast<std::size_t>(c.y1),1.0f);return c;
}
Coverage intersect(const Coverage& a,const Coverage& b){
    Coverage c;c.x0=std::max(a.x0,b.x0);c.y0=std::max(a.y0,b.y0);c.x1=std::min(a.x1,b.x1);c.y1=std::min(a.y1,b.y1);
    if(c.empty()){c.x0=c.y0=c.x1=c.y1=0;return c;}
    c.alpha.resize(static_cast<std::size_t>(c.x1-c.x0)*static_cast<std::size_t>(c.y1-c.y0));
    for(int y=c.y0;y<c.y1;++y)for(int x=c.x0;x<c.x1;++x)
        c.alpha[static_cast<std::size_t>(y-c.y0)*static_cast<std::size_t>(c.x1-c.x0)+static_cast<std::size_t>(x-c.x0)]=a.at(x,y)*b.at(x,y);
    return c;
}
Coverage rasterize(const Shape& shape,int width,int height,const Coverage* clip){
    std::vector<Edge> edges;double minx=coordinate_limit,miny=coordinate_limit,maxx=-coordinate_limit,maxy=-coordinate_limit;
    for(const auto& contour:shape.contours){
        if(contour.size()<2)continue;
        for(std::size_t i=0;i<contour.size();++i){
            const auto& p=contour[i];const auto& q=contour[(i+1)%contour.size()];
            const double px=clamp_coordinate(p.x),py=clamp_coordinate(p.y),qx=clamp_coordinate(q.x),qy=clamp_coordinate(q.y);
            minx=std::min({minx,px,qx});maxx=std::max({maxx,px,qx});miny=std::min({miny,py,qy});maxy=std::max({maxy,py,qy});
            if(py==qy)continue;
            if(py<qy)edges.push_back({px,py,qx,qy,1});else edges.push_back({qx,qy,px,py,-1});
        }
    }
    Coverage out;
    if(edges.empty())return out;
    int x0=static_cast<int>(std::floor(std::max(minx,0.0))),y0=static_cast<int>(std::floor(std::max(miny,0.0)));
    int x1=static_cast<int>(std::ceil(std::min(maxx,static_cast<double>(width)))),y1=static_cast<int>(std::ceil(std::min(maxy,static_cast<double>(height))));
    if(clip){x0=std::max(x0,clip->x0);y0=std::max(y0,clip->y0);x1=std::min(x1,clip->x1);y1=std::min(y1,clip->y1);}
    if(x0>=x1 || y0>=y1)return out;
    out.x0=x0;out.y0=y0;out.x1=x1;out.y1=y1;const auto row_width=static_cast<std::size_t>(x1-x0);
    out.alpha.assign(row_width*static_cast<std::size_t>(y1-y0),0.0f);
    std::sort(edges.begin(),edges.end(),[](const Edge& l,const Edge& r){return l.y0<r.y0;});
    std::vector<double> direct(row_width+1),diff(row_width+2);
    std::vector<std::pair<double,int>> crossings;std::vector<const Edge*> active;std::size_t next=0;
    const double weight=1.0/subsamples;
    for(int y=y0;y<y1;++y){
        std::fill(direct.begin(),direct.end(),0.0);std::fill(diff.begin(),diff.end(),0.0);bool any=false;
        for(int s=0;s<subsamples;++s){
            const double sy=y+(s+0.5)/subsamples;
            while(next<edges.size() && edges[next].y0<=sy)active.push_back(&edges[next++]);
            active.erase(std::remove_if(active.begin(),active.end(),[&](const Edge* e){return e->y1<=sy;}),active.end());
            crossings.clear();
            for(const auto* e:active)if(e->y0<=sy && sy<e->y1){
                const double t=(sy-e->y0)/(e->y1-e->y0);crossings.push_back({e->x0+(e->x1-e->x0)*t,e->winding});
            }
            if(crossings.size()<2)continue;
            std::sort(crossings.begin(),crossings.end(),[](const auto& l,const auto& r){return l.first<r.first;});
            int winding=0;
            for(std::size_t i=0;i+1<crossings.size();++i){
                winding+=shape.even_odd?1:crossings[i].second;
                const bool inside=shape.even_odd?(winding&1)!=0:winding!=0;
                if(!inside)continue;
                const double xa=std::clamp(crossings[i].first,static_cast<double>(x0),static_cast<double>(x1));
                const double xb=std::clamp(crossings[i+1].first,static_cast<double>(x0),static_cast<double>(x1));
                if(xb<=xa)continue;any=true;
                const auto ia=static_cast<std::size_t>(std::floor(xa)-x0),ib=static_cast<std::size_t>(std::floor(xb)-x0);
                if(ia==ib){direct[ia]+=(xb-xa)*weight;continue;}
                direct[ia]+=(x0+static_cast<double>(ia)+1-xa)*weight;diff[ia+1]+=weight;diff[ib]-=weight;
                if(ib<row_width)direct[ib]+=(xb-(x0+static_cast<double>(ib)))*weight;
            }
        }
        if(!any)continue;
        double running=0;auto* row=out.alpha.data()+static_cast<std::size_t>(y-y0)*row_width;
        for(std::size_t x=0;x<row_width;++x){running+=diff[x];row[x]=static_cast<float>(std::clamp(direct[x]+running,0.0,1.0));}
    }
    if(clip)for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x)out.alpha[static_cast<std::size_t>(y-y0)*row_width+static_cast<std::size_t>(x-x0)]*=clip->at(x,y);
    return out;
}
void flatten_quadratic(Contour& out,Point p0,Point p1,Point p2,double tolerance){
    const double dd=std::hypot(p0.x-2*p1.x+p2.x,p0.y-2*p1.y+p2.y);
    const int n=std::clamp(static_cast<int>(std::ceil(std::sqrt(dd/(4*std::max(tolerance,1e-3))))),1,256);
    for(int i=1;i<=n;++i){const double t=static_cast<double>(i)/n,u=1-t;out.push_back({u*u*p0.x+2*u*t*p1.x+t*t*p2.x,u*u*p0.y+2*u*t*p1.y+t*t*p2.y});}
}
void flatten_cubic(Contour& out,Point p0,Point p1,Point p2,Point p3,double tolerance){
    const double d1=std::hypot(p0.x-2*p1.x+p2.x,p0.y-2*p1.y+p2.y),d2=std::hypot(p1.x-2*p2.x+p3.x,p1.y-2*p2.y+p3.y);
    const double dd=std::max(d1,d2);
    const int n=std::clamp(static_cast<int>(std::ceil(std::sqrt(3*dd/(4*std::max(tolerance,1e-3))))),1,512);
    for(int i=1;i<=n;++i){
        const double t=static_cast<double>(i)/n,u=1-t;
        out.push_back({u*u*u*p0.x+3*u*u*t*p1.x+3*u*t*t*p2.x+t*t*t*p3.x,u*u*u*p0.y+3*u*u*t*p1.y+3*u*t*t*p2.y+t*t*t*p3.y});
    }
}
}
