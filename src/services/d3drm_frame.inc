// d3drm 框架：IDirect3DRMFrame／Frame2／Frame3 的同步方法，以及場景走訪（挑選、包圍盒、繪製共用）。
// Move（含移動回呼）、Load、背景深度表面等需要客體呼叫的方法在 d3drm_root.inc 的非同步分派。
namespace d3drm {
namespace {
constexpr std::uint32_t frame_render_enable=1,frame_pick_enable=2;

struct VisualVisit {Ref visual;Mat world;std::vector<std::shared_ptr<Frame>> path;};
// 走訪 frame 之下所有視覺物件：框架作為視覺物件時以參考它的框架為父座標（實體化）。
void collect_visuals(const std::shared_ptr<Frame>& frame,const Mat& parent_world,std::vector<std::shared_ptr<Frame>>& path,
                     std::vector<VisualVisit>& out,unsigned depth,std::uint32_t require){
    if(depth>64 || out.size()>(1U<<20))return;
    if(require && !(frame->traversal&require))return;
    const Mat world=multiply(frame->transform,parent_world);
    path.push_back(frame);
    for(const auto& v:frame->visuals){
        if(!v.object)continue;
        if(v.object->kind==Kind::Frame)collect_visuals(std::static_pointer_cast<Frame>(v.object),world,path,out,depth+1,require);
        else out.push_back({v,world,path});
    }
    for(const auto& child:frame->children)collect_visuals(child,world,path,out,depth+1,require);
    path.pop_back();
}
std::vector<VisualVisit> visuals_under(const std::shared_ptr<Frame>& frame,std::uint32_t require){
    std::vector<VisualVisit> out;std::vector<std::shared_ptr<Frame>> path;
    const auto parent=frame->parent.lock();
    collect_visuals(frame,parent?world_transform(*parent):identity(),path,out,0,require);
    return out;
}
// 視覺物件的幾何（網格建立器或網格）；漸進網格取目前細節、裁切視覺物件取內含物件。
struct Geometry {std::shared_ptr<MeshBuilder> builder;std::shared_ptr<Mesh> mesh;};
Geometry geometry_of(const std::shared_ptr<Object>& visual,unsigned depth=0){
    if(!visual || depth>8)return {};
    switch(visual->kind){
    case Kind::MeshBuilder:return {std::static_pointer_cast<MeshBuilder>(visual),nullptr};
    case Kind::Mesh:return {nullptr,std::static_pointer_cast<Mesh>(visual)};
    case Kind::ProgressiveMesh:{
        const auto& pm=static_cast<const ProgressiveMesh&>(*visual);
        if(!pm.base)return {};
        return {progressive_level(pm,pm.vertex_target?pm.vertex_target:static_cast<std::uint32_t>(pm.base->vertices.size())),nullptr};
    }
    case Kind::ClippedVisual:return geometry_of(static_cast<const ClippedVisual&>(*visual).visual.object,depth+1);
    default:return {};
    }
}
// 視覺物件的全部幾何：網格建立器連同遞迴的子網格（與繪製端相同的深度限制）。
// pick 為真時略過未設 D3DRMMESHBUILDER_PICKENABLE 的建立器（子網格各自判斷）。
void collect_parts(const std::shared_ptr<MeshBuilder>& b,std::vector<Geometry>& out,bool pick,unsigned depth){
    if(!b || depth>8 || out.size()>=4096)return;
    if(!pick || (b->enable&2U))out.push_back({b,nullptr});
    for(const auto& s:b->submeshes)
        if(s.object && s.object->kind==Kind::MeshBuilder)collect_parts(std::static_pointer_cast<MeshBuilder>(s.object),out,pick,depth+1);
}
std::vector<Geometry> geometry_parts(const std::shared_ptr<Object>& visual,bool pick){
    std::vector<Geometry> out;
    const auto g=geometry_of(visual);
    if(g.mesh)out.push_back(g);
    else if(g.builder){
        if(visual && visual->kind==Kind::ProgressiveMesh)out.push_back(g);
        else collect_parts(g.builder,out,pick,0);
    }
    return out;
}
Box transformed_box(const Box& box,const Mat& m){
    Box out;
    if(box.empty)return out;
    for(int i=0;i<8;++i){
        const auto p=transform_point(m,vec(i&1?box.max.x:box.min.x,i&2?box.max.y:box.min.y,i&4?box.max.z:box.min.z));
        if(out.empty){out.min=out.max=p;out.empty=false;continue;}
        out.min=vec(std::min(out.min.x,p.x),std::min(out.min.y,p.y),std::min(out.min.z,p.z));
        out.max=vec(std::max(out.max.x,p.x),std::max(out.max.y,p.y),std::max(out.max.z,p.z));
    }
    return out;
}
void merge(Box& into,const Box& b){
    if(b.empty)return;
    if(into.empty){into=b;return;}
    into.min=vec(std::min(into.min.x,b.min.x),std::min(into.min.y,b.min.y),std::min(into.min.z,b.min.z));
    into.max=vec(std::max(into.max.x,b.max.x),std::max(into.max.y,b.max.y),std::max(into.max.z,b.max.z));
}
Box geometry_box(const Geometry& g){return g.builder?bounds(*g.builder):g.mesh?bounds(*g.mesh):Box{};}
void put_box(const Ctx& c,std::uint64_t p,const Box& b){c.putv(p,b.min);c.putv(p+12,b.max);}

std::shared_ptr<Frame> need_frame(const Ctx& c,std::uint64_t p){
    const auto f=frame_at(c,p);need(f!=nullptr,err_badobject);return f;
}
// 參考框架參數：NULL 表示場景根座標。
std::shared_ptr<Frame> reference_frame(const Ctx& c,std::uint64_t p){
    if(!p)return nullptr;
    return need_frame(c,p);
}
bool ancestor_of(const Frame& maybe_ancestor,const Frame& frame){
    auto cur=frame.parent.lock();
    for(unsigned guard=0;cur && guard<4096;++guard){if(cur.get()==&maybe_ancestor)return true;cur=cur->parent.lock();}
    return false;
}
// 回傳介面槽：Frame3 回傳第 3 版介面，其餘回傳第 1 版。
unsigned out_slot(const Ctx& c,const Object& o){return c.version>=3?version_slot(o,3):0;}

// 挑選結果（RayPick 與視埠 Pick 共用）。
std::vector<Picked> pick_ray(const Ctx&,const std::shared_ptr<Frame>& frame,const Mat& reference_world,Vec origin,Vec direction,std::uint32_t flags,unsigned frame_slot){
    struct Found {float distance;Picked pick;};
    std::vector<Found> found;
    const auto inverse_reference=inverse(reference_world);
    const auto ow=transform_point(reference_world,origin),dw=transform_direction(reference_world,direction);
    for(const auto& visit:visuals_under(frame,frame_pick_enable))for(const auto& g:geometry_parts(visit.visual.object,true)){
        const auto inv=inverse(visit.world);
        const auto o=transform_point(inv,ow),d=transform_direction(inv,dw);
        std::vector<Hit> hits;
        if(flags&1U){
            // 只測包圍盒（slab 法）。
            const auto box=geometry_box(g);if(box.empty)continue;
            float t0=0,t1=std::numeric_limits<float>::max();bool miss=false;
            const float oo[3]{o.x,o.y,o.z},dd[3]{d.x,d.y,d.z},lo[3]{box.min.x,box.min.y,box.min.z},hi[3]{box.max.x,box.max.y,box.max.z};
            for(int k=0;k<3 && !miss;++k){
                if(std::fabs(dd[k])<1e-12f){if(oo[k]<lo[k] || oo[k]>hi[k])miss=true;continue;}
                float a=(lo[k]-oo[k])/dd[k],b=(hi[k]-oo[k])/dd[k];if(a>b)std::swap(a,b);
                t0=std::max(t0,a);t1=std::min(t1,b);if(t0>t1)miss=true;
            }
            if(miss)continue;
            Hit h;h.position=vec(o.x+d.x*t0,o.y+d.y*t0,o.z+d.z*t0);h.distance=t0;hits.push_back(h);
        }else hits=g.builder?intersect(*g.builder,o,d,(flags&2U)!=0):intersect(*g.mesh,o,d,(flags&2U)!=0);
        for(const auto& h:hits){
            Picked p;p.visual=visit.visual;
            for(const auto& f:visit.path)p.frames.push_back({f,frame_slot});
            p.face=h.face;p.group=h.group;
            const auto world_pos=transform_point(visit.world,h.position);
            p.position=transform_point(inverse_reference,world_pos);
            if(flags&4U){p.tu=h.u;p.tv=h.v;}
            if(flags&8U)p.color=h.color;
            if(flags&16U){p.normal=transform_direction(inverse_reference,transform_direction(visit.world,h.normal));p.normal=rm_unit(p.normal);}
            const auto dx=world_pos.x-ow.x,dy=world_pos.y-ow.y,dz=world_pos.z-ow.z;
            found.push_back({std::sqrt(dx*dx+dy*dy+dz*dz),std::move(p)});
        }
    }
    std::stable_sort(found.begin(),found.end(),[](const Found& a,const Found& b){return a.distance<b.distance;});
    if((flags&2U) && found.size()>1)found.resize(1);
    std::vector<Picked> out;out.reserve(found.size());
    for(auto& f:found)out.push_back(std::move(f.pick));
    return out;
}

// 框架合併成單一網格建立器（Save 用；座標以 frame 為準）。
void flatten(const std::shared_ptr<Frame>& frame,MeshBuilder& out){
    const auto base=inverse(world_transform(*frame));
    for(const auto& visit:visuals_under(frame,0)){
        const auto m=multiply(visit.world,base);
        for(const auto& g:geometry_parts(visit.visual.object,false)){
            if(g.builder)append(out,*g.builder,&m,false);
            else if(g.mesh)append_mesh(out,*g.mesh,&m);
        }
    }
}

std::optional<std::uint64_t> frame_method(Ctx& c){
    if(c.self->kind!=Kind::Frame)return std::nullopt;
    auto& f=static_cast<Frame&>(*c.self);
    const auto self=std::static_pointer_cast<Frame>(c.self);
    const auto m=c.method;
    const auto root=root_of(c,f);
    // ---- 階層 ----
    if(m=="AddChild"){
        const auto child=need_frame(c,c.arg(1));
        need(child!=self && !ancestor_of(*child,f),err_badvalue);
        const auto old=child->parent.lock();
        if(old==self)return ok;
        // 先由新父框架持有，再從舊父框架移除，計數不會在中途歸零。
        child->parent=self;f.children.push_back(child);f.touch();sync(c,f);
        if(old){std::erase(old->children,child);old->touch();sync(c,*old);}
        return ok;
    }
    if(m=="DeleteChild"){
        const auto child=need_frame(c,c.arg(1));
        const auto it=std::find(f.children.begin(),f.children.end(),child);
        need(it!=f.children.end(),err_badvalue);
        f.children.erase(it);child->parent.reset();f.touch();sync(c,f);
        return ok;
    }
    if(m=="GetChildren"){
        need(c.arg(1)!=0,err_badvalue);
        std::vector<Ref> items;for(const auto& child:f.children)items.push_back({child,out_slot(c,*child)});
        c.put(c.arg(1),make_array(c,Kind::FrameArray,std::move(items),root));
        return ok;
    }
    if(m=="GetParent"){
        need(c.arg(1)!=0,err_badvalue);
        const auto parent=f.parent.lock();
        if(!parent){c.put(c.arg(1),0);return ok;}
        return give(c,c.arg(1),parent,out_slot(c,*parent));
    }
    if(m=="GetScene"){
        need(c.arg(1)!=0,err_badvalue);
        const auto scene=scene_root(self);
        return give(c,c.arg(1),scene,out_slot(c,*scene));
    }
    if(m=="AddLight"){
        const auto light=object_as<Light>(c,c.arg(1),{Kind::Light});need(light!=nullptr,err_badobject);
        if(std::find(f.lights.begin(),f.lights.end(),light)==f.lights.end()){f.lights.push_back(light);f.touch();sync(c,f);}
        return ok;
    }
    if(m=="DeleteLight"){
        const auto light=object_as<Light>(c,c.arg(1),{Kind::Light});need(light!=nullptr,err_badobject);
        const auto it=std::find(f.lights.begin(),f.lights.end(),light);need(it!=f.lights.end(),err_badvalue);
        f.lights.erase(it);f.touch();sync(c,f);return ok;
    }
    if(m=="GetLights"){
        need(c.arg(1)!=0,err_badvalue);
        std::vector<Ref> items;for(const auto& light:f.lights)items.push_back({light,0});
        c.put(c.arg(1),make_array(c,Kind::LightArray,std::move(items),root));
        return ok;
    }
    if(m=="AddVisual"){
        const auto v=ref_of(c,c.arg(1));need(v.object!=nullptr && visual_kind(v.object->kind),err_badobject);
        need(v.object!=c.self,err_badvalue);
        for(const auto& existing:f.visuals)if(existing.object==v.object)return ok;
        f.visuals.push_back({v.object,0});f.touch();sync(c,f);
        return ok;
    }
    if(m=="DeleteVisual"){
        const auto v=ref_of(c,c.arg(1));need(v.object!=nullptr,err_badobject);
        const auto it=std::find_if(f.visuals.begin(),f.visuals.end(),[&](const Ref& r){return r.object==v.object;});
        need(it!=f.visuals.end(),err_badvalue);
        f.visuals.erase(it);f.touch();sync(c,f);return ok;
    }
    if(m=="GetVisuals"){
        if(c.version>=3){
            // Frame3::GetVisuals(DWORD *count, IUnknown **visuals)
            need(c.arg(1)!=0,e_invalidarg);
            const auto count=static_cast<std::uint32_t>(f.visuals.size());
            if(!c.arg(2)){c.put32(c.arg(1),count);return ok;}
            const auto room=c.get32(c.arg(1));c.put32(c.arg(1),count);
            need(room>=count,err_badvalue);
            for(std::uint32_t i=0;i<count;++i)(void)give(c,c.arg(2)+static_cast<std::uint64_t>(i)*c.unit,f.visuals[i].object,0);
            return ok;
        }
        need(c.arg(1)!=0,err_badvalue);
        c.put(c.arg(1),make_array(c,Kind::VisualArray,f.visuals,root));
        return ok;
    }
    // ---- 轉換 ----
    if(m=="AddTransform"){need(c.arg(2)!=0,err_badvalue);need(c.u(1)<=2,err_badvalue);add_transform(f,c.u(1),c.getm(c.arg(2)));f.touch();return ok;}
    if(m=="AddTranslation"){need(c.u(1)<=2,err_badvalue);add_transform(f,c.u(1),translation(c.f(2),c.f(3),c.f(4)));f.touch();return ok;}
    if(m=="AddScale"){need(c.u(1)<=2,err_badvalue);add_transform(f,c.u(1),scaling(c.f(2),c.f(3),c.f(4)));f.touch();return ok;}
    if(m=="AddRotation"){
        need(c.u(1)<=2,err_badvalue);
        auto axis=vec(c.f(2),c.f(3),c.f(4));if(rm_length(axis)<1e-12f)return err_badvalue;
        axis=rm_unit(axis);add_transform(f,c.u(1),rotation(axis,c.f(5)));f.touch();return ok;
    }
    if(m=="GetTransform"){
        // Frame3::GetTransform(reference, matrix)；Frame／Frame2 為 GetTransform(matrix)。
        if(c.version>=3){
            need(c.arg(2)!=0,err_badvalue);
            const auto ref=reference_frame(c,c.arg(1));
            c.putm(c.arg(2),ref?relative_transform(f,ref.get()):f.transform);return ok;
        }
        need(c.arg(1)!=0,err_badvalue);c.putm(c.arg(1),f.transform);return ok;
    }
    if(m=="GetPosition"){
        need(c.arg(2)!=0,err_badvalue);
        const auto ref=reference_frame(c,c.arg(1));
        const auto t=relative_transform(f,ref.get());
        c.putv(c.arg(2),vec(t.m[3][0],t.m[3][1],t.m[3][2]));return ok;
    }
    if(m=="SetPosition"){const auto ref=reference_frame(c,c.arg(1));set_position(f,ref.get(),vec(c.f(2),c.f(3),c.f(4)));f.touch();return ok;}
    if(m=="GetOrientation"){
        need(c.arg(2)!=0 && c.arg(3)!=0,err_badvalue);
        const auto ref=reference_frame(c,c.arg(1));
        const auto t=relative_transform(f,ref.get());
        auto dir=vec(t.m[2][0],t.m[2][1],t.m[2][2]),up=vec(t.m[1][0],t.m[1][1],t.m[1][2]);
        dir=rm_unit(dir);up=rm_unit(up);c.putv(c.arg(2),dir);c.putv(c.arg(3),up);return ok;
    }
    if(m=="SetOrientation"){
        const auto ref=reference_frame(c,c.arg(1));
        const auto dir=vec(c.f(2),c.f(3),c.f(4)),up=vec(c.f(5),c.f(6),c.f(7));
        if(rm_length(dir)<1e-12f || rm_length(up)<1e-12f)return err_badvalue;
        set_orientation(f,ref.get(),dir,up);f.touch();return ok;
    }
    if(m=="SetQuaternion"){
        need(c.arg(2)!=0,err_badvalue);
        const auto ref=reference_frame(c,c.arg(1));
        Quat q;q.s=c.getf(c.arg(2));q.v=c.getv(c.arg(2)+4);
        set_quaternion(f,ref.get(),q);f.touch();return ok;
    }
    if(m=="GetRotation"){
        need(c.arg(2)!=0 && c.arg(3)!=0,err_badvalue);
        (void)reference_frame(c,c.arg(1));
        c.putv(c.arg(2),f.rotation_axis);c.putf(c.arg(3),f.rotation_rate);return ok;
    }
    if(m=="SetRotation"){
        const auto ref=reference_frame(c,c.arg(1));
        auto axis=vec(c.f(2),c.f(3),c.f(4));
        if(rm_length(axis)<1e-12f)return err_badvalue;
        axis=rm_unit(axis);
        f.rotation_axis=axis;f.rotation_rate=c.f(5);f.rotation_reference=ref;return ok;
    }
    if(m=="GetVelocity"){
        need(c.arg(2)!=0,err_badvalue);
        (void)reference_frame(c,c.arg(1));
        c.putv(c.arg(2),f.velocity);return ok;
    }
    if(m=="SetVelocity"){
        const auto ref=reference_frame(c,c.arg(1));
        f.velocity=vec(c.f(2),c.f(3),c.f(4));f.velocity_with_rotation=c.u(5)!=0;f.velocity_reference=ref;return ok;
    }
    if(m=="LookAt"){
        const auto target=need_frame(c,c.arg(1));
        const auto ref=reference_frame(c,c.arg(2));
        need(c.u(3)<=2,err_badvalue);
        if(!look_at(f,*target,ref.get(),c.u(3)))return err_badvalue;
        f.touch();return ok;
    }
    if(m=="Transform" || m=="InverseTransform"){
        need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);
        const auto w=world_transform(f);
        c.putv(c.arg(1),transform_point(m=="Transform"?w:inverse(w),c.getv(c.arg(2))));return ok;
    }
    if(m=="TransformVectors" || m=="InverseTransformVectors"){
        const auto count=c.u(2);
        need(count==0 || (c.arg(3)!=0 && c.arg(4)!=0),err_badvalue);
        need(count<=(1U<<24),err_badvalue);
        const auto ref=reference_frame(c,c.arg(1));
        auto t=relative_transform(f,ref.get());
        if(m=="InverseTransformVectors")t=inverse(t);
        for(std::uint32_t i=0;i<count;++i){
            const auto off=static_cast<std::uint64_t>(i)*12;
            c.putv(c.arg(3)+off,transform_point(t,c.getv(c.arg(4)+off)));
        }
        return ok;
    }
    if(m=="SetAxes"){
        const auto dir=vec(c.f(1),c.f(2),c.f(3)),up=vec(c.f(4),c.f(5),c.f(6));
        if(rm_length(dir)<1e-12f || rm_length(up)<1e-12f)return err_badvalue;
        f.axis_dir=dir;f.axis_up=up;return ok;
    }
    if(m=="GetAxes"){need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);c.putv(c.arg(1),f.axis_dir);c.putv(c.arg(2),f.axis_up);return ok;}
    if(m=="SetInheritAxes"){f.inherit_axes=c.u(1)!=0;return ok;}
    if(m=="GetInheritAxes")return f.inherit_axes?1U:0U;
    // ---- 外觀 ----
    if(m=="SetColor"){f.color=c.u(1);f.touch();return ok;}
    if(m=="SetColorRGB"){f.color=rm_color(c.f(1),c.f(2),c.f(3),1.0f);f.touch();return ok;}
    if(m=="GetColor")return f.color;
    if(m=="SetMaterialMode"){need(c.u(1)<=2,err_badvalue);f.material_mode=c.u(1);return ok;}
    if(m=="GetMaterialMode")return f.material_mode;
    if(m=="SetSortMode"){need(c.u(1)<=2,err_badvalue);f.sort_mode=c.u(1);return ok;}
    if(m=="GetSortMode")return f.sort_mode;
    if(m=="SetZbufferMode"){need(c.u(1)<=2,err_badvalue);f.zbuffer_mode=c.u(1);return ok;}
    if(m=="GetZbufferMode")return f.zbuffer_mode;
    if(m=="SetTexture"){
        std::shared_ptr<Texture> t;
        if(c.arg(1)){t=object_as<Texture>(c,c.arg(1),{Kind::Texture});need(t!=nullptr,err_badobject);}
        f.texture=t;f.touch();sync(c,f);return ok;
    }
    if(m=="GetTexture"){
        need(c.arg(1)!=0,err_badvalue);
        if(!f.texture){c.put(c.arg(1),0);return ok;}
        return give(c,c.arg(1),f.texture,out_slot(c,*f.texture));
    }
    if(m=="SetMaterial"){
        std::shared_ptr<Material> mat;
        if(c.arg(1)){mat=object_as<Material>(c,c.arg(1),{Kind::Material});need(mat!=nullptr,err_badobject);}
        f.material=mat;f.touch();sync(c,f);return ok;
    }
    if(m=="GetMaterial"){
        need(c.arg(1)!=0,err_badvalue);
        if(!f.material){c.put(c.arg(1),0);return ok;}
        return give(c,c.arg(1),f.material,out_slot(c,*f.material));
    }
    if(m=="SetTextureTopology"){f.topology_u=c.u(1)!=0;f.topology_v=c.u(2)!=0;return ok;}
    if(m=="GetTextureTopology"){need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);c.put32(c.arg(1),f.topology_u);c.put32(c.arg(2),f.topology_v);return ok;}
    if(m=="SetMaterialOverride"){
        need(c.arg(1)!=0,err_badvalue);
        const auto size=c.get32(c.arg(1));
        need(size>=8 && size<=256,err_badvalue);
        f.material_override.resize(size);c.memory.read(GuestAddress{c.arg(1)},f.material_override);
        return ok;
    }
    if(m=="GetMaterialOverride"){
        need(c.arg(1)!=0,err_badvalue);
        const auto size=c.get32(c.arg(1));need(size>=8,err_badvalue);
        std::vector<std::uint8_t> bytes(size,0);
        std::copy_n(f.material_override.begin(),std::min<std::size_t>(size,f.material_override.size()),bytes.begin());
        c.memory.write(GuestAddress{c.arg(1)},bytes);c.put32(c.arg(1),size);
        if(f.material_override.empty())c.put32(c.arg(1)+4,0);
        return ok;
    }
    if(m=="SetTraversalOptions"){need((c.u(1)&~3U)==0,err_badvalue);f.traversal=c.u(1);return ok;}
    if(m=="GetTraversalOptions"){need(c.arg(1)!=0,err_badvalue);c.put32(c.arg(1),f.traversal);return ok;}
    // ---- 場景（以本框架為場景根時有效） ----
    if(m=="SetSceneBackground"){f.background=c.u(1);return ok;}
    if(m=="SetSceneBackgroundRGB"){f.background=rm_color(c.f(1),c.f(2),c.f(3),1.0f);return ok;}
    if(m=="GetSceneBackground")return f.background;
    if(m=="SetSceneBackgroundImage"){
        std::shared_ptr<Texture> t;
        if(c.arg(1)){t=object_as<Texture>(c,c.arg(1),{Kind::Texture});need(t!=nullptr,err_badobject);}
        f.background_image=t;sync(c,f);return ok;
    }
    if(m=="SetSceneFogEnable"){f.fog_enable=c.u(1)!=0;return ok;}
    if(m=="GetSceneFogEnable")return f.fog_enable?1U:0U;
    if(m=="SetSceneFogColor"){f.fog_color=color_from(c.u(1));return ok;}
    if(m=="GetSceneFogColor")return color_to(f.fog_color);
    if(m=="SetSceneFogMode"){need(c.u(1)<=2,err_badvalue);f.fog_mode=c.u(1);return ok;}
    if(m=="GetSceneFogMode")return f.fog_mode;
    if(m=="SetSceneFogParams"){f.fog_start=c.f(1);f.fog_end=c.f(2);f.fog_density=c.f(3);return ok;}
    if(m=="GetSceneFogParams"){
        if(c.arg(1))c.putf(c.arg(1),f.fog_start);
        if(c.arg(2))c.putf(c.arg(2),f.fog_end);
        if(c.arg(3))c.putf(c.arg(3),f.fog_density);
        return ok;
    }
    if(m=="SetSceneFogMethod"){need(c.u(1)==1 || c.u(1)==2 || c.u(1)==4,err_badvalue);f.fog_method=c.u(1);return ok;} // VERTEX、TABLE、ANY
    if(m=="GetSceneFogMethod"){need(c.arg(1)!=0,err_badvalue);c.put32(c.arg(1),f.fog_method);return ok;}
    // ---- 包圍盒與挑選 ----
    if(m=="SetBox"){need(c.arg(1)!=0,err_badvalue);f.box_min=c.getv(c.arg(1));f.box_max=c.getv(c.arg(1)+12);f.box_enable=true;return ok;}
    if(m=="GetBox"){
        need(c.arg(1)!=0,err_badvalue);
        if(f.box_min.x==0 && f.box_max.x==0 && f.box_min.y==0 && f.box_max.y==0 && f.box_min.z==0 && f.box_max.z==0)return err_boxnotset;
        c.putv(c.arg(1),f.box_min);c.putv(c.arg(1)+12,f.box_max);return ok;
    }
    if(m=="SetBoxEnable"){f.box_enable=c.u(1)!=0;return ok;}
    if(m=="GetBoxEnable")return f.box_enable?1U:0U;
    if(m=="GetHierarchyBox"){
        need(c.arg(1)!=0,err_badvalue);
        const auto inv=inverse(world_transform(f));
        Box all;
        for(const auto& visit:visuals_under(self,0))
            for(const auto& g:geometry_parts(visit.visual.object,false))merge(all,transformed_box(geometry_box(g),multiply(visit.world,inv)));
        if(all.empty)return err_boxnotset;
        put_box(c,c.arg(1),all);return ok;
    }
    if(m=="RayPick"){
        need(c.arg(2)!=0 && c.arg(4)!=0,err_badvalue);
        const auto ref=reference_frame(c,c.arg(1));
        const auto dir=c.getv(c.arg(2)),pos=c.getv(c.arg(2)+12);
        const auto picks=pick_ray(c,self,ref?world_transform(*ref):identity(),pos,dir,c.u(3),c.version>=3?2U:0U);
        auto array=std::make_shared<Array>(Kind::Picked2Array);array->picks=picks;
        register_object(c,array,root);sync(c,*array);
        c.put(c.arg(4),pointer_of(c,*array,0U));
        return ok;
    }
    if(m=="AddMoveCallback" || m=="AddMoveCallback2"){
        need(c.arg(1)!=0,err_badvalue);
        const std::uint32_t flags=(m=="AddMoveCallback2" || c.version>=3)?c.u(3):0U; // Frame3::AddMoveCallback 也帶旗標
        need((flags&~1U)==0,err_badvalue);
        f.move_callbacks.push_back({c.arg(1),c.arg(2),flags,c.version});return ok;
    }
    if(m=="DeleteMoveCallback"){
        auto& list=f.move_callbacks;
        for(auto it=list.begin();it!=list.end();++it)if(it->callback==c.arg(1) && it->context==c.arg(2)){list.erase(it);break;}
        return ok;
    }
    if(m=="Save"){
        need(c.arg(1)!=0,err_badvalue);
        need(c.u(2)<=2,err_badvalue); // BINARY／COMPRESSED／TEXT 都輸出文字格式
        MeshBuilder merged;flatten(self,merged);
        const auto text=write_x(merged,f.name,c.u(3),[](const Texture& t){return t.name;});
        return c.h.write_file(read_text(c,c.arg(1),260),text)?ok:err_badfile;
    }
    return std::nullopt;
}
}
}
