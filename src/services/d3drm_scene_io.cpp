// d3drm 場景模型的輸入輸出與查詢：貼圖影像解碼、挑選（射線與面相交）、漸進網格的邊合併序列，以及 X 檔匯入／文字匯出。
// - BMP 以本檔的解碼器處理（依 bfOffBits 取像素；核心／資訊檔頭、RLE8／RLE4、BITFIELDS），PPM 支援 P3／P6。
// - X 檔沿用 d3dx9 的 tokenizer（文字、二進位、MSZIP 壓縮），面保留多邊形，不三角化。
#include "d3drm_scene.hpp"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <zlib.h>
#include "x64arm/windows_gui.hpp"
#include "d3dx9_xfile.hpp"

namespace x64arm::d3drm {
// ---- 影像 ----
namespace {
std::optional<Image> decode_ppm(std::span<const std::uint8_t> bytes){
    std::size_t at=2;
    const bool binary=bytes[1]=='6';
    const auto skip=[&]{
        for(;;){
            while(at<bytes.size() && std::isspace(bytes[at]))++at;
            if(at<bytes.size() && bytes[at]=='#'){while(at<bytes.size() && bytes[at]!='\n')++at;continue;}
            return;
        }
    };
    const auto number=[&]()->std::optional<std::uint32_t>{
        skip();std::uint64_t v=0;const auto start=at;
        while(at<bytes.size() && bytes[at]>='0' && bytes[at]<='9'){v=v*10+static_cast<std::uint64_t>(bytes[at]-'0');if(v>0xffffffffULL)return std::nullopt;++at;}
        if(at==start)return std::nullopt;
        return static_cast<std::uint32_t>(v);
    };
    const auto w=number(),h=number(),maxval=number();
    if(!w || !h || !maxval || !*w || !*h || *w>8192 || *h>8192 || !*maxval || *maxval>65535)return std::nullopt;
    Image image;image.width=static_cast<int>(*w);image.height=static_cast<int>(*h);
    const std::size_t count=static_cast<std::size_t>(*w)**h;
    image.pixels.resize(count);
    const unsigned sample_bytes=*maxval>255?2U:1U;
    if(binary){
        if(at>=bytes.size() || !std::isspace(bytes[at]))return std::nullopt;
        ++at;
        if(bytes.size()-at<count*3*sample_bytes)return std::nullopt;
    }
    const auto scale=[&](std::uint32_t v){return static_cast<std::uint32_t>((std::min(v,*maxval)*255U+*maxval/2)/ *maxval);};
    for(std::size_t i=0;i<count;++i){
        std::uint32_t c[3]{};
        for(auto& component:c){
            if(binary){
                component=sample_bytes==2?(std::uint32_t{bytes[at]}<<8)|bytes[at+1]:bytes[at];
                at+=sample_bytes;
            }else{const auto v=number();if(!v)return std::nullopt;component=*v;}
        }
        image.pixels[i]=0xff000000U|(scale(c[0])<<16)|(scale(c[1])<<8)|scale(c[2]);
    }
    return image;
}
}
namespace {
std::uint8_t mask_channel(std::uint32_t value,std::uint32_t mask){
    if(!mask)return 0;
    unsigned shift=0;while(!((mask>>shift)&1U))++shift;
    const std::uint32_t max=mask>>shift;
    return static_cast<std::uint8_t>((static_cast<std::uint64_t>((value&mask)>>shift)*255U+max/2)/max);
}
std::optional<Image> decode_bmp(std::span<const std::uint8_t> bytes){
    const auto u16=[&](std::size_t at)->std::uint32_t{return at+2<=bytes.size()?(std::uint32_t{bytes[at]}|std::uint32_t{bytes[at+1]}<<8):0U;};
    const auto u32=[&](std::size_t at)->std::uint32_t{return at+4<=bytes.size()?(u16(at)|u16(at+2)<<16):0U;};
    if(bytes.size()<26)return std::nullopt;
    const auto header=u32(14);
    std::int64_t width,height;std::uint32_t bits,compression=0,used=0;
    std::size_t palette_at,palette_entry;
    std::uint32_t masks[4]{};
    if(header==12){
        width=u16(18);height=static_cast<std::int16_t>(u16(20));bits=u16(24);
        palette_at=26;palette_entry=3;
    }else if(header>=40 && header<=124){
        width=static_cast<std::int32_t>(u32(18));height=static_cast<std::int32_t>(u32(22));bits=u16(28);compression=u32(30);used=u32(46);
        palette_at=14+header;palette_entry=4;
        if(compression==3 || compression==6){
            const std::size_t at=54; // 資訊檔頭之後（40）或 V2 以上檔頭內的遮罩欄位，位置相同
            for(unsigned i=0;i<(compression==6 || header>=56?4U:3U);++i)masks[i]=u32(at+i*4);
            if(header==40)palette_at+=compression==6?16:12;
        }
    }else return std::nullopt;
    const bool top_down=height<0;
    if(top_down)height=-height;
    if(width<=0 || height<=0 || width>16384 || height>16384 || width*height>(1LL<<26))return std::nullopt;
    const bool rle=compression==1 || compression==2;
    if(rle && (top_down || (compression==1 && bits!=8) || (compression==2 && bits!=4)))return std::nullopt;
    if(!rle && compression!=0 && compression!=3 && compression!=6)return std::nullopt;
    if(bits!=1 && bits!=4 && bits!=8 && bits!=16 && bits!=24 && bits!=32)return std::nullopt;
    if((compression==3 || compression==6) && bits!=16 && bits!=32)return std::nullopt;
    const auto w=static_cast<std::size_t>(width),h=static_cast<std::size_t>(height);
    Image image;image.width=static_cast<int>(width);image.height=static_cast<int>(height);
    image.pixels.assign(w*h,0xff000000U);
    // 調色盤。
    if(bits<=8){
        std::size_t count=used?std::min<std::size_t>(used,256):std::size_t{1}<<bits;
        if(header==12)count=std::size_t{1}<<bits;
        for(std::size_t i=0;i<count;++i){
            const auto at=palette_at+i*palette_entry;
            if(at+3>bytes.size())break;
            image.palette.push_back(0xff000000U|std::uint32_t{bytes[at+2]}<<16|std::uint32_t{bytes[at+1]}<<8|bytes[at]);
        }
        if(image.palette.empty())return std::nullopt;
        image.indices.assign(w*h,0);
    }
    std::size_t offset=u32(10);
    if(!offset || offset>=bytes.size()){
        offset=palette_at+(bits<=8?image.palette.size()*palette_entry:0);
        if(offset>=bytes.size())return std::nullopt;
    }
    const auto row_index=[&](std::size_t y){return top_down?y:h-1-y;}; // 檔案中第 y 列對應的影像列
    if(rle){
        std::size_t x=0,y=0,at=offset;
        const auto put=[&](std::uint8_t index){if(x<w && y<h)image.indices[row_index(y)*w+x]=index;++x;};
        while(at+1<bytes.size() && y<h){
            const std::uint8_t count=bytes[at],value=bytes[at+1];at+=2;
            if(count){
                for(unsigned i=0;i<count;++i)put(compression==1?value:static_cast<std::uint8_t>(i%2?value&0xfU:value>>4));
                continue;
            }
            if(value==0){x=0;++y;continue;}
            if(value==1)break;
            if(value==2){if(at+1>=bytes.size())break;x+=bytes[at];y+=bytes[at+1];at+=2;continue;}
            const std::size_t n=value,data=compression==1?n:(n+1)/2;
            if(at+data>bytes.size())break;
            for(std::size_t i=0;i<n;++i)put(compression==1?bytes[at+i]:static_cast<std::uint8_t>(i%2?bytes[at+i/2]&0xfU:bytes[at+i/2]>>4));
            at+=(data+1)&~std::size_t{1};
        }
    }else{
        const std::size_t stride=((w*bits+31)/32)*4;
        if(offset+stride*h>bytes.size())return std::nullopt;
        std::uint32_t r=masks[0],g=masks[1],b=masks[2],a=masks[3];
        if(compression==0 && bits==16){r=0x7c00;g=0x3e0;b=0x1f;a=0;}
        if(compression==0 && bits==32){r=0xff0000;g=0xff00;b=0xff;a=0;} // BI_RGB 的保留位元組不是 alpha
        image.has_alpha=(compression==3 || compression==6) && a!=0;
        for(std::size_t y=0;y<h;++y){
            const auto* row=bytes.data()+offset+y*stride;
            const auto out=row_index(y)*w;
            for(std::size_t x=0;x<w;++x){
                if(bits<=8){
                    const auto bit=x*bits;
                    image.indices[out+x]=static_cast<std::uint8_t>((row[bit/8]>>(8-bits-bit%8))&((1U<<bits)-1U));
                }else if(bits==24){
                    image.pixels[out+x]=0xff000000U|std::uint32_t{row[x*3+2]}<<16|std::uint32_t{row[x*3+1]}<<8|row[x*3];
                }else{
                    const std::uint32_t v=bits==16?(std::uint32_t{row[x*2]}|std::uint32_t{row[x*2+1]}<<8):
                        (std::uint32_t{row[x*4]}|std::uint32_t{row[x*4+1]}<<8|std::uint32_t{row[x*4+2]}<<16|std::uint32_t{row[x*4+3]}<<24);
                    const std::uint32_t alpha=a?mask_channel(v,a):0xffU;
                    image.pixels[out+x]=alpha<<24|std::uint32_t{mask_channel(v,r)}<<16|std::uint32_t{mask_channel(v,g)}<<8|mask_channel(v,b);
                }
            }
        }
    }
    if(bits<=8)
        for(std::size_t i=0;i<image.indices.size();++i)image.pixels[i]=image.indices[i]<image.palette.size()?image.palette[image.indices[i]]:0xff000000U;
    return image;
}
}
std::optional<Image> decode_image(std::span<const std::uint8_t> bytes){
    if(bytes.size()>=3 && bytes[0]=='P' && (bytes[1]=='3' || bytes[1]=='6') && std::isspace(bytes[2]))return decode_ppm(bytes);
    if(bytes.size()<26 || bytes[0]!='B' || bytes[1]!='M')return std::nullopt;
    return decode_bmp(bytes);
}

// ---- 挑選 ----
namespace {
// Möller–Trumbore；回傳距離與重心座標（b1、b2 為第二、三頂點的權重）。
std::optional<std::array<float,3>> triangle(Vec o,Vec d,Vec a,Vec b,Vec c){
    const Vec e1=rm_sub(b,a),e2=rm_sub(c,a);
    const Vec p=rm_cross(d,e2);const float det=rm_dot(e1,p);
    if(std::fabs(det)<1e-12f)return std::nullopt;
    const float inv=1/det;const Vec s=rm_sub(o,a);
    const float u=rm_dot(s,p)*inv;if(u<0 || u>1)return std::nullopt;
    const Vec q=rm_cross(s,e1);const float v=rm_dot(d,q)*inv;if(v<0 || u+v>1)return std::nullopt;
    const float t=rm_dot(e2,q)*inv;if(t<0)return std::nullopt;
    return std::array<float,3>{t,u,v};
}
Vec unit_or_zero(Vec v){const float n=rm_length(v);return n>0?rm_scale(v,1/n):v;}
void finish(std::vector<Hit>& hits,bool first_only){
    std::stable_sort(hits.begin(),hits.end(),[](const Hit& a,const Hit& b){return a.distance<b.distance;});
    if(first_only && hits.size()>1)hits.resize(1);
}
}
std::vector<Hit> intersect(const MeshBuilder& builder,Vec origin,Vec dir,bool first_only){
    std::vector<Hit> hits;
    for(std::size_t fi=0;fi<builder.faces.size();++fi){
        const auto& f=builder.faces[fi];
        if(f.vertices.size()<3)continue;
        bool valid=true;for(const auto v:f.vertices)valid&=v<builder.vertices.size();
        if(!valid)continue;
        std::optional<Hit> best;
        for(std::size_t k=1;k+1<f.vertices.size();++k){
            const auto i0=f.vertices[0],i1=f.vertices[k],i2=f.vertices[k+1];
            const auto r=triangle(origin,dir,builder.vertices[i0],builder.vertices[i1],builder.vertices[i2]);
            if(!r || (best && best->distance<=(*r)[0]))continue;
            Hit h;h.face=static_cast<std::uint32_t>(fi);h.distance=(*r)[0];
            h.position=rm_add(origin,rm_scale(dir,(*r)[0]));
            const float w0=1-(*r)[1]-(*r)[2];
            const auto uv=[&](std::uint32_t v){return v<builder.uvs.size()?builder.uvs[v]:std::array<float,2>{0,0};};
            h.u=w0*uv(i0)[0]+(*r)[1]*uv(i1)[0]+(*r)[2]*uv(i2)[0];
            h.v=w0*uv(i0)[1]+(*r)[1]*uv(i1)[1]+(*r)[2]*uv(i2)[1];
            const auto normal=[&](std::size_t corner){
                return corner<f.normals.size() && f.normals[corner]<builder.normals.size()?builder.normals[f.normals[corner]]:vec(0,0,0);
            };
            h.normal=unit_or_zero(rm_add(rm_add(rm_scale(normal(0),w0),rm_scale(normal(k),(*r)[1])),rm_scale(normal(k+1),(*r)[2])));
            if(rm_length(h.normal)==0)h.normal=unit_or_zero(rm_cross(rm_sub(builder.vertices[i1],builder.vertices[i0]),rm_sub(builder.vertices[i2],builder.vertices[i0])));
            h.color=builder.color_source==1 && i0<builder.vertex_colors.size()?builder.vertex_colors[i0]:color_to(f.color);
            best=h;
        }
        if(best)hits.push_back(*best);
    }
    finish(hits,first_only);
    return hits;
}
std::vector<Hit> intersect(const Mesh& mesh,Vec origin,Vec dir,bool first_only){
    std::vector<Hit> hits;
    for(std::size_t gi=0;gi<mesh.groups.size();++gi){
        const auto& g=mesh.groups[gi];
        std::size_t at=0;
        for(unsigned fi=0;fi<g.face_count;++fi){
            const unsigned size=g.vertex_per_face?g.vertex_per_face:(fi<g.face_sizes.size()?g.face_sizes[fi]:0);
            if(at+size>g.indices.size())break;
            const auto corner=[&](unsigned k){
                const auto index=g.indices[at+k];
                const std::size_t base=static_cast<std::size_t>(index)*9;
                return base+9<=g.vertices.size()?&g.vertices[base]:nullptr;
            };
            std::optional<Hit> best;
            for(unsigned k=1;size>=3 && k+1<size;++k){
                const float* a=corner(0);const float* b=corner(k);const float* c=corner(k+1);
                if(!a || !b || !c)continue;
                const auto r=triangle(origin,dir,vec(a[0],a[1],a[2]),vec(b[0],b[1],b[2]),vec(c[0],c[1],c[2]));
                if(!r || (best && best->distance<=(*r)[0]))continue;
                Hit h;h.face=fi;h.group=static_cast<std::int32_t>(gi);h.distance=(*r)[0];
                h.position=rm_add(origin,rm_scale(dir,(*r)[0]));
                const float w0=1-(*r)[1]-(*r)[2];
                h.u=w0*a[6]+(*r)[1]*b[6]+(*r)[2]*c[6];h.v=w0*a[7]+(*r)[1]*b[7]+(*r)[2]*c[7];
                h.normal=unit_or_zero(vec(w0*a[3]+(*r)[1]*b[3]+(*r)[2]*c[3],w0*a[4]+(*r)[1]*b[4]+(*r)[2]*c[4],w0*a[5]+(*r)[1]*b[5]+(*r)[2]*c[5]));
                h.color=std::bit_cast<std::uint32_t>(a[8]);
                best=h;
            }
            if(best)hits.push_back(*best);
            at+=size;
        }
    }
    finish(hits,first_only);
    return hits;
}

// ---- 漸進網格 ----
// 以最短邊優先合併：被移除的頂點併入目標頂點（目標位置不變），序列依合併先後排列。
void build_collapses(ProgressiveMesh& mesh){
    mesh.collapses.clear();
    if(!mesh.base)return;
    const auto& b=*mesh.base;
    const auto n=b.vertices.size();
    std::vector<std::uint32_t> parent(n);
    for(std::size_t i=0;i<n;++i)parent[i]=static_cast<std::uint32_t>(i);
    const auto find=[&](std::uint32_t v){while(parent[v]!=v){parent[v]=parent[parent[v]];v=parent[v];}return v;};
    using Edge=std::tuple<float,std::uint32_t,std::uint32_t>;
    std::priority_queue<Edge,std::vector<Edge>,std::greater<>> queue;
    const auto length=[&](std::uint32_t x,std::uint32_t y){return rm_length(rm_sub(b.vertices[x],b.vertices[y]));};
    std::set<std::pair<std::uint32_t,std::uint32_t>> seen;
    for(const auto& f:b.faces)for(std::size_t k=0;k<f.vertices.size();++k){
        auto x=f.vertices[k],y=f.vertices[(k+1)%f.vertices.size()];
        if(x>=n || y>=n || x==y)continue;
        if(x>y)std::swap(x,y);
        if(seen.emplace(x,y).second)queue.emplace(length(x,y),x,y);
    }
    while(!queue.empty()){
        const auto [len,x,y]=queue.top();queue.pop();
        const auto rx=find(x),ry=find(y);
        if(rx==ry)continue;
        if(rx!=x || ry!=y){queue.emplace(length(rx,ry),std::min(rx,ry),std::max(rx,ry));continue;}
        (void)len;
        // 編號較大的頂點併入較小者，讓剩下的頂點維持在陣列前段。
        const auto keep=std::min(rx,ry),remove=std::max(rx,ry);
        parent[remove]=keep;
        mesh.collapses.emplace_back(remove,keep);
    }
}
std::shared_ptr<MeshBuilder> progressive_level(const ProgressiveMesh& mesh,std::uint32_t vertices){
    auto out=std::make_shared<MeshBuilder>();
    if(!mesh.base)return out;
    const auto& b=*mesh.base;
    *out=b;out->refs=1;out->held.clear();out->destroy_callbacks.clear();
    const auto total=b.vertices.size();
    const std::size_t remove=vertices>=total?0:std::min(mesh.collapses.size(),total-vertices);
    std::vector<std::uint32_t> map(total);
    for(std::size_t i=0;i<total;++i)map[i]=static_cast<std::uint32_t>(i);
    for(std::size_t i=0;i<remove;++i)map[mesh.collapses[i].first]=mesh.collapses[i].second;
    const auto resolve=[&](std::uint32_t v){unsigned guard=0;while(v<total && map[v]!=v && guard++<total)v=map[v];return v;};
    out->faces.clear();
    for(const auto& f:b.faces){
        Face g=f;g.object.reset();g.vertices.clear();g.normals.clear();
        for(std::size_t k=0;k<f.vertices.size();++k){
            const auto v=f.vertices[k]<total?resolve(f.vertices[k]):f.vertices[k];
            if(!g.vertices.empty() && (g.vertices.back()==v || (k+1==f.vertices.size() && g.vertices.front()==v)))continue;
            g.vertices.push_back(v);
            if(k<f.normals.size())g.normals.push_back(f.normals[k]);
        }
        if(g.normals.size()!=g.vertices.size())g.normals.clear();
        std::set<std::uint32_t> distinct(g.vertices.begin(),g.vertices.end());
        if(distinct.size()>=3)out->faces.push_back(std::move(g));
    }
    return out;
}

// ---- X 檔 ----
namespace {
using d3d9_xfile::Token;
class XReader {
public:
    explicit XReader(const std::vector<Token>& tokens):t(tokens){}
    XScene read(){
        XScene scene;
        while(i<t.size()){
            punctuation();if(i>=t.size())break;
            const auto word=t[i++].text;
            if(word=="template"){if(i<t.size())++i;skip_object();}
            else if(word=="Frame")scene.frames.push_back(frame(0));
            else if(word=="Mesh")scene.meshes.push_back(mesh());
            else if(word=="Material"){const auto name=optional_name();named_materials[name]=material_body();}
            else if(word=="AnimationSet"){std::string name;scene.animation_sets.push_back(animation_set(name));scene.animation_set_names.push_back(std::move(name));}
            else if(word=="Animation"){scene.animation_sets.push_back({animation()});scene.animation_set_names.push_back(scene.animation_sets.back().front().name);}
            else if(word=="{"){--i;skip_object();}
            else skip_object();
        }
        return scene;
    }
private:
    const std::vector<Token>& t;std::size_t i{};
    std::map<std::string,XMaterial> named_materials;
    std::map<std::string,XMesh> named_meshes;
    std::map<std::string,XFrame> named_frames;
    // { 名稱 } 參考會複製整棵子樹：累計展開後的節點與頂點數，避免巢狀參考造成指數成長。
    std::map<std::string,std::size_t> mesh_cost,frame_cost;
    std::size_t expanded{};
    static constexpr std::size_t expand_limit=std::size_t{1}<<24;
    void charge(std::size_t n){expanded+=n;check(expanded<=expand_limit,"參考展開過大");}
    static void check(bool ok,const char* what){if(!ok)throw std::invalid_argument(std::string("X 檔格式錯誤：")+what);}
    bool is(std::string_view s)const{return i<t.size() && !t[i].numeric && t[i].text==s;}
    void punctuation(){while(is(";") || is(","))++i;}
    double number(){punctuation();check(i<t.size() && t[i].numeric,"缺少數值");return t[i++].number;}
    float real(){const auto v=number();check(std::isfinite(v),"數值無效");return static_cast<float>(v);}
    std::uint32_t integer(std::uint32_t limit=16777216){
        const auto v=number();check(v>=0 && v<=limit && std::floor(v)==v,"整數無效");return static_cast<std::uint32_t>(v);
    }
    std::string optional_name(){
        if(is("{"))return {};
        check(i<t.size() && !t[i].numeric,"缺少物件名稱");
        return t[i++].text;
    }
    void open(){check(is("{"),"缺少 {");++i;}
    void close(){punctuation();check(is("}"),"缺少 }");++i;}
    // 從名稱或 { 開始略過整個物件。
    void skip_object(){
        while(i<t.size() && !is("{"))++i;
        check(i<t.size(),"物件不完整");
        unsigned depth=0;
        do{if(is("{"))++depth;else if(is("}"))--depth;++i;}while(i<t.size() && depth);
        check(!depth,"物件不完整");
    }
    std::string string_value(){punctuation();check(i<t.size() && !t[i].numeric,"缺少字串");return t[i++].text;}
    // 物件內的 { 參考名稱 }
    std::optional<std::string> reference(){
        if(!is("{"))return std::nullopt;
        check(i+2<t.size() && !t[i+1].numeric,"參考不完整");
        if(t[i+2].text!="}")return std::nullopt;
        auto name=t[i+1].text;i+=3;return name;
    }
    XMaterial material_body(){
        XMaterial m;open();
        m.face={real(),real(),real(),real()};
        m.power=real();
        m.specular={real(),real(),real(),1};
        m.emissive={real(),real(),real(),1};
        for(;;){
            punctuation();if(is("}")){++i;break;}
            check(i<t.size(),"Material 不完整");
            const auto word=t[i++].text;
            if(word=="TextureFilename" || word=="TextureFileName"){(void)optional_name();open();m.texture=string_value();close();}
            else skip_object();
        }
        return m;
    }
    static std::size_t size_of(const XMesh& m){return 1+m.vertices.size()+m.normals.size()+m.faces.size();}
    XMesh mesh(){
        XMesh m;m.name=optional_name();open();
        const auto n=integer();
        m.vertices.resize(n);
        for(auto& v:m.vertices)v=vec(real(),real(),real());
        const auto faces=integer();
        m.faces.resize(faces);
        for(auto& f:m.faces){
            const auto count=integer(65536);check(count>=1,"面的頂點數無效");
            f.resize(count);for(auto& v:f){v=integer();check(v<n,"面的頂點索引超出範圍");}
        }
        for(;;){
            punctuation();if(is("}")){++i;break;}
            check(i<t.size(),"Mesh 不完整");
            const auto word=t[i++].text;
            if(word=="MeshNormals"){
                (void)optional_name();open();
                m.normals.resize(integer());for(auto& v:m.normals)v=vec(real(),real(),real());
                const auto count=integer();check(count==faces,"MeshNormals 面數不符");
                m.face_normals.resize(count);
                for(std::size_t f=0;f<count;++f){
                    const auto corners=integer(65536);check(corners==m.faces[f].size(),"MeshNormals 面頂點數不符");
                    m.face_normals[f].resize(corners);
                    for(auto& v:m.face_normals[f]){v=integer();check(v<m.normals.size(),"法線索引超出範圍");}
                }
                close();
            }else if(word=="MeshTextureCoords"){
                (void)optional_name();open();
                const auto count=integer();check(count==n,"MeshTextureCoords 數量不符");
                m.uvs.resize(count);for(auto& uv:m.uvs)uv={real(),real()};
                close();
            }else if(word=="MeshVertexColors"){
                (void)optional_name();open();
                const auto count=integer();m.vertex_colors.assign(n,0xffffffffU);m.has_vertex_colors=true;
                for(std::uint32_t k=0;k<count;++k){
                    const auto index=integer();check(index<n,"頂點色彩索引超出範圍");
                    Color c{real(),real(),real(),real()};
                    m.vertex_colors[index]=color_to(c);
                }
                close();
            }else if(word=="MeshMaterialList"){
                (void)optional_name();open();
                const auto count=integer(),indices=integer();
                check(indices==faces || indices==1 || !faces,"MeshMaterialList 面數不符");
                m.face_materials.resize(faces);
                for(std::uint32_t k=0;k<indices;++k){const auto v=integer();check(v<count,"材質索引超出範圍");if(k<faces)m.face_materials[k]=v;}
                if(indices==1)std::fill(m.face_materials.begin(),m.face_materials.end(),m.face_materials.empty()?0U:m.face_materials[0]);
                for(;;){
                    punctuation();if(is("}")){++i;break;}
                    if(const auto ref=reference()){
                        check(named_materials.contains(*ref),"參考的材質不存在");m.materials.push_back(named_materials.at(*ref));continue;
                    }
                    check(i<t.size(),"MeshMaterialList 不完整");
                    const auto word2=t[i++].text;
                    if(word2=="Material"){(void)optional_name();m.materials.push_back(material_body());}
                    else skip_object();
                }
                check(m.materials.size()==count,"MeshMaterialList 材質數不符");
            }else if(word=="{"){--i;if(!reference())skip_object();}
            else skip_object();
        }
        if(!m.name.empty()){named_meshes[m.name]=m;mesh_cost[m.name]=size_of(m);}
        return m;
    }
    XFrame frame(unsigned depth){std::size_t cost=0;return frame(depth,cost);}
    XFrame frame(unsigned depth,std::size_t& total){
        check(depth<256,"Frame 巢狀過深");
        std::size_t cost=1;
        XFrame f;f.name=optional_name();open();
        for(;;){
            punctuation();if(is("}")){++i;break;}
            if(const auto ref=reference()){
                if(const auto mesh_ref=named_meshes.find(*ref);mesh_ref!=named_meshes.end()){
                    const auto n=mesh_cost[*ref];charge(n);cost+=n;f.meshes.push_back(mesh_ref->second);
                }else if(const auto frame_ref=named_frames.find(*ref);frame_ref!=named_frames.end()){
                    const auto n=frame_cost[*ref];charge(n);cost+=n;f.frames.push_back(frame_ref->second);
                }
                continue;
            }
            check(i<t.size(),"Frame 不完整");
            const auto word=t[i++].text;
            if(word=="FrameTransformMatrix"){
                (void)optional_name();open();
                for(int r=0;r<4;++r)for(int c=0;c<4;++c)f.transform.m[r][c]=real();
                close();
            }else if(word=="Frame"){std::size_t child=0;f.frames.push_back(frame(depth+1,child));cost+=child;}
            else if(word=="Mesh"){f.meshes.push_back(mesh());cost+=size_of(f.meshes.back());}
            else skip_object();
        }
        if(!f.name.empty()){named_frames[f.name]=f;frame_cost[f.name]=cost;}
        total+=cost;
        return f;
    }
    XAnimation animation(){
        XAnimation a;a.name=optional_name();open();
        a.options=0x00000001|0x00000004|0x00000010|0x00000020;
        for(;;){
            punctuation();if(is("}")){++i;break;}
            if(const auto ref=reference()){a.frame=*ref;continue;}
            check(i<t.size(),"Animation 不完整");
            const auto word=t[i++].text;
            if(word=="AnimationKey"){
                (void)optional_name();open();
                const auto type=integer(4),count=integer();
                for(std::uint32_t k=0;k<count;++k){
                    const auto time=real();const auto values=integer(16);
                    std::vector<float> v(values);for(auto& x:v)x=real();
                    const auto add=[&](std::uint32_t key_type,std::initializer_list<float> data){
                        Animation::Key key;key.type=key_type;key.time=time;
                        std::size_t at=0;for(const auto x:data)if(at<4)key.k[at++]=x;
                        a.keys.push_back(key);
                    };
                    if(type==0){check(values==4,"旋轉鍵需要 4 個值");add(1,{v[0],v[1],v[2],v[3]});}
                    else if(type==1){check(values==3,"縮放鍵需要 3 個值");add(2,{v[0],v[1],v[2]});}
                    else if(type==2){check(values==3,"位置鍵需要 3 個值");add(3,{v[0],v[1],v[2]});}
                    else{
                        check(values==16,"矩陣鍵需要 16 個值");
                        Mat m{};for(int r=0;r<4;++r)for(int c=0;c<4;++c)m.m[r][c]=v[static_cast<std::size_t>(r*4+c)];
                        const Vec sx=vec(m.m[0][0],m.m[0][1],m.m[0][2]),sy=vec(m.m[1][0],m.m[1][1],m.m[1][2]),sz=vec(m.m[2][0],m.m[2][1],m.m[2][2]);
                        const float lx=rm_length(sx),ly=rm_length(sy),lz=rm_length(sz);
                        Mat r=identity();
                        const auto row=[&](int k,Vec axis,float len){const Vec u=len>0?rm_scale(axis,1/len):axis;r.m[k][0]=u.x;r.m[k][1]=u.y;r.m[k][2]=u.z;};
                        row(0,sx,lx);row(1,sy,ly);row(2,sz,lz);
                        const auto q=quaternion_from_matrix(r);
                        add(1,{q.s,q.v.x,q.v.y,q.v.z});add(2,{lx,ly,lz});add(3,{m.m[3][0],m.m[3][1],m.m[3][2]});
                    }
                }
                close();
            }else if(word=="AnimationOptions"){
                (void)optional_name();open();
                const auto open_closed=integer(),quality=integer();
                a.options&=~0x0000000fU;
                a.options|=(open_closed==0?0x00000002U:0x00000001U)|(quality==0?0x00000008U:0x00000004U);
                close();
            }else if(word=="Frame"){
                const auto f=frame(0);if(a.frame.empty())a.frame=f.name;
            }else skip_object();
        }
        std::stable_sort(a.keys.begin(),a.keys.end(),[](const Animation::Key& x,const Animation::Key& y){return x.time<y.time;});
        return a;
    }
    std::vector<XAnimation> animation_set(std::string& name){
        name=optional_name();open();
        std::vector<XAnimation> list;
        for(;;){
            punctuation();if(is("}")){++i;break;}
            check(i<t.size(),"AnimationSet 不完整");
            const auto word=t[i++].text;
            if(word=="Animation")list.push_back(animation());
            else skip_object();
        }
        return list;
    }
};
}
std::optional<XScene> parse_x(std::span<const std::uint8_t> bytes,std::string& error){
    try{
        const auto plain=d3d9_xfile::decompress(bytes);
        d3d9_xfile::Parser parser(std::span<const std::uint8_t>(plain.data(),plain.size()));
        XReader reader(parser.token_stream());
        return reader.read();
    }catch(const std::exception& e){error=e.what();return std::nullopt;}
}

namespace {
std::string number_text(float v){
    if(!std::isfinite(v))v=0;
    std::ostringstream s;s.imbue(std::locale::classic());s.setf(std::ios::fixed);s.precision(6);s<<v;return s.str();
}
std::string quoted(const std::string& text){
    std::string out="\"";
    for(const auto c:text){if(c=='"' || c=='\\')out+='\\';out+=c;}
    return out+"\"";
}
std::string identifier_text(const std::string& name){
    std::string out;
    for(const auto c:name)out+=std::isalnum(static_cast<unsigned char>(c)) || c=='_'?c:'_';
    if(out.empty() || std::isdigit(static_cast<unsigned char>(out[0])))out.insert(out.begin(),'_');
    return out;
}
constexpr const char* templates=
"template Header {\n <3D82AB43-62DA-11cf-AB39-0020AF71E433>\n WORD major;\n WORD minor;\n DWORD flags;\n}\n\n"
"template Vector {\n <3D82AB5E-62DA-11cf-AB39-0020AF71E433>\n FLOAT x;\n FLOAT y;\n FLOAT z;\n}\n\n"
"template Coords2d {\n <F6F23F44-7686-11cf-8F52-0040333594A3>\n FLOAT u;\n FLOAT v;\n}\n\n"
"template ColorRGBA {\n <35FF44E0-6C7C-11cf-8F52-0040333594A3>\n FLOAT red;\n FLOAT green;\n FLOAT blue;\n FLOAT alpha;\n}\n\n"
"template ColorRGB {\n <D3E16E81-7835-11cf-8F52-0040333594A3>\n FLOAT red;\n FLOAT green;\n FLOAT blue;\n}\n\n"
"template IndexedColor {\n <1630B820-7842-11cf-8F52-0040333594A3>\n DWORD index;\n ColorRGBA indexColor;\n}\n\n"
"template TextureFilename {\n <A42790E1-7810-11cf-8F52-0040333594A3>\n STRING filename;\n}\n\n"
"template Material {\n <3D82AB4D-62DA-11cf-AB39-0020AF71E433>\n ColorRGBA faceColor;\n FLOAT power;\n ColorRGB specularColor;\n ColorRGB emissiveColor;\n [...]\n}\n\n"
"template MeshFace {\n <3D82AB5F-62DA-11cf-AB39-0020AF71E433>\n DWORD nFaceVertexIndices;\n array DWORD faceVertexIndices[nFaceVertexIndices];\n}\n\n"
"template MeshTextureCoords {\n <F6F23F40-7686-11cf-8F52-0040333594A3>\n DWORD nTextureCoords;\n array Coords2d textureCoords[nTextureCoords];\n}\n\n"
"template MeshMaterialList {\n <F6F23F42-7686-11cf-8F52-0040333594A3>\n DWORD nMaterials;\n DWORD nFaceIndexes;\n array DWORD faceIndexes[nFaceIndexes];\n [Material]\n}\n\n"
"template MeshNormals {\n <F6F23F43-7686-11cf-8F52-0040333594A3>\n DWORD nNormals;\n array Vector normals[nNormals];\n DWORD nFaceNormals;\n array MeshFace faceNormals[nFaceNormals];\n}\n\n"
"template MeshVertexColors {\n <1630B821-7842-11cf-8F52-0040333594A3>\n DWORD nVertexColors;\n array IndexedColor vertexColors[nVertexColors];\n}\n\n"
"template Mesh {\n <3D82AB44-62DA-11cf-AB39-0020AF71E433>\n DWORD nVertices;\n array Vector vertices[nVertices];\n DWORD nFaces;\n array MeshFace faces[nFaces];\n [...]\n}\n\n";
}
// D3DRMXOFSAVE_NORMALS=1、TEXTURECOORDINATES=2、MATERIALS=4、TEXTURENAMES=8、TEMPLATES=16、TEXTURETOPOLOGY=32。
std::string write_x(const MeshBuilder& builder,const std::string& name,std::uint32_t options,
                    const std::function<std::string(const Texture&)>& texture_name){
    std::string s="xof 0302txt 0032\n";
    if(options&16U)s+=templates;
    s+="Mesh "+(name.empty()?std::string("Mesh"):identifier_text(name))+" {\n";
    s+=" "+std::to_string(builder.vertices.size())+";\n";
    for(std::size_t i=0;i<builder.vertices.size();++i){
        const auto& v=builder.vertices[i];
        s+=" "+number_text(v.x)+";"+number_text(v.y)+";"+number_text(v.z)+";"+(i+1<builder.vertices.size()?",":";")+"\n";
    }
    s+=" "+std::to_string(builder.faces.size())+";\n";
    for(std::size_t f=0;f<builder.faces.size();++f){
        const auto& face=builder.faces[f];
        s+=" "+std::to_string(face.vertices.size())+";";
        for(std::size_t k=0;k<face.vertices.size();++k)s+=std::to_string(face.vertices[k])+(k+1<face.vertices.size()?",":"");
        s+=std::string(";")+(f+1<builder.faces.size()?",":";")+"\n";
    }
    if(options&4U){
        // 材質依（面色、材質、貼圖）分組。
        std::vector<const Face*> unique;std::vector<std::uint32_t> index;
        for(const auto& face:builder.faces){
            std::size_t found=unique.size();
            for(std::size_t k=0;k<unique.size();++k)
                if(color_to(unique[k]->color)==color_to(face.color) && unique[k]->material==face.material && unique[k]->texture==face.texture){found=k;break;}
            if(found==unique.size())unique.push_back(&face);
            index.push_back(static_cast<std::uint32_t>(found));
        }
        if(!unique.empty()){
            s+=" MeshMaterialList {\n  "+std::to_string(unique.size())+";\n  "+std::to_string(index.size())+";\n";
            for(std::size_t k=0;k<index.size();++k)s+="  "+std::to_string(index[k])+(k+1<index.size()?",":";")+"\n";
            for(const auto* face:unique){
                const auto& c=face->color;
                const float power=face->material?face->material->power:0;
                const Color specular=face->material?face->material->specular:Color{0,0,0,1};
                const Color emissive=face->material?face->material->emissive:Color{0,0,0,1};
                s+="  Material {\n   "+number_text(c.r)+";"+number_text(c.g)+";"+number_text(c.b)+";"+number_text(c.a)+";;\n";
                s+="   "+number_text(power)+";\n";
                s+="   "+number_text(specular.r)+";"+number_text(specular.g)+";"+number_text(specular.b)+";;\n";
                s+="   "+number_text(emissive.r)+";"+number_text(emissive.g)+";"+number_text(emissive.b)+";;\n";
                if((options&8U) && face->texture){
                    const auto file=texture_name(*face->texture);
                    if(!file.empty())s+="   TextureFilename {\n    "+quoted(file)+";\n   }\n";
                }
                s+="  }\n";
            }
            s+=" }\n";
        }
    }
    if((options&1U) && !builder.normals.empty()){
        s+=" MeshNormals {\n  "+std::to_string(builder.normals.size())+";\n";
        for(std::size_t i=0;i<builder.normals.size();++i){
            const auto& n=builder.normals[i];
            s+="  "+number_text(n.x)+";"+number_text(n.y)+";"+number_text(n.z)+";"+(i+1<builder.normals.size()?",":";")+"\n";
        }
        s+="  "+std::to_string(builder.faces.size())+";\n";
        for(std::size_t f=0;f<builder.faces.size();++f){
            const auto& face=builder.faces[f];
            const auto& indices=face.normals.size()==face.vertices.size()?face.normals:face.vertices;
            s+="  "+std::to_string(indices.size())+";";
            for(std::size_t k=0;k<indices.size();++k){
                const auto v=indices[k]<builder.normals.size()?indices[k]:0U;
                s+=std::to_string(v)+(k+1<indices.size()?",":"");
            }
            s+=std::string(";")+(f+1<builder.faces.size()?",":";")+"\n";
        }
        s+=" }\n";
    }
    if((options&2U) && !builder.vertices.empty()){
        s+=" MeshTextureCoords {\n  "+std::to_string(builder.vertices.size())+";\n";
        for(std::size_t i=0;i<builder.vertices.size();++i){
            const auto uv=i<builder.uvs.size()?builder.uvs[i]:std::array<float,2>{0,0};
            s+="  "+number_text(uv[0])+";"+number_text(uv[1])+";"+(i+1<builder.vertices.size()?",":";")+"\n";
        }
        s+=" }\n";
    }
    if(builder.color_source==1 && !builder.vertex_colors.empty()){
        s+=" MeshVertexColors {\n  "+std::to_string(builder.vertex_colors.size())+";\n";
        for(std::size_t i=0;i<builder.vertex_colors.size();++i){
            const auto c=color_from(builder.vertex_colors[i]);
            s+="  "+std::to_string(i)+";"+number_text(c.r)+";"+number_text(c.g)+";"+number_text(c.b)+";"+number_text(c.a)+";;"+(i+1<builder.vertex_colors.size()?",":";")+"\n";
        }
        s+=" }\n";
    }
    s+="}\n";
    return s;
}
}
