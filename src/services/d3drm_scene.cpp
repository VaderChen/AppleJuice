// d3drm 場景模型的運算：矩陣、框架轉換與運動、網格建立器幾何、法線、包裹貼圖、動畫與持有關係。
// 影像解碼、挑選、漸進網格與 X 檔在 d3drm_scene_io.cpp。
#include "d3drm_scene.hpp"
#include <algorithm>
#include <limits>
#include <numbers>

namespace x64arm::d3drm {
namespace {
Mat rotation_part(const Mat& m){Mat r=m;r.m[3][0]=r.m[3][1]=r.m[3][2]=0;r.m[0][3]=r.m[1][3]=r.m[2][3]=0;r.m[3][3]=1;return r;}
Mat transposed(const Mat& m){Mat r{};for(int i=0;i<4;++i)for(int j=0;j<4;++j)r.m[i][j]=m.m[j][i];return r;}
Vec normalized(Vec v){const float n=rm_length(v);return n>0?rm_scale(v,1/n):v;}
Mat orientation_rows(Vec dir,Vec up){
    const Vec z=normalized(dir);
    Vec x=rm_cross(up,z);
    if(rm_length(x)<1e-12f){x=rm_cross(std::fabs(z.y)<0.99f?vec(0,1,0):vec(1,0,0),z);}
    x=normalized(x);const Vec y=rm_cross(z,x);
    Mat m=identity();
    m.m[0][0]=x.x;m.m[0][1]=x.y;m.m[0][2]=x.z;m.m[1][0]=y.x;m.m[1][1]=y.y;m.m[1][2]=y.z;m.m[2][0]=z.x;m.m[2][1]=z.y;m.m[2][2]=z.z;
    return m;
}
// 參考框架座標中的旋轉（列）換成框架本身的區域旋轉，保留平移。
void set_rotation_rows(Frame& frame,const Frame* reference,Mat rotation_in_reference){
    Mat world=rotation_in_reference;
    if(reference)world=multiply(world,rotation_part(world_transform(*reference)));
    if(const auto parent=frame.parent.lock())world=multiply(world,inverse(rotation_part(world_transform(*parent))));
    for(int i=0;i<3;++i)for(int j=0;j<3;++j)frame.transform.m[i][j]=world.m[i][j];
}
}

Mat inverse(const Mat& source){
    double a[4][8]{};
    for(int i=0;i<4;++i){for(int j=0;j<4;++j)a[i][j]=source.m[i][j];a[i][4+i]=1;}
    for(int c=0;c<4;++c){
        int pivot=c;for(int r=c+1;r<4;++r)if(std::fabs(a[r][c])>std::fabs(a[pivot][c]))pivot=r;
        if(std::fabs(a[pivot][c])<1e-30)return identity();
        if(pivot!=c)for(int j=0;j<8;++j)std::swap(a[c][j],a[pivot][j]);
        const double d=a[c][c];for(int j=0;j<8;++j)a[c][j]/=d;
        for(int r=0;r<4;++r)if(r!=c){const double f=a[r][c];if(f!=0)for(int j=0;j<8;++j)a[r][j]-=f*a[c][j];}
    }
    Mat r{};for(int i=0;i<4;++i)for(int j=0;j<4;++j)r.m[i][j]=static_cast<float>(a[i][4+j]);
    return r;
}
Mat rotation(Vec axis,float theta){
    axis=rm_unit(axis);
    const float s=std::sin(theta),c=std::cos(theta),v=1-c;
    Mat m=identity();
    m.m[0][0]=v*axis.x*axis.x+c;       m.m[1][0]=v*axis.x*axis.y-s*axis.z; m.m[2][0]=v*axis.x*axis.z+s*axis.y;
    m.m[0][1]=v*axis.y*axis.x+s*axis.z; m.m[1][1]=v*axis.y*axis.y+c;       m.m[2][1]=v*axis.y*axis.z-s*axis.x;
    m.m[0][2]=v*axis.z*axis.x-s*axis.y; m.m[1][2]=v*axis.z*axis.y+s*axis.x; m.m[2][2]=v*axis.z*axis.z+c;
    return m;
}
Mat translation(float x,float y,float z){Mat m=identity();m.m[3][0]=x;m.m[3][1]=y;m.m[3][2]=z;return m;}
Mat scaling(float x,float y,float z){Mat m=identity();m.m[0][0]=x;m.m[1][1]=y;m.m[2][2]=z;return m;}
// SetQuaternion 所用矩陣是 D3DRMMatrixFromQuaternion 的轉置；此處求其反運算。
Quat quaternion_from_matrix(const Mat& source){
    const Mat m=transposed(rotation_part(source));
    Quat q{};const float trace=m.m[0][0]+m.m[1][1]+m.m[2][2];
    if(trace>0){
        const float s=std::sqrt(trace+1)*2;q.s=s/4;q.v=vec((m.m[2][1]-m.m[1][2])/s,(m.m[0][2]-m.m[2][0])/s,(m.m[1][0]-m.m[0][1])/s);
    }else if(m.m[0][0]>m.m[1][1] && m.m[0][0]>m.m[2][2]){
        const float s=std::sqrt(1+m.m[0][0]-m.m[1][1]-m.m[2][2])*2;q.s=(m.m[2][1]-m.m[1][2])/s;q.v=vec(s/4,(m.m[0][1]+m.m[1][0])/s,(m.m[0][2]+m.m[2][0])/s);
    }else if(m.m[1][1]>m.m[2][2]){
        const float s=std::sqrt(1+m.m[1][1]-m.m[0][0]-m.m[2][2])*2;q.s=(m.m[0][2]-m.m[2][0])/s;q.v=vec((m.m[0][1]+m.m[1][0])/s,s/4,(m.m[1][2]+m.m[2][1])/s);
    }else{
        const float s=std::sqrt(1+m.m[2][2]-m.m[0][0]-m.m[1][1])*2;q.s=(m.m[1][0]-m.m[0][1])/s;q.v=vec((m.m[0][2]+m.m[2][0])/s,(m.m[1][2]+m.m[2][1])/s,s/4);
    }
    return q;
}

Mat world_transform(const Frame& frame){
    Mat m=frame.transform;
    unsigned depth=0;
    for(auto parent=frame.parent.lock();parent && depth<4096;parent=parent->parent.lock(),++depth)m=multiply(m,parent->transform);
    return m;
}
Mat relative_transform(const Frame& frame,const Frame* reference){
    const Mat world=world_transform(frame);
    return reference?multiply(world,inverse(world_transform(*reference))):world;
}
std::shared_ptr<Frame> scene_root(const std::shared_ptr<Frame>& frame){
    auto root=frame;unsigned depth=0;
    while(root && depth++<4096){const auto parent=root->parent.lock();if(!parent)break;root=parent;}
    return root;
}
void add_transform(Frame& frame,std::uint32_t combine,const Mat& m){
    if(combine==0)frame.transform=m;              // REPLACE
    else if(combine==1)frame.transform=multiply(m,frame.transform); // BEFORE
    else frame.transform=multiply(frame.transform,m);              // AFTER
}
void set_position(Frame& frame,const Frame* reference,Vec p){
    Vec world=reference?transform_point(world_transform(*reference),p):p;
    if(const auto parent=frame.parent.lock())world=transform_point(inverse(world_transform(*parent)),world);
    frame.transform.m[3][0]=world.x;frame.transform.m[3][1]=world.y;frame.transform.m[3][2]=world.z;
}
void set_orientation(Frame& frame,const Frame* reference,Vec dir,Vec up){set_rotation_rows(frame,reference,orientation_rows(dir,up));}
void set_quaternion(Frame& frame,const Frame* reference,Quat q){set_rotation_rows(frame,reference,transposed(rm_matrix(q)));}
// D3DRMCONSTRAIN_Z：只用 X、Y 旋轉（不滾轉）；_Y：只用 X、Z 旋轉（方向投影到目前的 YZ 平面）；_X：只用 Y、Z 旋轉（投影到 XZ 平面）。
bool look_at(Frame& frame,const Frame& target,const Frame* reference,std::uint32_t constraint){
    const Mat self=world_transform(frame);
    const Vec from=vec(self.m[3][0],self.m[3][1],self.m[3][2]);
    const Mat other=world_transform(target);
    Vec dir=rm_sub(vec(other.m[3][0],other.m[3][1],other.m[3][2]),from);
    if(rm_length(dir)<1e-12f)return false;
    Vec up=reference?transform_direction(world_transform(*reference),vec(0,1,0)):vec(0,1,0);
    const Vec current_x=normalized(vec(self.m[0][0],self.m[0][1],self.m[0][2]));
    const Vec current_y=normalized(vec(self.m[1][0],self.m[1][1],self.m[1][2]));
    if(constraint==1){dir=rm_sub(dir,rm_scale(current_x,rm_dot(dir,current_x)));up=current_y;}
    else if(constraint==2){dir=rm_sub(dir,rm_scale(current_y,rm_dot(dir,current_y)));up=current_y;}
    if(rm_length(dir)<1e-12f)return false;
    set_rotation_rows(frame,nullptr,orientation_rows(dir,up));
    return true;
}
void move(Frame& frame,float delta){
    if(frame.rotation_rate!=0){
        Vec axis=frame.rotation_axis;
        if(const auto reference=frame.rotation_reference.lock()){
            // 參考框架座標的軸換到框架本身的區域座標。
            axis=transform_direction(world_transform(*reference),axis);
            axis=transform_direction(inverse(rotation_part(world_transform(frame))),axis);
        }
        if(rm_length(axis)>0)frame.transform=multiply(rotation(axis,frame.rotation_rate*delta),frame.transform);
    }
    if(frame.velocity.x!=0 || frame.velocity.y!=0 || frame.velocity.z!=0){
        Vec v=frame.velocity;
        if(const auto reference=frame.velocity_reference.lock())v=transform_direction(world_transform(*reference),v);
        if(frame.velocity_with_rotation)v=transform_direction(rotation_part(world_transform(frame)),frame.velocity);
        if(const auto parent=frame.parent.lock())v=transform_direction(inverse(world_transform(*parent)),v);
        frame.transform.m[3][0]+=v.x*delta;frame.transform.m[3][1]+=v.y*delta;frame.transform.m[3][2]+=v.z*delta;
    }
}

Box bounds(const MeshBuilder& builder){
    Box box;
    for(const auto& v:builder.vertices){
        if(box.empty){box.min=box.max=v;box.empty=false;continue;}
        box.min=vec(std::min(box.min.x,v.x),std::min(box.min.y,v.y),std::min(box.min.z,v.z));
        box.max=vec(std::max(box.max.x,v.x),std::max(box.max.y,v.y),std::max(box.max.z,v.z));
    }
    return box;
}
Box bounds(const Mesh& mesh){
    Box box;
    for(const auto& g:mesh.groups)for(unsigned i=0;i<g.vertex_count;++i){
        const Vec v=vec(g.vertices[i*9],g.vertices[i*9+1],g.vertices[i*9+2]);
        if(box.empty){box.min=box.max=v;box.empty=false;continue;}
        box.min=vec(std::min(box.min.x,v.x),std::min(box.min.y,v.y),std::min(box.min.z,v.z));
        box.max=vec(std::max(box.max.x,v.x),std::max(box.max.y,v.y),std::max(box.max.z,v.z));
    }
    return box;
}

namespace {
Vec face_normal(const MeshBuilder& b,const Face& f){
    // Newell 法：多邊形不共面時仍穩定；左手座標、順時針為正面。
    Vec n{};
    for(std::size_t i=0;i<f.vertices.size();++i){
        const auto& a=b.vertices[f.vertices[i]];const auto& c=b.vertices[f.vertices[(i+1)%f.vertices.size()]];
        n.x+=(a.y-c.y)*(a.z+c.z);n.y+=(a.z-c.z)*(a.x+c.x);n.z+=(a.x-c.x)*(a.y+c.y);
    }
    return normalized(rm_scale(n,-1));
}
}
void generate_normals(MeshBuilder& builder,float crease,std::uint32_t flags){
    const bool use_crease=(flags&2)!=0;
    std::vector<Vec> face_normals;face_normals.reserve(builder.faces.size());
    for(const auto& f:builder.faces)face_normals.push_back(f.vertices.size()>=3?face_normal(builder,f):vec(0,0,0));
    std::vector<std::vector<std::size_t>> around(builder.vertices.size());
    for(std::size_t i=0;i<builder.faces.size();++i)for(const auto v:builder.faces[i].vertices)if(v<around.size())around[v].push_back(i);
    builder.normals.clear();
    if(!use_crease){
        // 每個頂點一個法線：相鄰面法線的平均。
        builder.normals.resize(builder.vertices.size(),vec(0,0,0));
        for(std::size_t v=0;v<around.size();++v){Vec n{};for(const auto f:around[v])n=rm_add(n,face_normals[f]);builder.normals[v]=normalized(n);}
        for(auto& f:builder.faces)f.normals=f.vertices;
    }else{
        // 只平均夾角小於 crease 的相鄰面；相同結果的法線共用。
        const float limit=std::cos(crease);
        std::map<std::tuple<float,float,float>,std::uint32_t> unique;
        for(std::size_t fi=0;fi<builder.faces.size();++fi){
            auto& f=builder.faces[fi];f.normals.assign(f.vertices.size(),0);
            for(std::size_t k=0;k<f.vertices.size();++k){
                Vec n{};
                for(const auto other:around[f.vertices[k]])if(rm_dot(face_normals[other],face_normals[fi])>=limit)n=rm_add(n,face_normals[other]);
                n=normalized(n);
                const auto key=std::make_tuple(n.x,n.y,n.z);
                auto it=unique.find(key);
                if(it==unique.end()){it=unique.emplace(key,static_cast<std::uint32_t>(builder.normals.size())).first;builder.normals.push_back(n);}
                f.normals[k]=it->second;
            }
        }
    }
    builder.touch();
}

bool add_faces(MeshBuilder& builder,std::span<const std::uint32_t> data,std::size_t base_vertex,std::size_t base_normal,bool has_normals,std::vector<std::size_t>* created){
    std::vector<Face> faces;std::size_t at=0;
    const std::size_t vertex_count=builder.vertices.size()-base_vertex,normal_count=builder.normals.size()-base_normal;
    while(at<data.size()){
        const auto count=data[at++];
        if(!count)break;
        const std::size_t width=has_normals?2:1;
        if(count<3 || count>65536 || data.size()-at<std::size_t{count}*width)return false;
        Face f;
        for(std::uint32_t i=0;i<count;++i){
            const auto v=data[at++];if(v>=vertex_count)return false;
            f.vertices.push_back(static_cast<std::uint32_t>(base_vertex+v));
            if(has_normals){const auto n=data[at++];if(n>=normal_count)return false;f.normals.push_back(static_cast<std::uint32_t>(base_normal+n));}
        }
        faces.push_back(std::move(f));
    }
    for(auto& f:faces){if(created)created->push_back(builder.faces.size());builder.faces.push_back(std::move(f));}
    builder.touch();
    return true;
}

void append(MeshBuilder& into,const MeshBuilder& from,const Mat* transform,bool copy_submeshes){
    if(&into==&from){const MeshBuilder snapshot=from;append(into,snapshot,transform,copy_submeshes);return;} // 附加自己時以快照走訪
    const auto vb=static_cast<std::uint32_t>(into.vertices.size()),nb=static_cast<std::uint32_t>(into.normals.size());
    const bool had_uv=into.uvs.size()==into.vertices.size();
    for(std::size_t i=0;i<from.vertices.size();++i){
        into.vertices.push_back(transform?transform_point(*transform,from.vertices[i]):from.vertices[i]);
        into.uvs.push_back(i<from.uvs.size()?from.uvs[i]:std::array<float,2>{0,0});
        into.vertex_colors.push_back(i<from.vertex_colors.size()?from.vertex_colors[i]:0xffffffffU);
    }
    (void)had_uv;
    for(const auto& n:from.normals)into.normals.push_back(transform?normalized(transform_direction(*transform,n)):n);
    for(auto f:from.faces){
        for(auto& v:f.vertices)v+=vb;
        for(auto& n:f.normals)n+=nb;
        f.object.reset();
        into.faces.push_back(std::move(f));
    }
    if(copy_submeshes)for(const auto& sub:from.submeshes)into.submeshes.push_back(sub);
    into.touch();
}
void append_mesh(MeshBuilder& into,const Mesh& from,const Mat* transform){
    for(const auto& g:from.groups){
        const auto base=static_cast<std::uint32_t>(into.vertices.size()),nbase=static_cast<std::uint32_t>(into.normals.size());
        for(unsigned i=0;i<g.vertex_count;++i){
            const float* v=&g.vertices[i*9];
            const Vec p=vec(v[0],v[1],v[2]),n=vec(v[3],v[4],v[5]);
            into.vertices.push_back(transform?transform_point(*transform,p):p);
            into.normals.push_back(transform?normalized(transform_direction(*transform,n)):n);
            into.uvs.push_back({v[6],v[7]});
            into.vertex_colors.push_back(std::bit_cast<std::uint32_t>(v[8]));
        }
        std::size_t at=0;
        for(unsigned f=0;f<g.face_count;++f){
            const unsigned size=g.vertex_per_face?g.vertex_per_face:(f<g.face_sizes.size()?g.face_sizes[f]:0);
            Face face;face.color=g.color;face.material=g.material;face.texture=g.texture;
            for(unsigned k=0;k<size && at<g.indices.size();++k,++at){face.vertices.push_back(base+g.indices[at]);face.normals.push_back(nbase+g.indices[at]);}
            if(face.vertices.size()>=3)into.faces.push_back(std::move(face));
        }
    }
    into.touch();
}
// 網格建立器轉成網格：依（材質、貼圖、面色）分組，面頂點各自展開成 D3DRMVERTEX。
std::shared_ptr<Mesh> build_mesh(const MeshBuilder& builder){
    auto mesh=std::make_shared<Mesh>();
    std::map<std::tuple<const void*,const void*,std::uint32_t>,std::size_t> groups;
    for(const auto& f:builder.faces){
        const auto key=std::make_tuple(static_cast<const void*>(f.material.get()),static_cast<const void*>(f.texture.get()),color_to(f.color));
        auto it=groups.find(key);
        if(it==groups.end()){
            Group g;g.color=f.color;g.material=f.material;g.texture=f.texture;g.quality=builder.quality;g.mapping=builder.perspective?4U:0U;
            it=groups.emplace(key,mesh->groups.size()).first;mesh->groups.push_back(std::move(g));
        }
        auto& g=mesh->groups[it->second];
        for(std::size_t k=0;k<f.vertices.size();++k){
            const auto vi=f.vertices[k];
            const Vec p=builder.vertices[vi];
            const Vec n=k<f.normals.size() && f.normals[k]<builder.normals.size()?builder.normals[f.normals[k]]:vec(0,0,0);
            const auto uv=vi<builder.uvs.size()?builder.uvs[vi]:std::array<float,2>{0,0};
            const auto color=builder.color_source==1 && vi<builder.vertex_colors.size()?builder.vertex_colors[vi]:color_to(f.color);
            g.vertices.insert(g.vertices.end(),{p.x,p.y,p.z,n.x,n.y,n.z,uv[0],uv[1],std::bit_cast<float>(color)});
            g.indices.push_back(g.vertex_count++);
        }
        g.face_sizes.push_back(static_cast<std::uint32_t>(f.vertices.size()));++g.face_count;
    }
    for(auto& g:mesh->groups){
        const bool uniform=!g.face_sizes.empty() && std::all_of(g.face_sizes.begin(),g.face_sizes.end(),[&](auto n){return n==g.face_sizes.front();});
        g.vertex_per_face=uniform?g.face_sizes.front():0;
    }
    return mesh;
}
// 合併位置、法線相同的頂點，移除未使用的頂點與法線。
void optimize(MeshBuilder& builder){
    std::map<std::tuple<float,float,float,float,float,std::uint32_t>,std::uint32_t> unique;
    std::vector<std::uint32_t> remap(builder.vertices.size());
    MeshBuilder out;
    for(std::size_t i=0;i<builder.vertices.size();++i){
        const auto& v=builder.vertices[i];
        const auto uv=i<builder.uvs.size()?builder.uvs[i]:std::array<float,2>{0,0};
        const auto color=i<builder.vertex_colors.size()?builder.vertex_colors[i]:0xffffffffU;
        const auto key=std::make_tuple(v.x,v.y,v.z,uv[0],uv[1],color);
        auto it=unique.find(key);
        if(it==unique.end()){it=unique.emplace(key,static_cast<std::uint32_t>(out.vertices.size())).first;out.vertices.push_back(v);out.uvs.push_back(uv);out.vertex_colors.push_back(color);}
        remap[i]=it->second;
    }
    std::map<std::tuple<float,float,float>,std::uint32_t> normals;std::vector<std::uint32_t> nremap(builder.normals.size());
    for(std::size_t i=0;i<builder.normals.size();++i){
        const auto& n=builder.normals[i];const auto key=std::make_tuple(n.x,n.y,n.z);
        auto it=normals.find(key);
        if(it==normals.end()){it=normals.emplace(key,static_cast<std::uint32_t>(out.normals.size())).first;out.normals.push_back(n);}
        nremap[i]=it->second;
    }
    for(auto& f:builder.faces){for(auto& v:f.vertices)v=remap[v];for(auto& n:f.normals)if(n<nremap.size())n=nremap[n];}
    builder.vertices=std::move(out.vertices);builder.uvs=std::move(out.uvs);builder.vertex_colors=std::move(out.vertex_colors);builder.normals=std::move(out.normals);
    builder.touch();
}

// 包裹貼圖：包裹座標系以 origin 為原點、direction 為 z、up 為 y、x=y×z。
// 平面：u=su·x−ou、v=−sv·y−ov；圓柱：u=su·θ/2π−ou（θ=atan2(x,z)）、v=−sv·y−ov；球面：u 同圓柱、v=sv·φ/π−ov（φ 由 +y 起算）；
// 鍍鉻：以反射方向的球面座標；平面化（SHEET）：以法線方向投影；方塊（BOX）：依法線主軸選面後套用平面公式。
std::array<float,2> wrap_uv(const Wrap& wrap,const Mat& to_wrap_space,Vec position,Vec normal){
    const Vec z=normalized(wrap.direction);
    Vec x=rm_cross(wrap.up,z);if(rm_length(x)<1e-12f)x=vec(1,0,0);x=normalized(x);
    const Vec y=rm_cross(z,x);
    const Vec p0=rm_sub(transform_point(to_wrap_space,position),wrap.origin);
    const Vec n0=normalized(transform_direction(to_wrap_space,normal));
    const Vec p=vec(rm_dot(p0,x),rm_dot(p0,y),rm_dot(p0,z));
    const Vec n=vec(rm_dot(n0,x),rm_dot(n0,y),rm_dot(n0,z));
    constexpr float pi=std::numbers::pi_v<float>;
    float u=0,v=0;
    switch(wrap.type){
    case 0:u=p.x;v=-p.y;break; // FLAT
    case 1:u=std::atan2(p.x,p.z)/(2*pi);v=-p.y;break; // CYLINDER
    case 2:{const Vec d=normalized(p);u=std::atan2(d.x,d.z)/(2*pi);v=std::acos(std::clamp(d.y,-1.f,1.f))/pi;break;} // SPHERE
    case 3:{ // CHROME：觀察方向為 z
        const Vec r=rm_sub(vec(0,0,1),rm_scale(n,2*n.z));
        const Vec d=normalized(r);u=std::atan2(d.x,d.z)/(2*pi);v=std::acos(std::clamp(d.y,-1.f,1.f))/pi;break;}
    case 4:u=p.x+n.x;v=-(p.y+n.y);break; // SHEET
    case 5:{ // BOX
        const float ax=std::fabs(n.x),ay=std::fabs(n.y),az=std::fabs(n.z);
        if(az>=ax && az>=ay){u=p.x;v=-p.y;}else if(ax>=ay){u=p.z;v=-p.y;}else{u=p.x;v=-p.z;}
        break;}
    default:break;
    }
    return {wrap.su*u-wrap.ou,wrap.sv*v-wrap.ov};
}

namespace {
Vec catmull(Vec p0,Vec p1,Vec p2,Vec p3,float t){
    const float t2=t*t,t3=t2*t;
    const auto c=[&](float a,float b,float c2,float d){return 0.5f*(2*b+(-a+c2)*t+(2*a-5*b+4*c2-d)*t2+(-a+3*b-3*c2+d)*t3);};
    return vec(c(p0.x,p1.x,p2.x,p3.x),c(p0.y,p1.y,p2.y,p3.y),c(p0.z,p1.z,p2.z,p3.z));
}
}
// 依 D3DRMANIMATION_OPEN／CLOSED 處理時間：CLOSED 時在第一與最後一個鍵之間循環（最後一段回到第一個鍵）。
Pose evaluate(const Animation& a,float time){
    Pose pose;
    const bool closed=(a.options&2)!=0,spline=(a.options&8)!=0;
    for(const std::uint32_t type:{1U,2U,3U}){
        std::vector<const Animation::Key*> keys;
        for(const auto& k:a.keys)if(k.type==type)keys.push_back(&k);
        if(keys.empty())continue;
        std::size_t lo=0,hi=0;float t=0;
        const float first=keys.front()->time,last=keys.back()->time;
        if(keys.size()==1){lo=hi=0;}
        else{
            float when=time;
            if(closed && last>first){const float span=last-first;when=first+std::fmod(std::fmod(time-first,span)+span,span);}
            if(when<=first){lo=hi=0;}
            else if(when>=last){lo=hi=keys.size()-1;}
            else{
                hi=1;while(hi<keys.size() && keys[hi]->time<when)++hi;
                lo=hi-1;const float d=keys[hi]->time-keys[lo]->time;t=d>0?(when-keys[lo]->time)/d:0;
            }
        }
        const auto v=[&](std::size_t i){return vec(keys[i]->k[0],keys[i]->k[1],keys[i]->k[2]);};
        if(type==1){
            Quat qa{keys[lo]->k[0],vec(keys[lo]->k[1],keys[lo]->k[2],keys[lo]->k[3])},qb{keys[hi]->k[0],vec(keys[hi]->k[1],keys[hi]->k[2],keys[hi]->k[3])};
            pose.rotation=lo==hi?qa:rm_slerp(qa,qb,t);
        }else if(type==2)pose.scale=lo==hi?v(lo):rm_add(v(lo),rm_scale(rm_sub(v(hi),v(lo)),t));
        else{
            if(lo==hi)pose.position=v(lo);
            else if(spline){
                const std::size_t a0=lo>0?lo-1:(closed?keys.size()-1:lo),a3=hi+1<keys.size()?hi+1:(closed?0:hi);
                pose.position=catmull(v(a0),v(lo),v(hi),v(a3),t);
            }else pose.position=rm_add(v(lo),rm_scale(rm_sub(v(hi),v(lo)),t));
        }
    }
    return pose;
}
void apply(Frame& frame,const Pose& pose){
    if(pose.rotation || pose.scale){
        Mat r=pose.rotation?transposed(rm_matrix(*pose.rotation)):rotation_part(frame.transform);
        if(pose.scale){for(int j=0;j<3;++j){r.m[0][j]*=pose.scale->x;r.m[1][j]*=pose.scale->y;r.m[2][j]*=pose.scale->z;}}
        for(int i=0;i<3;++i)for(int j=0;j<3;++j)frame.transform.m[i][j]=r.m[i][j];
    }
    if(pose.position){frame.transform.m[3][0]=pose.position->x;frame.transform.m[3][1]=pose.position->y;frame.transform.m[3][2]=pose.position->z;}
}

void references(const Object& object,std::vector<std::shared_ptr<Object>>& out){
    const auto add=[&](const std::shared_ptr<Object>& p){if(p)out.push_back(p);};
    switch(object.kind){
    case Kind::Frame:{
        const auto& f=static_cast<const Frame&>(object);
        for(const auto& c:f.children)add(c);
        for(const auto& v:f.visuals)add(v.object);
        for(const auto& l:f.lights)add(l);
        add(f.background_image);add(f.texture);add(f.material);
        break;}
    case Kind::MeshBuilder:{
        const auto& b=static_cast<const MeshBuilder&>(object);
        for(const auto& f:b.faces){add(f.material);add(f.texture);}
        for(const auto& s:b.submeshes)add(s.object);
        break;}
    case Kind::Mesh:
        for(const auto& g:static_cast<const Mesh&>(object).groups){add(g.material);add(g.texture);}
        break;
    case Kind::Face:{
        const auto& f=static_cast<const FaceObject&>(object);
        if(f.owner.expired()){add(f.face.material);add(f.face.texture);}
        else add(f.owner.lock());
        break;}
    case Kind::AnimationSet:for(const auto& a:static_cast<const AnimationSet&>(object).animations)add(a.object);break;
    case Kind::Shadow:{const auto& s=static_cast<const Shadow&>(object);add(s.visual.object);add(s.light);break;}
    case Kind::ClippedVisual:add(static_cast<const ClippedVisual&>(object).visual.object);break;
    case Kind::ProgressiveMesh:add(static_cast<const ProgressiveMesh&>(object).base);break;
    case Kind::Viewport:{const auto& v=static_cast<const Viewport&>(object);add(v.camera);add(v.device);break;}
    case Kind::Interpolator:for(const auto& a:static_cast<const Interpolator&>(object).attached)add(a.object);break;
    default:
        if(object.kind>=Kind::FrameArray){
            const auto& a=static_cast<const Array&>(object);
            for(const auto& i:a.items)add(i.object);
            for(const auto& p:a.picks){add(p.visual.object);for(const auto& f:p.frames)add(f.object);}
        }
        break;
    }
}
}
