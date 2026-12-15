// XPS FixedPage 軟體繪製（見 xps_render.hpp）。
#include "xps_render.hpp"
#include "xps_canvas.hpp"
#include "texture_load.hpp"
#include "x64arm/native_font_data.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_fonts.hpp"
#include "x64arm/windows_gdi_path.hpp"
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <tuple>

namespace x64arm::xps {
namespace {
constexpr std::uint32_t invalid_markup=0x8052000CU,invalid_page_size=0x80520003U,missing_sequence=0x80520108U,
    missing_document=0x8052010AU,missing_page=0x8052010BU,missing_key=0x8052010FU,e_outofmemory=0x8007000EU;
[[noreturn]] void fail(std::uint32_t code,const char* reason){throw PackageError{code,reason};}
constexpr const char* ns_xps="http://schemas.microsoft.com/xps/2005/06";
constexpr const char* ns_oxps="http://schemas.openxps.org/oxps/v1.0";
constexpr const char* ns_mc="http://schemas.openxmlformats.org/markup-compatibility/2006";
constexpr std::string_view rel_fixed_xps="http://schemas.microsoft.com/xps/2005/06/fixedrepresentation";
constexpr std::string_view rel_fixed_oxps="http://schemas.openxps.org/oxps/v1.0/fixedrepresentation";
constexpr int depth_limit=48;
constexpr std::size_t element_limit=4'000'000;

// ---- XML ----
struct Doc {
    xmlDocPtr doc{};std::string part;
    ~Doc(){if(doc)xmlFreeDoc(doc);}
};
std::shared_ptr<Doc> load_doc(const Package& package,const std::string& part_name,std::uint32_t missing){
    const auto* part=package.find(part_name);if(!part)fail(missing,"參照的部分不存在");
    if(part->data.size()>static_cast<std::size_t>(std::numeric_limits<int>::max()))fail(invalid_markup,"XML 過大");
    auto out=std::make_shared<Doc>();out->part=part->name;
    out->doc=xmlReadMemory(reinterpret_cast<const char*>(part->data.data()),static_cast<int>(part->data.size()),nullptr,nullptr,
        XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING);
    if(!out->doc)fail(invalid_markup,"XML 格式錯誤");
    if(out->doc->intSubset || out->doc->extSubset)fail(invalid_markup,"XML 含 DOCTYPE");
    if(!xmlDocGetRootElement(out->doc))fail(invalid_markup,"XML 沒有根元素");
    return out;
}
std::string_view local(const xmlNode* n){return n && n->name?reinterpret_cast<const char*>(n->name):"";}
bool in_ns(const xmlNode* n,const char* ns){return n && n->ns && n->ns->href && !std::strcmp(reinterpret_cast<const char*>(n->ns->href),ns);}
bool xps_element(const xmlNode* n){return n && n->type==XML_ELEMENT_NODE && (in_ns(n,ns_xps) || in_ns(n,ns_oxps));}
std::optional<std::string> attr(xmlNode* n,const char* name){
    xmlChar* v=xmlGetNoNsProp(n,reinterpret_cast<const xmlChar*>(name));if(!v)return std::nullopt;
    std::string out=reinterpret_cast<const char*>(v);xmlFree(v);return out;
}
// x:Key（任何命名空間的 Key 屬性）。
std::optional<std::string> key_of(xmlNode* n){
    for(auto* a=n->properties;a;a=a->next){
        if(!a->ns || std::strcmp(reinterpret_cast<const char*>(a->name),"Key"))continue;
        xmlChar* v=xmlNodeListGetString(n->doc,a->children,1);std::string out=v?reinterpret_cast<const char*>(v):"";if(v)xmlFree(v);return out;
    }
    return std::nullopt;
}
// 子元素中名稱為 name 的屬性元素（例如 Path.Fill）。
xmlNode* property_element(xmlNode* n,std::string_view name){
    for(auto* c=n->children;c;c=c->next)if(c->type==XML_ELEMENT_NODE && local(c)==name)return c;
    return nullptr;
}
xmlNode* first_element(xmlNode* n){for(auto* c=n?n->children:nullptr;c;c=c->next)if(c->type==XML_ELEMENT_NODE)return c;return nullptr;}
// mc:AlternateContent：第一個 Requires 前置詞都能解析成 XPS 命名空間的 Choice，否則 Fallback。
xmlNode* alternate_choice(xmlNode* n){
    xmlNode* fallback=nullptr;
    for(auto* c=n->children;c;c=c->next){
        if(c->type!=XML_ELEMENT_NODE || !in_ns(c,ns_mc))continue;
        if(local(c)=="Fallback"){fallback=c;continue;}
        if(local(c)!="Choice")continue;
        const auto requires_list=attr(c,"Requires");if(!requires_list)continue;bool ok=true;std::size_t at=0;const auto& r=*requires_list;
        while(at<r.size() && ok){
            while(at<r.size() && r[at]==' ')++at;const auto end=r.find(' ',at);const auto prefix=r.substr(at,end==std::string::npos?std::string::npos:end-at);
            if(!prefix.empty()){auto* ns=xmlSearchNs(c->doc,c,reinterpret_cast<const xmlChar*>(prefix.c_str()));
                ok=ns && ns->href && (!std::strcmp(reinterpret_cast<const char*>(ns->href),ns_xps) || !std::strcmp(reinterpret_cast<const char*>(ns->href),ns_oxps));}
            if(end==std::string::npos)break;at=end+1;
        }
        if(ok)return c;
    }
    return fallback;
}

// ---- 數值 ----
bool space(char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';}
struct Scanner {
    std::string_view s;std::size_t i{};
    void skip(){while(i<s.size() && (space(s[i]) || s[i]==','))++i;}
    bool done(){skip();return i>=s.size();}
    bool at_number(){skip();return i<s.size() && (s[i]=='-' || s[i]=='+' || s[i]=='.' || (s[i]>='0' && s[i]<='9'));}
    double number(){
        skip();const auto start=i;bool negative=false;
        if(i<s.size() && (s[i]=='+' || s[i]=='-'))negative=s[i++]=='-';
        double value=0;bool digits=false;
        while(i<s.size() && s[i]>='0' && s[i]<='9'){value=value*10+(s[i]-'0');++i;digits=true;}
        if(i<s.size() && s[i]=='.'){++i;double scale=0.1;while(i<s.size() && s[i]>='0' && s[i]<='9'){value+=(s[i]-'0')*scale;scale*=0.1;++i;digits=true;}}
        if(!digits){i=start;fail(invalid_markup,"數值格式錯誤");}
        if(i<s.size() && (s[i]=='e' || s[i]=='E')){
            std::size_t j=i+1;bool en=false;if(j<s.size() && (s[j]=='+' || s[j]=='-'))en=s[j++]=='-';int e=0;bool ed=false;
            while(j<s.size() && s[j]>='0' && s[j]<='9'){e=std::min(e*10+(s[j]-'0'),400);++j;ed=true;}
            if(ed){i=j;value*=std::pow(10.0,en?-e:e);}
        }
        if(negative)value=-value;
        if(!std::isfinite(value))fail(invalid_markup,"數值超出範圍");
        return value;
    }
};
double number_of(std::string_view s,double fallback){
    Scanner sc{s};if(sc.done())return fallback;const double v=sc.number();if(!sc.done())fail(invalid_markup,"數值後有多餘字元");return v;
}
double attr_number(xmlNode* n,const char* name,double fallback){const auto v=attr(n,name);return v?number_of(*v,fallback):fallback;}
Point point_of(std::string_view s){Scanner sc{s};Point p{sc.number(),sc.number()};return p;}
std::array<double,4> rect_of(std::string_view s){Scanner sc{s};std::array<double,4> r{};for(auto& v:r)v=sc.number();return r;}
Matrix matrix_of(std::string_view s){Scanner sc{s};Matrix m{sc.number(),sc.number(),sc.number(),sc.number(),sc.number(),sc.number()};return m;}
bool is_true(const std::optional<std::string>& v){return v && (*v=="true" || *v=="True" || *v=="1");}
bool static_reference(std::string_view v,std::string& key){
    while(!v.empty() && space(v.front()))v.remove_prefix(1);while(!v.empty() && space(v.back()))v.remove_suffix(1);
    if(v.size()<2 || v.front()!='{' || v.back()!='}')return false;
    v=v.substr(1,v.size()-2);while(!v.empty() && space(v.front()))v.remove_prefix(1);
    if(!v.starts_with("StaticResource"))return false;v.remove_prefix(14);
    while(!v.empty() && space(v.front()))v.remove_prefix(1);while(!v.empty() && space(v.back()))v.remove_suffix(1);
    key=std::string(v);return !key.empty();
}

// ---- 色彩 ----
float srgb_from_linear(double c){c=std::clamp(c,0.0,1.0);return static_cast<float>(c<=0.0031308?12.92*c:1.055*std::pow(c,1/2.4)-0.055);}
float linear_from_srgb(float c){const double v=std::clamp(static_cast<double>(c),0.0,1.0);return static_cast<float>(v<=0.04045?v/12.92:std::pow((v+0.055)/1.055,2.4));}
Color color_of(std::string_view s){
    while(!s.empty() && space(s.front()))s.remove_prefix(1);while(!s.empty() && space(s.back()))s.remove_suffix(1);
    const auto hexval=[&](char c)->int{return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;};
    if(s.starts_with("#")){
        const auto h=s.substr(1);if(h.size()!=6 && h.size()!=8)fail(invalid_markup,"色彩格式錯誤");
        std::array<int,4> v{255,0,0,0};const std::size_t off=h.size()==8?0:2;
        for(std::size_t i=0;i<h.size()/2;++i){const int hi=hexval(h[i*2]),lo=hexval(h[i*2+1]);if(hi<0 || lo<0)fail(invalid_markup,"色彩格式錯誤");v[(i*2+off)/2]=hi*16+lo;}
        return {v[1]/255.0f,v[2]/255.0f,v[3]/255.0f,v[0]/255.0f};
    }
    if(s.starts_with("sc#")){
        Scanner sc{s.substr(3)};std::vector<double> c;while(!sc.done() && c.size()<4)c.push_back(sc.number());
        if(c.size()==3)c.insert(c.begin(),1.0);if(c.size()!=4)fail(invalid_markup,"scRGB 色彩格式錯誤");
        return {srgb_from_linear(c[1]),srgb_from_linear(c[2]),srgb_from_linear(c[3]),static_cast<float>(std::clamp(c[0],0.0,1.0))};
    }
    if(s.starts_with("ContextColor")){
        // ContextColor <設定檔 URI> a,c1,…：不套用 ICC，依通道數近似。
        auto rest=s.substr(12);while(!rest.empty() && space(rest.front()))rest.remove_prefix(1);
        const auto gap=rest.find_first_of(" \t");if(gap==std::string_view::npos)fail(invalid_markup,"ContextColor 格式錯誤");
        Scanner sc{rest.substr(gap)};std::vector<double> c;while(!sc.done() && c.size()<9)c.push_back(sc.number());
        if(c.size()<2)fail(invalid_markup,"ContextColor 通道不足");
        const auto ch=[&](std::size_t i){return std::clamp(c[i],0.0,1.0);};const float a=static_cast<float>(ch(0));
        if(c.size()==2)return {static_cast<float>(ch(1)),static_cast<float>(ch(1)),static_cast<float>(ch(1)),a};
        if(c.size()==5){const double k=ch(4);return {static_cast<float>((1-ch(1))*(1-k)),static_cast<float>((1-ch(2))*(1-k)),static_cast<float>((1-ch(3))*(1-k)),a};}
        return {static_cast<float>(ch(1)),static_cast<float>(ch(2)),static_cast<float>(c.size()>3?ch(3):0),a};
    }
    fail(invalid_markup,"無法辨識的色彩");
}

// ---- 幾何 ----
struct Segment {int kind{1};std::array<Point,3> p{};bool stroked{true};}; // 1 直線、2 二次、3 三次
struct Figure {Point start{};std::vector<Segment> segs;bool closed{},filled{true};};
struct Geometry {std::vector<Figure> figures;bool even_odd{true};Matrix transform{};};
Point end_of(const Segment& s){return s.p[static_cast<std::size_t>(s.kind-1)];}
// 橢圓弧（SVG 端點參數）轉成至多四段三次貝茲。
void add_arc(Figure& f,Point from,double rx,double ry,double angle,bool large,bool sweep,Point to,bool stroked){
    rx=std::abs(rx);ry=std::abs(ry);
    if((from.x==to.x && from.y==to.y))return;
    if(rx==0 || ry==0){f.segs.push_back({1,{to,{},{}},stroked});return;}
    const double phi=angle*std::numbers::pi/180,cp=std::cos(phi),sp=std::sin(phi);
    const double dx=(from.x-to.x)/2,dy=(from.y-to.y)/2,x1=cp*dx+sp*dy,y1=-sp*dx+cp*dy;
    const double lambda=x1*x1/(rx*rx)+y1*y1/(ry*ry);if(lambda>1){const double s=std::sqrt(lambda);rx*=s;ry*=s;}
    const double num=rx*rx*ry*ry-rx*rx*y1*y1-ry*ry*x1*x1,den=rx*rx*y1*y1+ry*ry*x1*x1;
    double coef=den>0?std::sqrt(std::max(0.0,num/den)):0;if(large==sweep)coef=-coef;
    const double cx1=coef*rx*y1/ry,cy1=-coef*ry*x1/rx;
    const double cx=cp*cx1-sp*cy1+(from.x+to.x)/2,cy=sp*cx1+cp*cy1+(from.y+to.y)/2;
    const auto angle_of=[](double ux,double uy,double vx,double vy){return std::atan2(ux*vy-uy*vx,ux*vx+uy*vy);};
    const double theta=angle_of(1,0,(x1-cx1)/rx,(y1-cy1)/ry);double delta=angle_of((x1-cx1)/rx,(y1-cy1)/ry,(-x1-cx1)/rx,(-y1-cy1)/ry);
    if(!sweep && delta>0)delta-=2*std::numbers::pi;else if(sweep && delta<0)delta+=2*std::numbers::pi;
    const int pieces=std::clamp(static_cast<int>(std::ceil(std::abs(delta)/(std::numbers::pi/2)-1e-9)),1,4);
    const double step=delta/pieces,k=4.0/3.0*std::tan(step/4);
    const auto at=[&](double t){return Point{cx+rx*std::cos(t)*cp-ry*std::sin(t)*sp,cy+rx*std::cos(t)*sp+ry*std::sin(t)*cp};};
    const auto deriv=[&](double t){return Point{-rx*std::sin(t)*cp-ry*std::cos(t)*sp,-rx*std::sin(t)*sp+ry*std::cos(t)*cp};};
    for(int i=0;i<pieces;++i){
        const double t0=theta+step*i,t1=t0+step;const auto p0=at(t0),p3=i+1==pieces?to:at(t1),d0=deriv(t0),d1=deriv(t1);
        f.segs.push_back({3,{Point{p0.x+k*d0.x,p0.y+k*d0.y},Point{p3.x-k*d1.x,p3.y-k*d1.y},p3},stroked});
    }
}
Geometry parse_abbreviated(std::string_view s){
    Geometry g;Scanner sc{s};sc.skip();
    if(sc.i+1<s.size() && s[sc.i]=='F'){g.even_odd=s[sc.i+1]!='1';sc.i+=2;}
    Point current{},start{},control{};char last=0;Figure* figure=nullptr;
    const auto begin=[&](Point p){g.figures.push_back({p,{},false,true});figure=&g.figures.back();start=current=p;};
    const auto ensure=[&](){if(!figure)begin(current);};
    while(!sc.done()){
        char cmd=s[sc.i];
        if(std::isalpha(static_cast<unsigned char>(cmd)))++sc.i;
        else {if(!last || last=='Z' || last=='z')fail(invalid_markup,"幾何資料缺少命令");cmd=last=='M'?'L':last=='m'?'l':last;}
        const bool rel=std::islower(static_cast<unsigned char>(cmd))!=0;const auto base=[&](Point p){return rel?Point{p.x+current.x,p.y+current.y}:p;};
        switch(cmd){
        case 'M':case 'm':{const auto p=base(Point{sc.number(),sc.number()});begin(p);control=current;break;}
        case 'L':case 'l':{ensure();const auto p=base(Point{sc.number(),sc.number()});figure->segs.push_back({1,{p,{},{}},true});current=control=p;break;}
        case 'H':case 'h':{ensure();const double x=sc.number();const Point p{rel?current.x+x:x,current.y};figure->segs.push_back({1,{p,{},{}},true});current=control=p;break;}
        case 'V':case 'v':{ensure();const double y=sc.number();const Point p{current.x,rel?current.y+y:y};figure->segs.push_back({1,{p,{},{}},true});current=control=p;break;}
        case 'C':case 'c':{ensure();const auto a=base(Point{sc.number(),sc.number()}),b=base(Point{sc.number(),sc.number()}),p=base(Point{sc.number(),sc.number()});
            figure->segs.push_back({3,{a,b,p},true});control=b;current=p;break;}
        case 'Q':case 'q':{ensure();const auto a=base(Point{sc.number(),sc.number()}),p=base(Point{sc.number(),sc.number()});
            figure->segs.push_back({2,{a,p,{}},true});control=a;current=p;break;}
        case 'S':case 's':{ensure();const Point a=(last=='C' || last=='c' || last=='S' || last=='s')?Point{2*current.x-control.x,2*current.y-control.y}:current;
            const auto b=base(Point{sc.number(),sc.number()}),p=base(Point{sc.number(),sc.number()});figure->segs.push_back({3,{a,b,p},true});control=b;current=p;break;}
        case 'A':case 'a':{ensure();const double rx=sc.number(),ry=sc.number(),angle=sc.number();const bool large=sc.number()!=0,sweep=sc.number()!=0;
            const auto p=base(Point{sc.number(),sc.number()});add_arc(*figure,current,rx,ry,angle,large,sweep,p,true);current=control=p;break;}
        case 'Z':case 'z':{if(figure){figure->closed=true;figure=nullptr;}current=control=start;break;}
        default:fail(invalid_markup,"無法辨識的幾何命令");
        }
        last=cmd;
        if(g.figures.size()>1'000'000)fail(e_outofmemory,"幾何過大");
    }
    return g;
}
std::vector<Point> points_of(std::string_view s){Scanner sc{s};std::vector<Point> out;while(!sc.done()){const double x=sc.number();out.push_back({x,sc.number()});}return out;}
Geometry parse_path_geometry(xmlNode* n){
    Geometry g;
    if(const auto figures=attr(n,"Figures"))g=parse_abbreviated(*figures);
    if(const auto rule=attr(n,"FillRule"))g.even_odd=*rule!="NonZero";
    if(const auto t=attr(n,"Transform"))g.transform=matrix_of(*t);
    else if(auto* p=property_element(n,"PathGeometry.Transform"))if(auto* m=first_element(p))if(const auto v=attr(m,"Matrix"))g.transform=matrix_of(*v);
    for(auto* c=n->children;c;c=c->next){
        if(!xps_element(c) || local(c)!="PathFigure")continue;
        Figure f;f.start=point_of(attr(c,"StartPoint").value_or("0,0"));f.closed=is_true(attr(c,"IsClosed"));
        if(const auto filled=attr(c,"IsFilled"))f.filled=is_true(filled);
        Point current=f.start;
        for(auto* s=c->children;s;s=s->next){
            if(!xps_element(s))continue;const auto name=local(s);const auto st=attr(s,"IsStroked");const bool stroked=!st || is_true(st);
            if(name=="ArcSegment"){
                const auto to=point_of(attr(s,"Point").value_or("0,0"));const auto size=point_of(attr(s,"Size").value_or("0,0"));
                add_arc(f,current,size.x,size.y,attr_number(s,"RotationAngle",0),is_true(attr(s,"IsLargeArc")),attr(s,"SweepDirection").value_or("")=="Clockwise",to,stroked);
                current=to;continue;
            }
            const auto pts=points_of(attr(s,"Points").value_or(""));
            const int kind=name=="PolyLineSegment"?1:name=="PolyQuadraticBezierSegment"?2:name=="PolyBezierSegment"?3:0;if(!kind)continue;
            const auto k=static_cast<std::size_t>(kind);if(pts.size()%k)fail(invalid_markup,"曲線點數不完整");
            for(std::size_t i=0;i<pts.size();i+=k){Segment seg{kind,{},stroked};for(std::size_t j=0;j<k;++j)seg.p[j]=pts[i+j];f.segs.push_back(seg);current=end_of(seg);}
        }
        g.figures.push_back(std::move(f));
    }
    return g;
}
// 展平到裝置座標（每個 figure 一個 contour）。
Contour flatten_figure(const Figure& f,const Matrix& m,double tolerance){
    Contour out;out.push_back(m.apply(f.start));Point last=f.start;
    for(const auto& s:f.segs){
        if(s.kind==1)out.push_back(m.apply(s.p[0]));
        else if(s.kind==2)flatten_quadratic(out,m.apply(last),m.apply(s.p[0]),m.apply(s.p[1]),tolerance);
        else flatten_cubic(out,m.apply(last),m.apply(s.p[0]),m.apply(s.p[1]),m.apply(s.p[2]),tolerance);
        last=end_of(s);
    }
    return out;
}
Shape fill_shape(const Geometry& g,const Matrix& ctm){
    Shape shape;shape.even_odd=g.even_odd;const auto m=g.transform.then(ctm);
    for(const auto& f:g.figures)if(f.filled)shape.contours.push_back(flatten_figure(f,m,0.2));
    return shape;
}
}

// ---- 快取 ----
struct Texture {int width{},height{};std::vector<std::array<float,4>> premultiplied;double dpi_x{96},dpi_y{96};};
struct FontEntry {std::vector<NativeFontFace> faces;};
struct GlyphOutline {std::vector<NativeOutlineContour> contours;double advance{};};
struct RenderCache {
    std::map<std::string,std::shared_ptr<FontEntry>> fonts;
    std::map<std::string,std::shared_ptr<Texture>> images;
    std::map<std::tuple<std::string,unsigned,unsigned,std::uint16_t>,std::shared_ptr<GlyphOutline>> glyphs;
    std::map<std::string,std::shared_ptr<Doc>> dictionaries;
    std::size_t glyph_bytes{};
};
std::shared_ptr<RenderCache> make_render_cache(){return std::make_shared<RenderCache>();}

namespace {
// ---- 影像 DPI（PNG pHYs、JPEG JFIF、TIFF 解析度標籤）；沒有資訊時 96。 ----
std::pair<double,double> image_dpi(std::span<const std::uint8_t> b){
    const auto be32=[&](std::size_t at)->std::uint32_t{return at+4<=b.size()?std::uint32_t{b[at]}<<24|std::uint32_t{b[at+1]}<<16|std::uint32_t{b[at+2]}<<8|b[at+3]:0U;};
    const auto valid=[](double v){return std::isfinite(v) && v>=1 && v<=100000;};
    if(b.size()>8 && b[0]==0x89 && b[1]=='P' && b[2]=='N' && b[3]=='G'){
        for(std::size_t at=8;at+12<=b.size();){
            const auto length=be32(at);if(length>b.size()-at-12)break;
            if(!std::memcmp(b.data()+at+4,"pHYs",4) && length>=9 && b[at+16]==1){
                const double x=be32(at+8)*0.0254,y=be32(at+12)*0.0254;if(valid(x) && valid(y))return {x,y};
            }
            if(!std::memcmp(b.data()+at+4,"IDAT",4))break;at+=12+length;
        }
        return {96,96};
    }
    if(b.size()>4 && b[0]==0xFF && b[1]==0xD8){
        for(std::size_t at=2;at+4<=b.size() && b[at]==0xFF;){
            const std::size_t length=static_cast<std::size_t>(b[at+2])<<8|b[at+3];
            if(b[at+1]==0xE0 && at+18<=b.size() && !std::memcmp(b.data()+at+4,"JFIF",5)){
                const unsigned unit=b[at+11];const double x=static_cast<double>(b[at+12]<<8|b[at+13]),y=static_cast<double>(b[at+14]<<8|b[at+15]);
                if(unit==1 && valid(x) && valid(y))return {x,y};if(unit==2 && valid(x*2.54) && valid(y*2.54))return {x*2.54,y*2.54};
            }
            if(b[at+1]==0xDA || length<2)break;at+=2+length;
        }
        return {96,96};
    }
    if(b.size()>8 && ((b[0]=='I' && b[1]=='I') || (b[0]=='M' && b[1]=='M'))){
        const bool little=b[0]=='I';
        const auto r16=[&](std::size_t at)->std::uint32_t{return at+2<=b.size()?(little?(std::uint32_t{b[at]}|std::uint32_t{b[at+1]}<<8):(std::uint32_t{b[at]}<<8|std::uint32_t{b[at+1]})):0U;};
        const auto r32=[&](std::size_t at)->std::uint32_t{return at+4<=b.size()?(little?(std::uint32_t{b[at]}|std::uint32_t{b[at+1]}<<8|std::uint32_t{b[at+2]}<<16|std::uint32_t{b[at+3]}<<24):be32(at)):0U;};
        const std::size_t ifd=r32(4);const auto count=r16(ifd);double x=0,y=0;unsigned unit=2;
        for(std::uint32_t i=0;i<count && i<512;++i){
            const std::size_t e=ifd+2+i*12;if(e+12>b.size())break;const auto tag=r16(e);
            if(tag==282 || tag==283){const std::size_t at=r32(e+8);const auto num=r32(at),den=r32(at+4);if(den){(tag==282?x:y)=static_cast<double>(num)/den;}}
            else if(tag==296)unit=r16(e+8);
        }
        if(unit==3){x*=2.54;y*=2.54;}
        if(unit!=1 && valid(x) && valid(y))return {x,y};
    }
    return {96,96};
}
std::shared_ptr<Texture> load_texture(const Package& package,RenderCache& cache,const std::string& part){
    const auto key=part_key(part);
    if(const auto found=cache.images.find(key);found!=cache.images.end())return found->second;
    std::shared_ptr<Texture> texture;
    if(const auto* p=package.find(part)){
        try{
            auto decoded=texture_image::decode(p->data);
            if(!decoded.pixels.empty() && decoded.desc.format==28){
                texture=std::make_shared<Texture>();texture->width=static_cast<int>(decoded.desc.width);texture->height=static_cast<int>(decoded.desc.height);
                const auto& px=decoded.pixels[0];texture->premultiplied.resize(static_cast<std::size_t>(texture->width)*static_cast<std::size_t>(texture->height));
                for(std::size_t i=0;i<texture->premultiplied.size() && i*4+3<px.size();++i){
                    const float a=px[i*4+3]/255.0f;texture->premultiplied[i]={px[i*4]/255.0f*a,px[i*4+1]/255.0f*a,px[i*4+2]/255.0f*a,a};
                }
                std::tie(texture->dpi_x,texture->dpi_y)=image_dpi(p->data);
            }
        }catch(const std::bad_alloc&){throw;}catch(...){texture=nullptr;} // 無法解碼（例如 JPEG XR）時不繪製
    }
    if(cache.images.size()<4096)cache.images.emplace(key,texture);
    return texture;
}
std::array<float,4> sample(const Texture& t,double x,double y){
    // 雙線性取樣；超出影像時夾在邊緣。x、y 為像素座標（像素中心在 +0.5）。
    const double fx=std::clamp(x-0.5,0.0,static_cast<double>(t.width-1)),fy=std::clamp(y-0.5,0.0,static_cast<double>(t.height-1));
    const int x0=static_cast<int>(fx),y0=static_cast<int>(fy),x1=std::min(x0+1,t.width-1),y1=std::min(y0+1,t.height-1);
    const float ax=static_cast<float>(fx-x0),ay=static_cast<float>(fy-y0);
    const auto px=[&](int xx,int yy){return t.premultiplied[static_cast<std::size_t>(yy)*static_cast<std::size_t>(t.width)+static_cast<std::size_t>(xx)];};
    std::array<float,4> out{};
    for(unsigned c=0;c<4;++c)out[c]=(px(x0,y0)[c]*(1-ax)+px(x1,y0)[c]*ax)*(1-ay)+(px(x0,y1)[c]*(1-ax)+px(x1,y1)[c]*ax)*ay;
    return out;
}
// 混淆字型（.odttf）：以部分名稱中的 GUID（去掉破折號的 32 個十六進位字元，反序）與前 32 位元組做 XOR。
bool deobfuscate(std::vector<std::uint8_t>& data,std::string_view part){
    auto leaf=part.substr(part.rfind('/')+1);if(const auto dot=leaf.find('.');dot!=std::string_view::npos)leaf=leaf.substr(0,dot);
    std::string hex;for(const char c:leaf)if(c!='-' && c!='{' && c!='}')hex.push_back(c);
    if(hex.size()!=32 || data.size()<32)return false;
    std::array<std::uint8_t,16> key{};
    for(std::size_t i=0;i<16;++i){
        const auto h=[&](char c)->int{return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;};
        const int hi=h(hex[i*2]),lo=h(hex[i*2+1]);if(hi<0 || lo<0)return false;key[i]=static_cast<std::uint8_t>(hi*16+lo);
    }
    for(std::size_t i=0;i<16;++i){data[i]^=key[15-i];data[i+16]^=key[15-i];}
    return true;
}
std::shared_ptr<FontEntry> load_font(const Package& package,RenderCache& cache,const std::string& part){
    const auto key=part_key(part);
    if(const auto found=cache.fonts.find(key);found!=cache.fonts.end())return found->second;
    std::shared_ptr<FontEntry> entry;
    if(const auto* p=package.find(part)){
        auto data=p->data;
        std::string lower_name;for(const char c:p->name)lower_name.push_back(c>='A' && c<='Z'?static_cast<char>(c+32):c);
        // 內容類型優先；沒有內容類型時依副檔名判斷（物件模型取得的字型資料已是原始字型）。
        const bool obfuscated=p->content_type=="application/vnd.ms-package.obfuscated-opentype" || (p->content_type.empty() && lower_name.ends_with(".odttf"));
        if(!obfuscated || deobfuscate(data,p->name)){
            auto faces=native_load_font_faces(data);
            if(!faces.empty()){entry=std::make_shared<FontEntry>();entry->faces=std::move(faces);}
        }
    }
    if(cache.fonts.size()<1024)cache.fonts.emplace(key,entry);
    return entry;
}

// ---- 繪製 ----
struct Scope {
    std::map<std::string,std::pair<xmlNode*,std::string>> entries; // 鍵 → （元素, 所屬部分）
    const Scope* parent{};
};
struct Context {
    const Package& package;RenderCache& cache;int width{},height{};
    std::vector<std::shared_ptr<Doc>> docs;std::size_t elements{};int depth{};
    // 正在繪製的 VisualBrush 內容（偵測經 StaticResource 的循環參照）與本頁已繪製的圖塊像素總量。
    std::vector<const xmlNode*> visuals;std::uint64_t tile_pixels{};
};
constexpr std::uint64_t tile_pixel_budget=1ULL<<28;
struct State {Matrix ctm;const Coverage* clip{};Layer* layer{};const Scope* scope{};std::string base;};
std::pair<xmlNode*,std::string> lookup(const State& s,const std::string& key){
    for(const auto* scope=s.scope;scope;scope=scope->parent)if(const auto f=scope->entries.find(key);f!=scope->entries.end())return f->second;
    fail(missing_key,"找不到資源鍵");
}
// Resources 屬性元素：ResourceDictionary（可有 Source 遠端字典）內各 x:Key 元素。
void read_resources(Context& ctx,xmlNode* holder,const std::string& base,Scope& scope){
    if(!holder)return;
    for(auto* d=holder->children;d;d=d->next){
        if(!xps_element(d) || local(d)!="ResourceDictionary")continue;
        xmlNode* dictionary=d;std::string part=base;
        if(const auto source=attr(d,"Source")){
            part=resolve_uri(base,*source);if(part.empty())fail(invalid_markup,"遠端資源字典 URI 不合法");
            const auto key=part_key(part);std::shared_ptr<Doc> doc;
            if(const auto f=ctx.cache.dictionaries.find(key);f!=ctx.cache.dictionaries.end())doc=f->second;
            else {doc=load_doc(ctx.package,part,missing_key);if(ctx.cache.dictionaries.size()<1024)ctx.cache.dictionaries.emplace(key,doc);}
            ctx.docs.push_back(doc);dictionary=xmlDocGetRootElement(doc->doc);
            if(!xps_element(dictionary) || local(dictionary)!="ResourceDictionary")fail(invalid_markup,"遠端資源字典格式錯誤");
        }
        for(auto* e=dictionary->children;e;e=e->next){
            if(e->type!=XML_ELEMENT_NODE)continue;const auto key=key_of(e);if(!key)continue;
            scope.entries[*key]={e,part};
        }
    }
}
Matrix transform_value(xmlNode* n,const std::string& attribute,const std::string& property,const State& s){
    if(const auto v=attr(n,attribute.c_str())){
        std::string key;if(static_reference(*v,key)){auto [e,part]=lookup(s,key);(void)part;if(local(e)!="MatrixTransform")fail(invalid_markup,"資源不是 MatrixTransform");return matrix_of(attr(e,"Matrix").value_or("1,0,0,1,0,0"));}
        return matrix_of(*v);
    }
    if(auto* p=property_element(n,property))if(auto* m=first_element(p))if(local(m)=="MatrixTransform")return matrix_of(attr(m,"Matrix").value_or("1,0,0,1,0,0"));
    return {};
}
std::optional<Geometry> geometry_value(xmlNode* n,const std::string& attribute,const std::string& property,const State& s){
    if(const auto v=attr(n,attribute.c_str())){
        std::string key;if(static_reference(*v,key)){auto [e,part]=lookup(s,key);(void)part;if(local(e)!="PathGeometry")fail(invalid_markup,"資源不是 PathGeometry");return parse_path_geometry(e);}
        return parse_abbreviated(*v);
    }
    if(auto* p=property_element(n,property))if(auto* g=first_element(p))if(local(g)=="PathGeometry")return parse_path_geometry(g);
    return std::nullopt;
}
// 筆刷來源：色彩字串，或筆刷元素與它所屬的部分（解析相對 URI 用）。
struct BrushSource {std::optional<Color> color;xmlNode* element{};std::string part;};
std::optional<BrushSource> brush_value(xmlNode* n,const std::string& attribute,const std::string& property,const State& s){
    if(const auto v=attr(n,attribute.c_str())){
        std::string key;if(static_reference(*v,key)){auto [e,part]=lookup(s,key);return BrushSource{std::nullopt,e,part};}
        return BrushSource{color_of(*v),nullptr,{}};
    }
    if(auto* p=property_element(n,property))if(auto* b=first_element(p))return BrushSource{std::nullopt,b,s.base};
    return std::nullopt;
}
void draw_element(Context& ctx,xmlNode* n,const State& s);
void draw_children(Context& ctx,xmlNode* parent,const State& s){
    for(auto* c=parent->children;c;c=c->next){
        if(c->type!=XML_ELEMENT_NODE)continue;
        if(in_ns(c,ns_mc) && local(c)=="AlternateContent"){if(auto* chosen=alternate_choice(c))draw_children(ctx,chosen,s);continue;}
        if(xps_element(c))draw_element(ctx,c,s);
    }
}
float spread(double t,const std::string& method){
    if(method=="Repeat")return static_cast<float>(t-std::floor(t));
    if(method=="Reflect"){double r=std::fmod(t,2.0);if(r<0)r+=2;return static_cast<float>(r>1?2-r:r);}
    return static_cast<float>(std::clamp(t,0.0,1.0));
}
struct Stops {std::vector<std::pair<float,Color>> stops;bool linear{};
    Color at(float t) const {
        if(stops.empty())return {0,0,0,0};if(t<=stops.front().first)return stops.front().second;if(t>=stops.back().first)return stops.back().second;
        for(std::size_t i=1;i<stops.size();++i)if(t<=stops[i].first){
            const auto& [o0,c0]=stops[i-1];const auto& [o1,c1]=stops[i];const float f=o1>o0?(t-o0)/(o1-o0):1;Color out{};
            for(unsigned c=0;c<3;++c)out[c]=linear?srgb_from_linear(linear_from_srgb(c0[c])*(1-f)+linear_from_srgb(c1[c])*f):c0[c]*(1-f)+c1[c]*f;
            out[3]=c0[3]*(1-f)+c1[3]*f;return out;
        }
        return stops.back().second;
    }
};
Stops stops_of(xmlNode* brush,const std::string& name){
    Stops out;out.linear=attr(brush,"ColorInterpolationMode").value_or("")=="ScRgbLinearInterpolation";
    if(auto* holder=property_element(brush,name+".GradientStops"))for(auto* g=holder->children;g;g=g->next){
        if(!xps_element(g) || local(g)!="GradientStop")continue;
        out.stops.push_back({static_cast<float>(attr_number(g,"Offset",0)),color_of(attr(g,"Color").value_or("#00000000"))});
    }
    std::stable_sort(out.stops.begin(),out.stops.end(),[](const auto& l,const auto& r){return l.first<r.first;});
    return out;
}
Color unpremultiply(const std::array<float,4>& p){if(p[3]<=0)return {0,0,0,0};return {p[0]/p[3],p[1]/p[3],p[2]/p[3],p[3]};}
// 影像／視覺筆刷的圖塊對應：Viewport 內的位置 → 圖塊內的 0～1 座標；TileMode None 時超出為 nullopt。
std::optional<Point> tile_coordinate(Point b,const std::array<double,4>& viewport,const std::string& mode){
    if(viewport[2]==0 || viewport[3]==0)return std::nullopt;
    double u=(b.x-viewport[0])/viewport[2],v=(b.y-viewport[1])/viewport[3];
    if(mode.empty() || mode=="None"){if(u<0 || u>=1 || v<0 || v>=1)return std::nullopt;return Point{u,v};}
    const double ix=std::floor(u),iy=std::floor(v);u-=ix;v-=iy;
    const bool odd_x=std::fmod(std::abs(ix),2.0)>=1,odd_y=std::fmod(std::abs(iy),2.0)>=1;
    if((mode=="FlipX" || mode=="FlipXY") && odd_x)u=1-u;
    if((mode=="FlipY" || mode=="FlipXY") && odd_y)v=1-v;
    return Point{u,v};
}
Paint make_paint(Context& ctx,const BrushSource& source,const Matrix& ctm,const State& s){
    if(source.color){const auto c=*source.color;return [c](double,double){return c;};}
    auto* b=source.element;if(!b || !xps_element(b))return {};
    const auto name=std::string(local(b));const float opacity=static_cast<float>(std::clamp(attr_number(b,"Opacity",1),0.0,1.0));
    const auto brush_matrix=transform_value(b,"Transform",name+".Transform",s);
    const auto inverse=brush_matrix.then(ctm).inverse();if(!inverse)return {};
    const auto inv=*inverse;
    if(name=="SolidColorBrush"){auto c=color_of(attr(b,"Color").value_or("#00000000"));c[3]*=opacity;return [c](double,double){return c;};}
    if(name=="LinearGradientBrush"){
        const auto stops=stops_of(b,name);const auto p0=point_of(attr(b,"StartPoint").value_or("0,0")),p1=point_of(attr(b,"EndPoint").value_or("0,0"));
        const auto method=attr(b,"SpreadMethod").value_or("Pad");const double dx=p1.x-p0.x,dy=p1.y-p0.y,len2=dx*dx+dy*dy;
        return [=](double x,double y){
            const auto p=inv.apply({x,y});const double t=len2>0?((p.x-p0.x)*dx+(p.y-p0.y)*dy)/len2:0;
            auto c=stops.at(spread(t,method));c[3]*=opacity;return c;
        };
    }
    if(name=="RadialGradientBrush"){
        const auto stops=stops_of(b,name);const auto center=point_of(attr(b,"Center").value_or("0,0")),origin=point_of(attr(b,"GradientOrigin").value_or("0,0"));
        const double rx=attr_number(b,"RadiusX",0),ry=attr_number(b,"RadiusY",0);const auto method=attr(b,"SpreadMethod").value_or("Pad");
        if(rx==0 || ry==0)return {};
        return [=](double x,double y){
            // 在以半徑正規化的空間中，求 t 使點落在中心 o+t·(c−o)、半徑 t 的圓上。
            const auto p=inv.apply({x,y});const double qx=(p.x-origin.x)/rx,qy=(p.y-origin.y)/ry,dx=(center.x-origin.x)/rx,dy=(center.y-origin.y)/ry;
            // (d·d−1)t² − 2(q·d)t + q·q = 0；取最大的非負根，沒有時（焦點在橢圓外的錐形以外）透明。
            const double a=dx*dx+dy*dy-1,bq=qx*dx+qy*dy,cq=qx*qx+qy*qy;double t;
            if(std::abs(a)<1e-9)t=bq!=0?cq/(2*bq):-1;
            else {const double disc=bq*bq-a*cq;if(disc<0){Color none{0,0,0,0};return none;}const double r=std::sqrt(disc);t=std::max((bq+r)/a,(bq-r)/a);}
            if(t<0){Color none{0,0,0,0};return none;}
            auto c=stops.at(spread(t,method));c[3]*=opacity;return c;
        };
    }
    if(name=="ImageBrush" || name=="VisualBrush"){
        const auto viewbox=rect_of(attr(b,"Viewbox").value_or("0,0,0,0")),viewport=rect_of(attr(b,"Viewport").value_or("0,0,0,0"));
        const auto mode=attr(b,"TileMode").value_or("None");
        if(viewbox[2]<=0 || viewbox[3]<=0 || viewport[2]==0 || viewport[3]==0)return {};
        std::shared_ptr<Texture> texture;double ox{},oy{},sx{},sy{};
        if(name=="ImageBrush"){
            auto source_uri=attr(b,"ImageSource").value_or("");
            // {ColorConvertedBitmap 影像 設定檔}：只取影像（不套用 ICC）。
            if(source_uri.starts_with("{ColorConvertedBitmap")){
                std::string_view rest=std::string_view(source_uri).substr(21);while(!rest.empty() && space(rest.front()))rest.remove_prefix(1);
                const auto end=rest.find_first_of(" \t}");source_uri=std::string(rest.substr(0,end));
            }
            const auto part=resolve_uri(source.part,source_uri);if(part.empty())return {};
            texture=load_texture(ctx.package,ctx.cache,part);if(!texture)return {};
            ox=viewbox[0]*texture->dpi_x/96;oy=viewbox[1]*texture->dpi_y/96;sx=viewbox[2]*texture->dpi_x/96;sy=viewbox[3]*texture->dpi_y/96;
        }else{
            xmlNode* visual=nullptr;std::string visual_part=source.part;
            if(const auto v=attr(b,"Visual")){std::string key;if(!static_reference(*v,key))return {};auto [e,part]=lookup(s,key);visual=e;visual_part=part;}
            else if(auto* p=property_element(b,"VisualBrush.Visual"))visual=first_element(p);
            if(!visual || ctx.depth>=depth_limit)return {};
            // 筆刷內容參照到正在繪製的自己（直接或間接）：與 Windows 相同視為標記錯誤。
            if(std::find(ctx.visuals.begin(),ctx.visuals.end(),visual)!=ctx.visuals.end())fail(invalid_markup,"VisualBrush 循環參照");
            // 依圖塊在裝置上的大小繪製一次 Viewbox 內容。
            const double scale=brush_matrix.then(ctm).scale();
            const int w=std::clamp(static_cast<int>(std::ceil(std::abs(viewport[2])*scale)),1,2048),h=std::clamp(static_cast<int>(std::ceil(std::abs(viewport[3])*scale)),1,2048);
            // 每頁圖塊總像素預算：大量巢狀或重複的 VisualBrush 超過後不再展開（以透明代替）。
            if(ctx.tile_pixels>tile_pixel_budget-static_cast<std::uint64_t>(w)*static_cast<std::uint64_t>(h))return {};
            ctx.tile_pixels+=static_cast<std::uint64_t>(w)*static_cast<std::uint64_t>(h);
            Layer tile(w,h);State inner;inner.layer=&tile;inner.scope=s.scope;inner.base=visual_part;
            inner.ctm=Matrix{1,0,0,1,-viewbox[0],-viewbox[1]}.then(Matrix{w/viewbox[2],0,0,h/viewbox[3],0,0});
            ++ctx.depth;const int saved_w=ctx.width,saved_h=ctx.height;ctx.width=w;ctx.height=h;ctx.visuals.push_back(visual);
            try{draw_element(ctx,visual,inner);}catch(...){ctx.visuals.pop_back();ctx.width=saved_w;ctx.height=saved_h;--ctx.depth;throw;}
            ctx.visuals.pop_back();ctx.width=saved_w;ctx.height=saved_h;--ctx.depth;
            texture=std::make_shared<Texture>();texture->width=w;texture->height=h;texture->premultiplied.resize(static_cast<std::size_t>(w)*static_cast<std::size_t>(h));
            for(int y=0;y<h;++y)for(int x=0;x<w;++x)texture->premultiplied[static_cast<std::size_t>(y)*static_cast<std::size_t>(w)+static_cast<std::size_t>(x)]=tile.premultiplied(x,y);
            ox=0;oy=0;sx=w;sy=h;
        }
        return [=](double x,double y){
            const auto t=tile_coordinate(inv.apply({x,y}),viewport,mode);if(!t){Color none{0,0,0,0};return none;}
            auto c=unpremultiply(sample(*texture,ox+t->x*sx,oy+t->y*sy));c[3]*=opacity;return c;
        };
    }
    return {};
}
// Clip、Opacity、OpacityMask 與 RenderTransform 的共用處理；body 在（可能是新圖層的）狀態上繪製，傳入的不透明度直接套用於單一圖元。
template<class Body>
void with_element(Context& ctx,xmlNode* n,const State& parent,const std::string& prefix,bool group,Body body){
    State s=parent;
    s.ctm=transform_value(n,"RenderTransform",prefix+".RenderTransform",parent).then(parent.ctm);
    std::optional<Coverage> clip;
    if(const auto g=geometry_value(n,"Clip",prefix+".Clip",parent)){
        clip=rasterize(fill_shape(*g,s.ctm),ctx.width,ctx.height,parent.clip);
        if(clip->empty())return;
        s.clip=&*clip;
    }
    const float opacity=static_cast<float>(std::clamp(attr_number(n,"Opacity",1),0.0,1.0));if(opacity<=0)return;
    const auto mask_source=brush_value(n,"OpacityMask",prefix+".OpacityMask",parent);
    Paint mask;if(mask_source)mask=make_paint(ctx,*mask_source,s.ctm,parent);
    if(mask_source && !mask)return; // 無法取得的遮罩視為全透明
    if(!mask && (opacity>=1 || !group)){body(s,opacity);return;}
    Layer layer(ctx.width,ctx.height);Layer* target=parent.layer;s.layer=&layer;
    body(s,1.0f);
    target->composite(layer,opacity,nullptr,mask?&mask:nullptr);
}
// 線端多邊形（本機座標，筆寬 w）：方形、圓形、三角形；at 為端點、toward 為相鄰點。
void cap_polygon(std::vector<GuiPathPoint>& out,Point at,Point toward,const std::string& cap,double w){
    const double dx=at.x-toward.x,dy=at.y-toward.y,len=std::hypot(dx,dy);if(len==0 || cap.empty() || cap=="Flat")return;
    const double ux=dx/len,uy=dy/len,nx=-uy,ny=ux,r=w/2;
    const auto add=[&](std::initializer_list<Point> pts){bool first=true;for(const auto& p:pts){out.push_back({p.x,p.y,static_cast<std::uint8_t>(first?6:2)});first=false;}out.back().type|=1;};
    if(cap=="Square")add({{at.x+nx*r,at.y+ny*r},{at.x+nx*r+ux*r,at.y+ny*r+uy*r},{at.x-nx*r+ux*r,at.y-ny*r+uy*r},{at.x-nx*r,at.y-ny*r}});
    else if(cap=="Triangle")add({{at.x+nx*r,at.y+ny*r},{at.x+ux*r,at.y+uy*r},{at.x-nx*r,at.y-ny*r}});
    else if(cap=="Round"){bool first=true;for(int i=0;i<32;++i){const double a=i*std::numbers::pi/16;out.push_back({at.x+r*std::cos(a),at.y+r*std::sin(a),static_cast<std::uint8_t>(first?6:2)});first=false;}out.back().type|=1;}
}
Shape stroke_shape(xmlNode* n,const Geometry& g,const Matrix& ctm){
    const double thickness=attr_number(n,"StrokeThickness",1);if(!(thickness>0))return {};
    // 在接近裝置解析度的縮放座標中描邊，再以 ctm／縮放 轉回，非等比變換也保持正確的筆形。
    const auto m=g.transform;const double scale=g.transform.then(ctm).scale();const double inv_scale=1/scale;
    const auto local=[&](Point p){const auto q=m.apply(p);return Point{q.x*scale,q.y*scale};};
    std::vector<GuiPathPoint> path;std::vector<std::pair<std::size_t,std::size_t>> open;
    for(const auto& f:g.figures){
        // 不描邊的線段切斷子路徑。
        Contour run;Point last=f.start;bool all=true;
        const auto flush=[&](bool close){
            if(run.size()>=2){const auto begin=path.size();for(std::size_t i=0;i<run.size();++i)path.push_back({run[i].x,run[i].y,static_cast<std::uint8_t>(i?2:6)});
                if(close)path.back().type|=1;else open.push_back({begin,path.size()-1});}
            run.clear();
        };
        run.push_back(local(f.start));
        for(const auto& s:f.segs){
            const auto end=end_of(s);
            if(!s.stroked){all=false;flush(false);run.push_back(local(end));last=end;continue;}
            if(s.kind==1)run.push_back(local(s.p[0]));
            else if(s.kind==2)flatten_quadratic(run,local(last),local(s.p[0]),local(s.p[1]),0.2);
            else flatten_cubic(run,local(last),local(s.p[0]),local(s.p[1]),local(s.p[2]),0.2);
            last=end;
        }
        flush(f.closed && all);
    }
    if(path.empty())return {};
    const double w=thickness*scale;
    const auto join_name=attr(n,"StrokeLineJoin").value_or("Miter");const unsigned join=join_name=="Round"?0U:join_name=="Bevel"?0x1000U:0x2000U;
    const double miter=std::max(1.0,attr_number(n,"StrokeMiterLimit",10));
    std::vector<double> dash;
    if(const auto d=attr(n,"StrokeDashArray")){Scanner sc{*d};while(!sc.done()){const double v=sc.number();if(v<0)fail(invalid_markup,"虛線長度為負");dash.push_back(v*w);}}
    if(dash.size()%2)dash.insert(dash.end(),dash.begin(),dash.end());
    double dash_total=0;for(const auto v:dash)dash_total+=v;if(!(dash_total>0))dash.clear();
    std::vector<GuiPathPoint> outline;
    if(!dash.empty()){
        const auto cap=attr(n,"StrokeDashCap").value_or("Flat");const unsigned bits=cap=="Round"?0U:cap=="Square"?0x100U:0x200U;
        outline=native_stroke_path(path,gui_identity,w,bits|join,miter,dash,attr_number(n,"StrokeDashOffset",0)*w);
    }else{
        outline=native_stroke_path(path,gui_identity,w,0x200U|join,miter);
        const auto start=attr(n,"StrokeStartLineCap").value_or("Flat"),finish=attr(n,"StrokeEndLineCap").value_or("Flat");
        for(const auto& [b,e]:open){
            cap_polygon(outline,{path[b].x,path[b].y},{path[b+1].x,path[b+1].y},start,w);
            cap_polygon(outline,{path[e].x,path[e].y},{path[e-1].x,path[e-1].y},finish,w);
        }
    }
    const auto flat=gui_flatten_path(outline);
    Shape shape;shape.even_odd=false;Contour current;
    for(const auto& p:flat){
        if((p.type&6)==6 && !current.empty()){shape.contours.push_back(std::move(current));current.clear();}
        current.push_back(ctm.apply({p.x*inv_scale,p.y*inv_scale}));
    }
    if(!current.empty())shape.contours.push_back(std::move(current));
    return shape;
}
void draw_path(Context& ctx,xmlNode* n,const State& parent){
    const auto geometry=geometry_value(n,"Data","Path.Data",parent);if(!geometry)return;
    const auto fill=brush_value(n,"Fill","Path.Fill",parent),stroke=brush_value(n,"Stroke","Path.Stroke",parent);
    if(!fill && !stroke)return;
    with_element(ctx,n,parent,"Path",fill && stroke,[&](const State& s,float opacity){
        if(fill)if(const auto paint=make_paint(ctx,*fill,s.ctm,s))s.layer->fill(rasterize(fill_shape(*geometry,s.ctm),ctx.width,ctx.height,s.clip),paint,opacity);
        if(stroke)if(const auto paint=make_paint(ctx,*stroke,s.ctm,s))s.layer->fill(rasterize(stroke_shape(n,*geometry,s.ctm),ctx.width,ctx.height,s.clip),paint,opacity);
    });
}
std::shared_ptr<GlyphOutline> glyph_outline(Context& ctx,const std::string& font_key,unsigned face_index,const NativeFontFace& face,std::uint16_t glyph){
    const auto key=std::make_tuple(font_key,face_index,face.simulations,glyph);
    if(const auto f=ctx.cache.glyphs.find(key);f!=ctx.cache.glyphs.end())return f->second;
    auto out=std::make_shared<GlyphOutline>();
    try{auto g=native_gdi_glyph(face,glyph,{1,0,0,1},0);out->contours=std::move(g.contours);out->advance=g.advance[0];}
    catch(const std::bad_alloc&){throw;}catch(...){out->contours.clear();}
    std::size_t bytes=64;for(const auto& c:out->contours)bytes+=c.segments.size()*sizeof(NativeOutlineSegment)+32;
    if(ctx.cache.glyph_bytes+bytes<=(64U<<20)){ctx.cache.glyph_bytes+=bytes;ctx.cache.glyphs.emplace(key,out);}
    return out;
}
std::vector<std::uint32_t> code_points(std::string_view utf8){
    const auto u16=utf8_to_utf16_lossy(utf8);std::vector<std::uint32_t> out;
    for(std::size_t i=0;i<u16.size();++i){
        const std::uint32_t c=u16[i];
        if(c>=0xD800 && c<0xDC00 && i+1<u16.size() && u16[i+1]>=0xDC00 && u16[i+1]<0xE000){out.push_back(0x10000+((c-0xD800)<<10)+(std::uint32_t{u16[i+1]}-0xDC00));++i;}
        else out.push_back(c);
    }
    return out;
}
void draw_glyphs(Context& ctx,xmlNode* n,const State& parent){
    const auto fill=brush_value(n,"Fill","Glyphs.Fill",parent);if(!fill)return;
    const auto font_uri=attr(n,"FontUri");if(!font_uri)return;
    const double size=attr_number(n,"FontRenderingEmSize",0);if(!(size>0))return;
    const auto part=resolve_uri(parent.base,*font_uri);if(part.empty())return;
    const auto font=load_font(ctx.package,ctx.cache,part);if(!font)return;
    unsigned face_index=0;{const auto frag=uri_fragment(*font_uri);for(const char c:frag){if(c<'0' || c>'9'){face_index=0;break;}face_index=std::min(face_index*10+static_cast<unsigned>(c-'0'),65535U);}}
    if(face_index>=font->faces.size())face_index=0;
    auto face=font->faces[face_index];
    const auto sim=attr(n,"StyleSimulations").value_or("None");
    face.simulations=(sim=="BoldSimulation" || sim=="BoldItalicSimulation"?1U:0U)|(sim=="ItalicSimulation" || sim=="BoldItalicSimulation"?2U:0U);
    if(face.em<=0)return;
    const double k=size/face.em;
    auto text=attr(n,"UnicodeString").value_or("");if(text.starts_with("{}"))text.erase(0,2);
    const auto chars=code_points(text);
    struct Entry {std::optional<std::uint16_t> glyph;std::optional<double> advance;double u{},v{};unsigned cluster_chars{1},cluster_glyphs{1};bool cluster_start{};};
    std::vector<Entry> entries;
    if(const auto indices=attr(n,"Indices")){
        std::string_view all=*indices;std::size_t at=0;
        while(at<=all.size()){
            const auto semi=all.find(';',at);auto item=all.substr(at,semi==std::string_view::npos?std::string_view::npos:semi-at);
            Entry e;
            while(!item.empty() && space(item.front()))item.remove_prefix(1);
            if(!item.empty() && item.front()=='('){
                const auto close=item.find(')');if(close==std::string_view::npos)fail(invalid_markup,"Indices 叢集格式錯誤");
                Scanner sc{item.substr(1,close-1)};const double c=sc.number();double g=1;
                sc.skip();if(sc.i<sc.s.size() && sc.s[sc.i]==':'){++sc.i;g=sc.number();}else if(!sc.done())g=sc.number();
                if(c<1 || g<1 || c>65535 || g>65535)fail(invalid_markup,"Indices 叢集大小錯誤");
                e.cluster_chars=static_cast<unsigned>(c);e.cluster_glyphs=static_cast<unsigned>(g);e.cluster_start=true;item.remove_prefix(close+1);
            }
            // 欄位：字形索引,前進量,u 位移,v 位移（可省略）。
            std::array<std::optional<double>,4> fields;std::size_t field=0,fat=0;
            while(field<4){
                const auto comma=item.find(',',fat);const auto text_field=item.substr(fat,comma==std::string_view::npos?std::string_view::npos:comma-fat);
                Scanner sc{text_field};if(!sc.done())fields[field]=sc.number();
                ++field;if(comma==std::string_view::npos)break;fat=comma+1;
            }
            if(fields[0]){if(*fields[0]<0 || *fields[0]>65535)fail(invalid_markup,"字形索引超出範圍");e.glyph=static_cast<std::uint16_t>(*fields[0]);}
            e.advance=fields[1];e.u=fields[2].value_or(0);e.v=fields[3].value_or(0);
            entries.push_back(e);if(entries.size()>1'000'000)fail(e_outofmemory,"字形過多");
            if(semi==std::string_view::npos)break;at=semi+1;
        }
        // 尾端多餘的空項目（字串以 ; 結尾）不算字形。
        while(!entries.empty() && !entries.back().glyph && !entries.back().advance && !entries.back().cluster_start && entries.size()>chars.size())entries.pop_back();
    }
    // 依字元補上沒有 Indices 項目的字形。
    std::size_t char_at=0;std::vector<std::tuple<std::uint16_t,double,double,double>> glyphs; // 字形、前進量（em/100）、u、v
    std::vector<std::uint16_t> lookup_glyphs;
    {
        std::vector<std::uint32_t> needed;for(const auto c:chars)needed.push_back(c);
        if(!needed.empty()){try{lookup_glyphs=native_font_glyph_indices(face,needed);}catch(const std::bad_alloc&){throw;}catch(...){lookup_glyphs.assign(needed.size(),0);}}
    }
    unsigned cluster_left=0;
    for(const auto& e:entries){
        if(e.cluster_start){cluster_left=e.cluster_glyphs;}
        std::uint16_t glyph=0;
        if(e.glyph)glyph=*e.glyph;
        else if(char_at<lookup_glyphs.size())glyph=lookup_glyphs[char_at];
        glyphs.push_back({glyph,e.advance.value_or(std::numeric_limits<double>::quiet_NaN()),e.u,e.v});
        if(cluster_left){if(--cluster_left==0)char_at+=e.cluster_chars;}
        else ++char_at;
    }
    for(;char_at<chars.size();++char_at)glyphs.push_back({char_at<lookup_glyphs.size()?lookup_glyphs[char_at]:std::uint16_t{0},std::numeric_limits<double>::quiet_NaN(),0.0,0.0});
    if(glyphs.empty())return;
    // 預設前進量取字型的水平前進（設計單位）。
    std::vector<std::uint16_t> ids;for(const auto& g:glyphs)ids.push_back(std::get<0>(g));
    std::vector<NativeGlyphMetrics> metrics;try{metrics=native_font_glyph_metrics(face,ids);}catch(const std::bad_alloc&){throw;}catch(...){metrics.assign(ids.size(),NativeGlyphMetrics{});}
    const bool rtl=(static_cast<int>(attr_number(n,"BidiLevel",0))&1)!=0,sideways=is_true(attr(n,"IsSideways"));
    const double origin_x=attr_number(n,"OriginX",0),origin_y=attr_number(n,"OriginY",0);
    const auto font_key=part_key(part);
    with_element(ctx,n,parent,"Glyphs",false,[&](const State& s,float opacity){
        const auto paint=make_paint(ctx,*fill,s.ctm,s);if(!paint)return;
        Shape shape;shape.even_odd=false;double pen=origin_x;
        for(std::size_t i=0;i<glyphs.size();++i){
            const auto [glyph,advance_units,u,v]=glyphs[i];
            const double font_advance=i<metrics.size()?static_cast<double>(metrics[i][1])*k:0;
            const double advance=std::isnan(advance_units)?font_advance:advance_units*size/100;
            const double du=u*size/100,dv=v*size/100;
            const double x=rtl?pen-font_advance-du:pen+du,y=origin_y-dv;
            const auto outline=glyph_outline(ctx,font_key,face_index,face,glyph);
            // 設計單位（Y 向上）→ 本機座標；側排時逆時針轉 90 度。
            Matrix gm=sideways?Matrix{0,-k,-k,0,x,y}:Matrix{k,0,0,-k,x,y};
            const auto m=gm.then(s.ctm);
            for(const auto& c:outline->contours){
                Contour contour;Point last{c.start[0],c.start[1]};contour.push_back(m.apply(last));
                for(const auto& seg:c.segments){
                    const Point a{seg.points[0][0],seg.points[0][1]},b{seg.points[1][0],seg.points[1][1]},d{seg.points[2][0],seg.points[2][1]};
                    if(seg.kind==1){contour.push_back(m.apply(a));last=a;}
                    else if(seg.kind==2){flatten_quadratic(contour,m.apply(last),m.apply(a),m.apply(b),0.15);last=b;}
                    else {flatten_cubic(contour,m.apply(last),m.apply(a),m.apply(b),m.apply(d),0.15);last=d;}
                }
                shape.contours.push_back(std::move(contour));
            }
            pen+=rtl?-advance:advance;
        }
        s.layer->fill(rasterize(shape,ctx.width,ctx.height,s.clip),paint,opacity);
    });
}
void draw_element(Context& ctx,xmlNode* n,const State& parent){
    if(++ctx.elements>element_limit)fail(e_outofmemory,"頁面元素過多");
    if(ctx.depth>=depth_limit)fail(invalid_markup,"巢狀層數過深");
    const auto name=local(n);
    if(name=="Path"){draw_path(ctx,n,parent);return;}
    if(name=="Glyphs"){draw_glyphs(ctx,n,parent);return;}
    if(name!="Canvas")return;
    Scope scope;scope.parent=parent.scope;read_resources(ctx,property_element(n,"Canvas.Resources"),parent.base,scope);
    State with_scope=parent;with_scope.scope=&scope;
    ++ctx.depth;
    try{
        with_element(ctx,n,with_scope,"Canvas",true,[&](const State& s,float){draw_children(ctx,n,s);});
    }catch(...){--ctx.depth;throw;}
    --ctx.depth;
}
}

std::vector<PageReference> page_list(const Package& package){
    auto sequence=package.relationship("/",{rel_fixed_xps,rel_fixed_oxps});
    if(!sequence)for(const auto& [key,part]:package.parts())if(key.ends_with(".fdseq")){sequence=part.name;break;}
    if(!sequence)fail(missing_sequence,"找不到 FixedDocumentSequence");
    const auto fds=load_doc(package,*sequence,missing_sequence);
    auto* root=xmlDocGetRootElement(fds->doc);if(!xps_element(root) || local(root)!="FixedDocumentSequence")fail(invalid_markup,"FixedDocumentSequence 格式錯誤");
    std::vector<PageReference> pages;unsigned document=0;
    for(auto* d=root->children;d;d=d->next){
        if(!xps_element(d) || local(d)!="DocumentReference")continue;
        ++document;
        const auto doc_part=resolve_uri(fds->part,attr(d,"Source").value_or(""));if(doc_part.empty())fail(missing_document,"DocumentReference 缺少 Source");
        const auto fd=load_doc(package,doc_part,missing_document);
        auto* droot=xmlDocGetRootElement(fd->doc);if(!xps_element(droot) || local(droot)!="FixedDocument")fail(invalid_markup,"FixedDocument 格式錯誤");
        for(auto* p=droot->children;p;p=p->next){
            if(!xps_element(p) || local(p)!="PageContent")continue;
            PageReference page;page.document=document;page.part=resolve_uri(fd->part,attr(p,"Source").value_or(""));
            if(page.part.empty() || !package.find(page.part))fail(missing_page,"PageContent 參照的頁面不存在");
            page.width=attr_number(p,"Width",0);page.height=attr_number(p,"Height",0);
            pages.push_back(std::move(page));if(pages.size()>100000)fail(e_outofmemory,"頁數過多");
        }
    }
    return pages;
}
GuiBitmap render_page(const Package& package,const PageReference& page,double dpi,RenderCache& cache,std::array<double,2>* size){
    const auto doc=load_doc(package,page.part,missing_page);
    auto* root=xmlDocGetRootElement(doc->doc);if(!xps_element(root) || local(root)!="FixedPage")fail(invalid_markup,"FixedPage 格式錯誤");
    const double width=attr_number(root,"Width",page.width),height=attr_number(root,"Height",page.height);
    if(!(width>=1) || !(height>=1) || width>1e6 || height>1e6)fail(invalid_page_size,"頁面大小不合法");
    if(size)*size={width,height};
    // 解析度：預設 dpi；頁面過大時降低，避免單頁超過 64M 像素或單邊 16384。
    double scale=dpi/96;
    scale=std::min({scale,16384/width,16384/height,std::sqrt(64.0*1024*1024/(width*height))});
    const int w=std::max(1,static_cast<int>(std::lround(width*scale))),h=std::max(1,static_cast<int>(std::lround(height*scale)));
    Context ctx{package,cache,w,h,{},0,0,{},0};ctx.docs.push_back(doc);
    Layer layer(w,h);Scope scope;read_resources(ctx,property_element(root,"FixedPage.Resources"),doc->part,scope);
    State s;s.ctm=Matrix{scale,0,0,scale,0,0};s.layer=&layer;s.scope=&scope;s.base=doc->part;
    draw_children(ctx,root,s);
    GuiBitmap out;out.width=static_cast<std::uint32_t>(w);out.height=static_cast<std::uint32_t>(h);out.pixels=layer.flatten_on_white();
    return out;
}
}
