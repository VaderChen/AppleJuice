// d3drm 根物件與分派：Direct3DRMCreate、IDirect3DRM／2／3、物件複製、X 檔載入（框架、網格建立器、漸進網格、
// 動畫組與 IDirect3DRM::Load 的回呼）、框架移動（含移動回呼）、Tick，以及所有介面方法的分派。
namespace d3drm {
namespace {
// ---- 複製 ----
template<class T> std::shared_ptr<T> copy_of(const Object& source){
    auto copy=std::make_shared<T>(static_cast<const T&>(source));
    copy->block=0;copy->refs=1;copy->destroying=false;copy->held.clear();copy->destroy_callbacks.clear();copy->age=1;
    return copy;
}
std::shared_ptr<MeshBuilder> clone_builder(Ctx& c,const MeshBuilder& source,const std::shared_ptr<Object>& root,unsigned depth){
    auto copy=copy_of<MeshBuilder>(source);
    for(auto& f:copy->faces)f.object.reset();
    copy->parent.reset();
    copy->submeshes.clear();
    register_object(c,copy,root);
    if(depth<16)for(const auto& sub:source.submeshes){
        if(!sub.object || sub.object->kind!=Kind::MeshBuilder)continue;
        auto child=clone_builder(c,static_cast<const MeshBuilder&>(*sub.object),root,depth+1);
        child->parent=copy;
        copy->submeshes.push_back({child,sub.slot});
        sync(c,*copy);
        release(c,child);
    }
    sync(c,*copy);
    return copy;
}
std::shared_ptr<Frame> clone_frame(Ctx& c,const Frame& source,const std::shared_ptr<Object>& root,unsigned depth){
    auto copy=copy_of<Frame>(source);
    copy->parent.reset();copy->children.clear();
    copy->background_depth_surface=0; // 客體 COM 參考不複製（來源框架仍持有）
    register_object(c,copy,root);
    if(depth<64)for(const auto& child:source.children){
        auto clone=clone_frame(c,*child,root,depth+1);
        clone->parent=copy;
        copy->children.push_back(clone);
        sync(c,*copy);
        release(c,clone);
    }
    sync(c,*copy);
    return copy;
}
std::shared_ptr<Object> clone_object(Ctx& c,const std::shared_ptr<Object>& source,const std::shared_ptr<Object>& root){
    std::shared_ptr<Object> copy;
    switch(source->kind){
    case Kind::Material:copy=copy_of<Material>(*source);break;
    case Kind::Light:copy=copy_of<Light>(*source);break;
    case Kind::Texture:{
        auto t=copy_of<Texture>(*source);
        t->owned_image=t->owned_pixels=t->owned_palette=0;t->owned_pixels_size=t->owned_palette_size=0;t->owned_generation=0;t->surface=0;t->serial=next_texture_serial(); // 表面貼圖的複製保留影像內容，不共用表面
        copy=t;break;
    }
    case Kind::Mesh:copy=copy_of<Mesh>(*source);break;
    case Kind::Wrap:copy=copy_of<Wrap>(*source);break;
    case Kind::Animation:copy=copy_of<Animation>(*source);break;
    case Kind::AnimationSet:copy=copy_of<AnimationSet>(*source);break;
    case Kind::UserVisual:copy=copy_of<UserVisual>(*source);break;
    case Kind::Shadow:copy=copy_of<Shadow>(*source);break;
    case Kind::ClippedVisual:copy=copy_of<ClippedVisual>(*source);break;
    case Kind::ProgressiveMesh:copy=copy_of<ProgressiveMesh>(*source);break;
    case Kind::Interpolator:{auto in=copy_of<Interpolator>(*source);in->attached.clear();copy=in;break;}
    case Kind::Face:{
        const auto& f=static_cast<const FaceObject&>(*source);
        auto face=std::make_shared<FaceObject>();
        face->name=f.name;face->app_data=f.app_data;
        if(const auto owner=f.owner.lock();owner && f.index<owner->faces.size()){
            // 已加入網格建立器的面：複製成獨立的面（自帶頂點與法線）。
            const auto& data=owner->faces[f.index];
            face->face=data;face->face.object.reset();
            face->face.vertices.clear();face->face.normals.clear();
            for(std::size_t k=0;k<data.vertices.size();++k){
                const auto v=data.vertices[k];
                face->face.vertices.push_back(static_cast<std::uint32_t>(face->vertices.size()));
                face->vertices.push_back(v<owner->vertices.size()?owner->vertices[v]:Vec{});
                face->uvs.push_back(v<owner->uvs.size()?owner->uvs[v]:std::array<float,2>{0,0});
                if(k<data.normals.size() && data.normals[k]<owner->normals.size()){
                    face->face.normals.push_back(static_cast<std::uint32_t>(face->normals.size()));
                    face->normals.push_back(owner->normals[data.normals[k]]);
                }
            }
        }else{
            face->face=f.face;face->vertices=f.vertices;face->normals=f.normals;face->uvs=f.uvs;
        }
        copy=face;break;
    }
    case Kind::MeshBuilder:return clone_builder(c,static_cast<const MeshBuilder&>(*source),root,0);
    case Kind::Frame:return clone_frame(c,static_cast<const Frame&>(*source),root,0);
    default:return nullptr;
    }
    register_object(c,copy,root);
    sync(c,*copy);
    return copy;
}

// ---- 建立 ----
// IDirect3DRM／2／3 建立函式傳回的介面：三版物件依版本，兩版物件（Viewport、Material…）在第 3 版取第 2 版。
unsigned create_slot(const Ctx& c,const Object& o){
    const auto& list=slots_of(o);
    unsigned versions=0;
    for(const auto& name:list)if(name!="IDirect3DRMObject2" && !name.starts_with("rec:"))++versions;
    if(versions>=3)return std::min(c.version>0?c.version-1:0U,versions-1);
    if(versions==2)return c.version>=3?1U:0U;
    return 0;
}
std::shared_ptr<Root> self_root(const Ctx& c){return std::static_pointer_cast<Root>(c.self);}
template<class T,class... A> std::shared_ptr<T> make(Ctx& c,A&&... args){
    auto o=std::make_shared<T>(std::forward<A>(args)...);
    register_object(c,o,c.self);
    return o;
}
// 新物件傳給呼叫端（建立時的計數交給呼叫端）。
std::uint32_t hand_out(Ctx& c,std::uint64_t out,const std::shared_ptr<Object>& o){
    c.put(out,pointer_of(c,*o,create_slot(c,*o)));
    return ok;
}
std::shared_ptr<Object> object_for_clsid(Ctx& c,const Guid& clsid){
    const auto is=[&](std::string_view name){const auto g=guid_named(name);return g && *g==clsid;};
    if(is("CLSID_CDirect3DRMDevice"))return make<Device>(c);
    if(is("CLSID_CDirect3DRMViewport"))return make<Viewport>(c);
    if(is("CLSID_CDirect3DRMFrame"))return make<Frame>(c);
    if(is("CLSID_CDirect3DRMMesh"))return make<Mesh>(c);
    if(is("CLSID_CDirect3DRMMeshBuilder"))return make<MeshBuilder>(c);
    if(is("CLSID_CDirect3DRMFace"))return make<FaceObject>(c);
    if(is("CLSID_CDirect3DRMLight"))return make<Light>(c);
    if(is("CLSID_CDirect3DRMTexture"))return make<Texture>(c);
    if(is("CLSID_CDirect3DRMWrap"))return make<Wrap>(c);
    if(is("CLSID_CDirect3DRMMaterial"))return make<Material>(c);
    if(is("CLSID_CDirect3DRMAnimation"))return make<Animation>(c);
    if(is("CLSID_CDirect3DRMAnimationSet"))return make<AnimationSet>(c);
    if(is("CLSID_CDirect3DRMUserVisual"))return make<UserVisual>(c);
    if(is("CLSID_CDirect3DRMShadow"))return make<Shadow>(c);
    if(is("CLSID_CDirect3DRMProgressiveMesh"))return make<ProgressiveMesh>(c);
    if(is("CLSID_CDirect3DRMClippedVisual"))return make<ClippedVisual>(c);
    if(is("CLSID_CDirect3DRMViewportInterpolator"))return make<Interpolator>(c,Kind::Viewport);
    if(is("CLSID_CDirect3DRMFrameInterpolator"))return make<Interpolator>(c,Kind::Frame);
    if(is("CLSID_CDirect3DRMMeshInterpolator"))return make<Interpolator>(c,Kind::Mesh);
    if(is("CLSID_CDirect3DRMLightInterpolator"))return make<Interpolator>(c,Kind::Light);
    if(is("CLSID_CDirect3DRMMaterialInterpolator"))return make<Interpolator>(c,Kind::Material);
    if(is("CLSID_CDirect3DRMTextureInterpolator"))return make<Interpolator>(c,Kind::Texture);
    return nullptr;
}

// ---- X 檔載入 ----
constexpr std::uint32_t load_byname=0x10,load_byposition=0x20;
// 讀取載入來源：檔名（含搜尋路徑）、資源、記憶體或 IStream。
Task load_source(Ctx& c,std::shared_ptr<Root> root,std::uint64_t source,std::uint32_t flags,std::vector<std::uint8_t>& out){
    out.clear();
    if(!source)co_return std::uint64_t{err_badvalue};
    switch(flags&0xfU){
    case 0:case 8:{
        auto bytes=load_named_file(c,root,read_text(c,source,1024));
        if(!bytes)co_return std::uint64_t{err_filenotfound};
        out=std::move(*bytes);break;
    }
    case 1:{
        auto bytes=c.h.resource(c.get(source),c.get(source+c.unit),c.get(source+2U*c.unit));
        if(!bytes)co_return std::uint64_t{err_filenotfound};
        out=std::move(*bytes);break;
    }
    case 2:{
        const auto memory=c.get(source);const auto size=c.get32(source+c.unit);
        if(!memory || !size || size>256U*1024U*1024U)co_return std::uint64_t{err_badvalue};
        out.resize(size);c.memory.read(GuestAddress{memory},out);break;
    }
    case 4:{
        Temp buffer(c,65536+8);
        for(unsigned guard=0;guard<4096;++guard){
            c.put32(buffer.at()+65536,0);
            const auto hr=co_await com_call(c,source,3,{buffer.at(),65536,buffer.at()+65536});
            const auto got=std::min<std::uint32_t>(c.get32(buffer.at()+65536),65536);
            if(got){const auto at=out.size();out.resize(at+got);c.memory.read(GuestAddress{buffer.at()},std::span(out.data()+at,got));}
            if(failed(hr) || got<65536)break;
        }
        if(out.empty())co_return std::uint64_t{err_badfile};
        break;
    }
    default:co_return std::uint64_t{err_badvalue};
    }
    co_return std::uint64_t{ok};
}
struct Selector {bool by_name{},by_position{};std::string name;std::uint32_t position{};};
Selector selector_of(const Ctx& c,std::uint64_t name,std::uint32_t flags){
    Selector s;
    if((flags&load_byname) && name){s.by_name=true;s.name=read_text(c,name,1024);}
    else if((flags&load_byposition) && name){s.by_position=true;s.position=c.get32(name);}
    return s;
}
void texture_names(const XMesh& m,std::set<std::string>& out){for(const auto& mat:m.materials)if(!mat.texture.empty())out.insert(mat.texture);}
void texture_names(const XFrame& f,std::set<std::string>& out,unsigned depth){
    if(depth>64)return;
    for(const auto& m:f.meshes)texture_names(m,out);
    for(const auto& child:f.frames)texture_names(child,out,depth+1);
}
// 一次載入的暫存：貼圖（依名稱）與待放開的建立計數。
struct LoadState {
    std::shared_ptr<Root> root;
    std::map<std::string,std::shared_ptr<Texture>> textures;
    std::vector<std::shared_ptr<Object>> created; // 載入期間建立、最後要放開建立計數的物件
    std::uint64_t texture_callback{},texture_context{};unsigned version{};
};
// 貼圖：有回呼時交給客體（D3DRMLOADTEXTURECALLBACK／3），否則依搜尋路徑載入檔案。
Task load_textures(Ctx& c,LoadState& state,std::set<std::string> names){
    for(const auto& name:names){
        if(state.textures.contains(name))continue;
        std::shared_ptr<Texture> texture;
        if(state.texture_callback){
            Temp text(c,name.size()+1+8);
            std::vector<std::uint8_t> bytes(name.begin(),name.end());bytes.push_back(0);
            c.memory.write(GuestAddress{text.at()+8},bytes);
            c.put(text.at(),0);
            const auto hr=co_await invoke({state.texture_callback,{text.at()+8,state.texture_context,text.at()},0});
            const auto pointer=c.get(text.at());
            if(!failed(hr&0xffffffffULL) && pointer)texture=object_as<Texture>(c,pointer,{Kind::Texture});
        }else if(auto bytes=load_named_file(c,state.root,name)){
            if(auto image=decode_image(*bytes)){
                texture=std::make_shared<Texture>();
                register_object(c,texture,state.root);
                texture->image=std::move(*image);texture->initialized=true;texture->name=name;
            }
        }
        if(texture){state.textures[name]=texture;state.created.push_back(texture);}
    }
    co_return std::uint64_t{ok};
}
std::shared_ptr<Material> material_from(Ctx& c,LoadState& state,const XMaterial& x){
    auto m=std::make_shared<Material>();
    register_object(c,m,state.root);
    m->power=x.power;m->specular=x.specular;m->emissive=x.emissive;m->diffuse=x.face;m->has_diffuse=true;
    state.created.push_back(m);
    return m;
}
// X 網格轉成網格建立器的內容（可加轉換後附加到既有建立器）。
void fill_builder(Ctx& c,LoadState& state,MeshBuilder& into,const XMesh& x,const Mat* transform){
    MeshBuilder tmp;
    tmp.vertices=x.vertices;tmp.normals=x.normals;
    tmp.uvs=x.uvs;tmp.uvs.resize(x.vertices.size(),{0,0});
    if(x.has_vertex_colors){tmp.vertex_colors=x.vertex_colors;tmp.vertex_colors.resize(x.vertices.size(),0xffffffffU);tmp.color_source=1;}
    else tmp.vertex_colors.assign(x.vertices.size(),0xffffffffU);
    std::vector<std::shared_ptr<Material>> materials;
    for(const auto& xm:x.materials)materials.push_back(material_from(c,state,xm));
    for(std::size_t i=0;i<x.faces.size();++i){
        const auto& indices=x.faces[i];
        if(indices.size()<3 || std::any_of(indices.begin(),indices.end(),[&](std::uint32_t v){return v>=x.vertices.size();}))continue;
        Face f;f.vertices=indices;
        if(i<x.face_normals.size() && x.face_normals[i].size()==indices.size() &&
           std::all_of(x.face_normals[i].begin(),x.face_normals[i].end(),[&](std::uint32_t n){return n<x.normals.size();}))f.normals=x.face_normals[i];
        std::size_t mi=x.materials.size();
        if(i<x.face_materials.size())mi=x.face_materials[i];
        else if(x.materials.size()==1)mi=0;
        if(mi<x.materials.size()){
            f.material=materials[mi];f.color=x.materials[mi].face;
            if(!x.materials[mi].texture.empty())
                if(const auto t=state.textures.find(x.materials[mi].texture);t!=state.textures.end())f.texture=t->second;
        }
        tmp.faces.push_back(std::move(f));
    }
    if(tmp.color_source==1)into.color_source=1;
    append(into,tmp,transform,false);
}
std::shared_ptr<MeshBuilder> builder_from(Ctx& c,LoadState& state,const XMesh& x){
    auto b=std::make_shared<MeshBuilder>();
    register_object(c,b,state.root);
    b->name=x.name;
    fill_builder(c,state,*b,x,nullptr);
    sync(c,*b);
    state.created.push_back(b);
    return b;
}
std::shared_ptr<Frame> frame_from(Ctx& c,LoadState& state,const XFrame& x,unsigned depth){
    auto f=std::make_shared<Frame>();
    register_object(c,f,state.root);
    f->name=x.name;f->transform=x.transform;
    state.created.push_back(f);
    for(const auto& m:x.meshes)f->visuals.push_back({builder_from(c,state,m),0});
    if(depth<64)for(const auto& child:x.frames){
        auto cf=frame_from(c,state,child,depth+1);
        cf->parent=f;f->children.push_back(cf);
    }
    sync(c,*f);
    return f;
}
void finish_load(Ctx& c,LoadState& state){
    for(const auto& o:state.created)release(c,o);
    state.created.clear();
}
// 依選擇器找出 X 檔中的網格（含框架內的網格與其轉換）。
struct MeshPick {const XMesh* mesh{};Mat transform=identity();};
void collect_meshes(const XFrame& f,const Mat& parent,std::vector<MeshPick>& out,unsigned depth){
    if(depth>64)return;
    const auto world=multiply(f.transform,parent);
    for(const auto& m:f.meshes)out.push_back({&m,world});
    for(const auto& child:f.frames)collect_meshes(child,world,out,depth+1);
}
std::vector<MeshPick> all_meshes(const XScene& scene){
    std::vector<MeshPick> out;
    for(const auto& m:scene.meshes)out.push_back({&m,identity()});
    for(const auto& f:scene.frames)collect_meshes(f,identity(),out,0);
    return out;
}
std::optional<std::size_t> select_index(const Selector& s,std::size_t count,const std::function<const std::string&(std::size_t)>& name_of){
    if(!count)return std::nullopt;
    if(s.by_position)return s.position<count?std::optional<std::size_t>(s.position):std::nullopt;
    if(s.by_name){for(std::size_t i=0;i<count;++i)if(name_of(i)==s.name)return i;return std::nullopt;}
    return 0;
}
Task parse_source(Ctx& c,std::shared_ptr<Root> root,std::uint64_t source,std::uint32_t flags,std::optional<XScene>& scene){
    std::vector<std::uint8_t> bytes;
    const auto hr=co_await load_source(c,root,source,flags,bytes);
    if(hr!=ok)co_return hr;
    std::string error;
    scene=parse_x(bytes,error);
    co_return std::uint64_t{scene?ok:err_badfile};
}
Task load_builder(Ctx& c,std::shared_ptr<MeshBuilder> b){
    LoadState state;state.root=root_of(c,*b);state.texture_callback=c.arg(4);state.texture_context=c.arg(5);state.version=c.version;
    std::optional<XScene> scene;
    const auto hr=co_await parse_source(c,state.root,c.arg(1),c.u(3),scene);
    if(hr!=ok)co_return hr;
    const auto meshes=all_meshes(*scene);
    const auto sel=selector_of(c,c.arg(2),c.u(3));
    const auto index=select_index(sel,meshes.size(),[&](std::size_t i)->const std::string&{return meshes[i].mesh->name;});
    if(!index)co_return std::uint64_t{err_notfound};
    std::set<std::string> names;
    // 未指定物件且檔案只有框架時，合併全部網格（依框架轉換）。
    const bool merge_all=!sel.by_name && !sel.by_position && scene->meshes.empty();
    for(std::size_t i=0;i<meshes.size();++i)if(merge_all || i==*index)texture_names(*meshes[i].mesh,names);
    (void)co_await load_textures(c,state,names);
    // 載入取代既有內容：既有的面物件轉為獨立的面。
    erase_faces(c,b,[](const Face&){return true;});
    b->vertices.clear();b->normals.clear();b->uvs.clear();b->vertex_colors.clear();
    for(std::size_t i=0;i<meshes.size();++i){
        if(!merge_all && i!=*index)continue;
        fill_builder(c,state,*b,*meshes[i].mesh,&meshes[i].transform);
        if(!merge_all && b->name.empty())b->name=meshes[i].mesh->name;
    }
    b->touch();sync(c,*b);
    finish_load(c,state);
    co_return std::uint64_t{ok};
}
Task load_progressive(Ctx& c,std::shared_ptr<ProgressiveMesh> pm){
    if(pm->base)co_return std::uint64_t{err_badobject};
    LoadState state;state.root=root_of(c,*pm);state.texture_callback=c.arg(4);state.texture_context=c.arg(5);
    std::optional<XScene> scene;
    const auto hr=co_await parse_source(c,state.root,c.arg(1),c.u(3),scene);
    if(hr!=ok)co_return hr;
    const auto meshes=all_meshes(*scene);
    const auto sel=selector_of(c,c.arg(2),c.u(3));
    const auto index=select_index(sel,meshes.size(),[&](std::size_t i)->const std::string&{return meshes[i].mesh->name;});
    if(!index)co_return std::uint64_t{err_notfound};
    std::set<std::string> names;texture_names(*meshes[*index].mesh,names);
    (void)co_await load_textures(c,state,names);
    auto base=std::make_shared<MeshBuilder>();
    register_object(c,base,state.root);
    fill_builder(c,state,*base,*meshes[*index].mesh,&meshes[*index].transform);
    sync(c,*base);
    state.created.push_back(base);
    if(base->faces.empty()){finish_load(c,state);co_return std::uint64_t{err_badpmdata};}
    pm->base=base;build_collapses(*pm);
    pm->status_flags=0x01|0x04|0x08|0x10; // VALID|BASEMESHCOMPLETE|COMPLETE|RENDERABLE
    pm->touch();sync(c,*pm);
    finish_load(c,state);
    co_return std::uint64_t{ok};
}
// 框架載入：選定的框架（或全部頂層框架）成為子框架，頂層網格成為視覺物件。
Task load_frame(Ctx& c,std::shared_ptr<Frame> target){
    LoadState state;state.root=root_of(c,*target);state.texture_callback=c.arg(4);state.texture_context=c.arg(5);
    std::optional<XScene> scene;
    const auto hr=co_await parse_source(c,state.root,c.arg(1),c.u(3),scene);
    if(hr!=ok)co_return hr;
    const auto sel=selector_of(c,c.arg(2),c.u(3));
    std::set<std::string> names;
    for(const auto& f:scene->frames)texture_names(f,names,0);
    for(const auto& m:scene->meshes)texture_names(m,names);
    (void)co_await load_textures(c,state,names);
    bool any=false;
    if(sel.by_name || sel.by_position){
        const auto index=select_index(sel,scene->frames.size(),[&](std::size_t i)->const std::string&{return scene->frames[i].name;});
        if(index){
            auto f=frame_from(c,state,scene->frames[*index],0);
            f->parent=target;target->children.push_back(f);any=true;
        }else{
            const auto mi=select_index(sel,scene->meshes.size(),[&](std::size_t i)->const std::string&{return scene->meshes[i].name;});
            if(mi){target->visuals.push_back({builder_from(c,state,scene->meshes[*mi]),0});any=true;}
        }
    }else{
        for(const auto& x:scene->frames){auto f=frame_from(c,state,x,0);f->parent=target;target->children.push_back(f);any=true;}
        for(const auto& m:scene->meshes){target->visuals.push_back({builder_from(c,state,m),0});any=true;}
    }
    target->touch();sync(c,*target);
    finish_load(c,state);
    co_return std::uint64_t{any?ok:err_notfound};
}
std::shared_ptr<Frame> find_frame(const std::shared_ptr<Frame>& frame,const std::string& name,unsigned depth){
    if(!frame || depth>64)return nullptr;
    if(frame->name==name)return frame;
    for(const auto& child:frame->children)if(auto f=find_frame(child,name,depth+1))return f;
    for(const auto& v:frame->visuals)
        if(v.object && v.object->kind==Kind::Frame)if(auto f=find_frame(std::static_pointer_cast<Frame>(v.object),name,depth+1))return f;
    return nullptr;
}
// 動畫參考的框架：先找本次載入建立的框架，再找 parent 子樹。
std::vector<Ref> animations_from(Ctx& c,LoadState& state,const std::vector<XAnimation>& set,const std::shared_ptr<Frame>& parent,
                                 const std::vector<std::shared_ptr<Frame>>& loaded={}){
    std::vector<Ref> out;
    for(const auto& x:set){
        auto a=std::make_shared<Animation>();
        register_object(c,a,state.root);
        a->name=x.name;a->keys=x.keys;a->options=x.options;
        for(auto& k:a->keys)k.id=a->next_id++;
        sort_keys(*a);
        if(!x.frame.empty()){
            std::shared_ptr<Frame> target;
            for(const auto& f:loaded)if((target=find_frame(f,x.frame,0)))break;
            if(!target && parent)target=find_frame(parent,x.frame,0);
            a->frame=target;
        }
        state.created.push_back(a);
        out.push_back({a,0});
    }
    return out;
}
// AnimationSet::Load(source, id, options, 貼圖回呼, 內容, parent)：選定的動畫組；有 parent 時檔案中的框架階層
// （含網格與貼圖）建立為 parent 的子框架，動畫依名稱連到這些框架。
Task load_animation_set(Ctx& c,std::shared_ptr<AnimationSet> set){
    LoadState state;state.root=root_of(c,*set);state.texture_callback=c.arg(4);state.texture_context=c.arg(5);
    std::optional<XScene> scene;
    const auto hr=co_await parse_source(c,state.root,c.arg(1),c.u(3),scene);
    if(hr!=ok)co_return hr;
    const auto sel=selector_of(c,c.arg(2),c.u(3));
    if(scene->animation_sets.empty())co_return std::uint64_t{err_notfound};
    std::size_t index=0;
    if(sel.by_name || sel.by_position){
        const auto found=select_index(sel,scene->animation_sets.size(),[&](std::size_t i)->const std::string&{return scene->animation_set_names[i];});
        if(!found)co_return std::uint64_t{err_notfound};
        index=*found;
    }
    const auto parent=c.arg(6)?frame_at(c,c.arg(6)):nullptr;
    if(c.arg(6) && !parent)co_return std::uint64_t{err_badobject};
    std::vector<std::shared_ptr<Frame>> loaded;
    if(parent){
        std::set<std::string> names;
        for(const auto& f:scene->frames)texture_names(f,names,0);
        (void)co_await load_textures(c,state,names);
        for(const auto& x:scene->frames){
            auto f=frame_from(c,state,x,0);
            f->parent=parent;parent->children.push_back(f);loaded.push_back(f);
        }
        if(!loaded.empty()){parent->touch();sync(c,*parent);}
    }
    for(auto& r:animations_from(c,state,scene->animation_sets[index],parent,loaded))set->animations.push_back(r);
    set->touch();sync(c,*set);
    finish_load(c,state);
    co_return std::uint64_t{ok};
}
// IDirect3DRM::Load：依 IID 清單建立頂層物件並呼叫 D3DRMLOADCALLBACK（物件、IID、內容）。
Task load_objects(Ctx& c){
    const auto root=self_root(c);
    LoadState state;state.root=root;state.texture_callback=c.arg(8);state.texture_context=c.arg(9);
    if(!c.arg(3) || !c.u(4) || !c.arg(6))co_return std::uint64_t{err_badvalue};
    std::optional<XScene> scene;
    const auto hr=co_await parse_source(c,root,c.arg(1),c.u(5),scene);
    if(hr!=ok)co_return hr;
    const auto parent=c.arg(10)?frame_at(c,c.arg(10)):nullptr;
    // 每種物件取 IID 清單中第一個相符的介面。
    std::vector<std::pair<std::uint64_t,std::string_view>> iids;
    for(std::uint32_t i=0;i<std::min<std::uint32_t>(c.u(4),256);++i){
        const auto p=c.get(c.arg(3)+static_cast<std::uint64_t>(i)*c.unit);
        if(!p)continue;
        if(const auto name=iid_name(c.guid(p)))iids.emplace_back(p,*name);
    }
    const auto iid_for=[&](std::string_view base)->std::optional<std::pair<std::uint64_t,std::string_view>>{
        for(const auto& entry:iids){
            const auto name=entry.second;
            if(name==base || (name.size()==base.size()+1 && name.starts_with(base) && name.back()>='2' && name.back()<='3'))return entry;
        }
        return std::nullopt;
    };
    std::set<std::string> names;
    for(const auto& f:scene->frames)texture_names(f,names,0);
    for(const auto& m:scene->meshes)texture_names(m,names);
    (void)co_await load_textures(c,state,names);
    const auto sel=selector_of(c,c.arg(2),c.u(5));
    struct Item {std::shared_ptr<Object> object;std::uint64_t iid;std::string_view iface;};
    const auto frame_iid=iid_for("IDirect3DRMFrame");
    const auto builder_iid=iid_for("IDirect3DRMMeshBuilder");
    const auto pm_iid=iid_for("IDirect3DRMProgressiveMesh");
    const auto set_iid=iid_for("IDirect3DRMAnimationSet");
    // 先依選擇器（名稱比對框架、網格與動畫組；位置依整體順序）決定要建立的項目，只建立被選中的物件。
    enum class Source:std::uint8_t {Frame,Mesh,Set};
    struct Candidate {Source source;std::size_t index;const std::string* name;};
    std::vector<Candidate> candidates;
    if(frame_iid)for(std::size_t i=0;i<scene->frames.size();++i)candidates.push_back({Source::Frame,i,&scene->frames[i].name});
    if(builder_iid || pm_iid)for(std::size_t i=0;i<scene->meshes.size();++i)candidates.push_back({Source::Mesh,i,&scene->meshes[i].name});
    if(set_iid)for(std::size_t i=0;i<scene->animation_sets.size();++i)candidates.push_back({Source::Set,i,&scene->animation_set_names[i]});
    if(sel.by_name)std::erase_if(candidates,[&](const Candidate& k){return *k.name!=sel.name;});
    if(sel.by_position){
        if(sel.position>=candidates.size())candidates.clear();
        else candidates={candidates[sel.position]};
    }
    if(candidates.empty()){finish_load(c,state);co_return std::uint64_t{err_notfound};}
    std::vector<Item> items;
    std::vector<std::shared_ptr<Frame>> loaded;
    for(const auto& k:candidates){
        if(k.source!=Source::Frame)continue;
        auto f=frame_from(c,state,scene->frames[k.index],0);
        if(parent){f->parent=parent;parent->children.push_back(f);sync(c,*parent);}
        loaded.push_back(f);
        items.push_back({f,frame_iid->first,frame_iid->second});
    }
    for(const auto& k:candidates){
        if(k.source==Source::Mesh){
            const auto& m=scene->meshes[k.index];
            if(builder_iid){auto b=builder_from(c,state,m);items.push_back({b,builder_iid->first,builder_iid->second});}
            else{
                auto pm=std::make_shared<ProgressiveMesh>();
                register_object(c,pm,root);state.created.push_back(pm);
                auto base=builder_from(c,state,m);
                pm->base=base;build_collapses(*pm);pm->status_flags=0x1d;sync(c,*pm);
                items.push_back({pm,pm_iid->first,pm_iid->second});
            }
        }else if(k.source==Source::Set){
            auto set=std::make_shared<AnimationSet>();
            register_object(c,set,root);state.created.push_back(set);
            set->animations=animations_from(c,state,scene->animation_sets[k.index],parent,loaded);
            sync(c,*set);
            items.push_back({set,set_iid->first,set_iid->second});
        }
    }
    // 回呼取得的介面由回呼自行 AddRef 保留；載入端在回呼後放開建立計數。
    for(std::size_t i=0;i<items.size();++i){
        const auto object=items[i].object;
        const auto pointer=pointer_of(c,*object,items[i].iface);
        (void)co_await invoke({c.arg(6),{pointer,items[i].iid,c.arg(7)},0});
    }
    finish_load(c,state);
    co_return std::uint64_t{ok};
}

// ---- 框架移動與 Tick ----
// 移動回呼：void (CDECL*)(IDirect3DRMFrame[3]*, void*, D3DVALUE delta)；PREORDER 在子框架前、POSTORDER 在子框架後。
// 走訪期間持有框架的參考（回呼中的 DeleteChild／Release 不會在走訪中途銷毀它）；
// 每次呼叫回呼與處理子框架前都確認框架仍存在。
Task move_frame(Ctx& c,std::shared_ptr<Frame> frame,float delta,unsigned depth);
Task move_frame_inner(Ctx& c,std::shared_ptr<Frame> frame,float delta,unsigned depth){
    const auto callbacks=frame->move_callbacks;
    const auto call=[&](const Frame::Move& m){
        const unsigned slot=m.version>=3?2U:m.version==2?1U:0U;
        return invoke({m.callback,{pointer_of(c,*frame,slot),m.context,std::bit_cast<std::uint32_t>(delta)},1U<<2});
    };
    for(const auto& m:callbacks){if(!frame->block)co_return std::uint64_t{ok};if(!(m.flags&1U))(void)co_await call(m);}
    if(!frame->block)co_return std::uint64_t{ok};
    d3drm::move(*frame,delta);
    frame->touch();
    const auto children=frame->children;
    for(const auto& child:children){if(!frame->block)co_return std::uint64_t{ok};if(child->block)(void)co_await move_frame(c,child,delta,depth+1);}
    for(const auto& m:callbacks){if(!frame->block)co_return std::uint64_t{ok};if(m.flags&1U)(void)co_await call(m);}
    co_return std::uint64_t{ok};
}
Task move_frame(Ctx& c,std::shared_ptr<Frame> frame,float delta,unsigned depth){
    if(depth>64 || !frame->block)co_return std::uint64_t{ok};
    add_ref(*frame);
    std::exception_ptr failure;
    try{(void)co_await move_frame_inner(c,frame,delta,depth);}catch(...){failure=std::current_exception();}
    release(c,frame);
    if(failure)std::rethrow_exception(failure);
    co_return std::uint64_t{ok};
}
std::vector<std::shared_ptr<Object>> alive(const Root& root,Kind kind){
    std::vector<std::shared_ptr<Object>> out;
    for(const auto& w:root.created)if(auto o=w.lock();o && o->kind==kind && o->block)out.push_back(o);
    return out;
}
Task tick(Ctx& c,std::shared_ptr<Root> root,float delta){
    for(const auto& o:alive(*root,Kind::Frame)){
        const auto f=std::static_pointer_cast<Frame>(o);
        if(f->block && !f->parent.lock())(void)co_await move_frame(c,f,delta,0);
    }
    const auto devices=alive(*root,Kind::Device);
    for(const auto& o:devices){
        const auto d=std::static_pointer_cast<Device>(o);
        if(!d->initialized)continue;
        std::vector<std::shared_ptr<Viewport>> viewports;
        for(const auto& w:d->viewports)if(auto v=w.lock())viewports.push_back(std::static_pointer_cast<Viewport>(v));
        for(const auto& v:viewports){
            if(!d->block || !v->block || !v->initialized || !v->camera)continue;
            (void)co_await clear_viewport(c,v,3);
            if(!v->block || !v->camera)continue;
            (void)co_await render_viewport(c,v,scene_root(v->camera));
        }
        if(d->block)(void)co_await update_device(c,d);
    }
    co_return std::uint64_t{ok};
}

// ---- IDirect3DRM ----
std::uint32_t init_texture_file(Ctx& c,const std::shared_ptr<Texture>& t,const std::string& name){
    const auto r=init_texture_bytes(*t,load_named_file(c,self_root(c),name));
    if(r==ok)t->name=name;
    return r;
}
std::optional<std::uint64_t> rm_method(Ctx& c){
    if(c.self->kind!=Kind::Rm)return std::nullopt;
    auto& root=static_cast<Root&>(*c.self);
    const auto m=c.method;
    const auto out_arg=[&](unsigned i){need(c.arg(i)!=0,err_badvalue);c.put(c.arg(i),0);return c.arg(i);};
    if(m=="CreateObject"){
        const auto out=c.arg(4);need(out!=0 && c.arg(1)!=0 && c.arg(3)!=0,err_badvalue);c.put(out,0);
        if(c.arg(2))return class_e_noaggregation;
        const auto o=object_for_clsid(c,c.guid(c.arg(1)));
        if(!o)return 0x80040154U; // REGDB_E_CLASSNOTREG
        return give_iid(c,out,o,c.arg(3),true);
    }
    if(m=="CreateFrame"){
        const auto out=out_arg(2);
        std::shared_ptr<Frame> parent;
        if(c.arg(1)){parent=frame_at(c,c.arg(1));need(parent!=nullptr,err_badobject);}
        auto f=make<Frame>(c);
        if(parent){f->parent=parent;parent->children.push_back(f);sync(c,*parent);}
        return hand_out(c,out,f);
    }
    if(m=="CreateMesh"){const auto out=out_arg(1);return hand_out(c,out,make<Mesh>(c));}
    if(m=="CreateMeshBuilder"){const auto out=out_arg(1);return hand_out(c,out,make<MeshBuilder>(c));}
    if(m=="CreateFace"){const auto out=out_arg(1);return hand_out(c,out,make<FaceObject>(c));}
    if(m=="CreateAnimation"){const auto out=out_arg(1);return hand_out(c,out,make<Animation>(c));}
    if(m=="CreateAnimationSet"){const auto out=out_arg(1);return hand_out(c,out,make<AnimationSet>(c));}
    if(m=="CreateProgressiveMesh"){const auto out=out_arg(1);return hand_out(c,out,make<ProgressiveMesh>(c));}
    if(m=="CreateTexture"){
        const auto out=out_arg(2);
        need(c.arg(1)!=0,err_badvalue);
        auto image=read_guest_image(c,c.arg(1));
        if(!image)return err_badvalue;
        auto t=make<Texture>(c);
        t->colors=root.texture_colors;t->shades=root.texture_shades;
        (void)init_texture(*t,std::move(*image),c.arg(1));
        return hand_out(c,out,t);
    }
    if(m=="LoadTexture"){
        const auto out=out_arg(2);need(c.arg(1)!=0,err_badvalue);
        auto t=make<Texture>(c);t->colors=root.texture_colors;t->shades=root.texture_shades;
        const auto r=init_texture_file(c,t,read_text(c,c.arg(1),260));
        if(r!=ok){release(c,t);return r;}
        return hand_out(c,out,t);
    }
    if(m=="LoadTextureFromResource"){
        const bool v1=c.version<=1;
        const auto out=out_arg(v1?2U:4U);
        auto bytes=v1?c.h.resource(0,c.arg(1),0):c.h.resource(c.arg(1),c.arg(2),c.arg(3)?c.arg(3):2U);
        if(bytes)bytes=bitmap_file(std::move(*bytes));
        auto t=make<Texture>(c);t->colors=root.texture_colors;t->shades=root.texture_shades;
        const auto r=init_texture_bytes(*t,bytes);
        if(r!=ok){release(c,t);return r;}
        return hand_out(c,out,t);
    }
    if(m=="CreateLight"){
        const auto out=out_arg(3);need(c.u(1)<=4,err_badvalue);
        auto l=make<Light>(c);l->type=c.u(1);l->color=color_from(c.u(2));
        return hand_out(c,out,l);
    }
    if(m=="CreateLightRGB"){
        const auto out=out_arg(5);need(c.u(1)<=4,err_badvalue);
        auto l=make<Light>(c);l->type=c.u(1);l->color=Color{c.f(2),c.f(3),c.f(4),1};
        return hand_out(c,out,l);
    }
    if(m=="CreateMaterial"){const auto out=out_arg(2);auto mat=make<Material>(c);mat->power=c.f(1);return hand_out(c,out,mat);}
    if(m=="CreateDevice"){
        const auto out=out_arg(3);
        auto d=make<Device>(c);
        try{size_device(*d,c.u(1),c.u(2));}catch(const Failure&){release(c,d);throw;}
        return hand_out(c,out,d);
    }
    if(m=="CreateShadow"){
        const auto out=out_arg(9);
        const auto visual=ref_of(c,c.arg(1));need(visual.object!=nullptr && visual_kind(visual.object->kind),err_badobject);
        const auto light=object_as<Light>(c,c.arg(2),{Kind::Light});need(light!=nullptr,err_badobject);
        auto s=make<Shadow>(c);
        s->visual={visual.object,0};s->light=light;s->point=vec(c.f(3),c.f(4),c.f(5));s->normal=vec(c.f(6),c.f(7),c.f(8));
        sync(c,*s);
        return hand_out(c,out,s);
    }
    if(m=="CreateViewport"){
        const auto out=out_arg(7);
        auto v=make<Viewport>(c);
        try{(void)init_viewport(c,v,c.arg(1),c.arg(2),c.u(3),c.u(4),c.u(5),c.u(6));}catch(const Failure&){release(c,v);throw;}
        return hand_out(c,out,v);
    }
    if(m=="CreateWrap"){
        const auto out=out_arg(16);need(c.u(1)<=5,err_badvalue);
        std::shared_ptr<Frame> frame;
        if(c.arg(2)){frame=frame_at(c,c.arg(2));need(frame!=nullptr,err_badobject);}
        auto w=make<Wrap>(c);
        w->type=c.u(1);w->frame=frame;
        w->origin=vec(c.f(3),c.f(4),c.f(5));w->direction=vec(c.f(6),c.f(7),c.f(8));w->up=vec(c.f(9),c.f(10),c.f(11));
        w->ou=c.f(12);w->ov=c.f(13);w->su=c.f(14);w->sv=c.f(15);
        return hand_out(c,out,w);
    }
    if(m=="CreateUserVisual"){
        const auto out=out_arg(3);need(c.arg(1)!=0,err_badvalue);
        auto u=make<UserVisual>(c);u->callback=c.arg(1);u->context=c.arg(2);
        return hand_out(c,out,u);
    }
    if(m=="CreateClippedVisual"){
        const auto out=out_arg(2);
        const auto visual=ref_of(c,c.arg(1));need(visual.object!=nullptr && visual_kind(visual.object->kind),err_badobject);
        auto v=make<ClippedVisual>(c);v->visual={visual.object,0};sync(c,*v);
        return hand_out(c,out,v);
    }
    if(m=="SetSearchPath"){root.search_path=read_text(c,c.arg(1),4096);return ok;}
    if(m=="AddSearchPath"){
        const auto path=read_text(c,c.arg(1),4096);
        if(!path.empty()){if(!root.search_path.empty())root.search_path+=';';root.search_path+=path;}
        return ok;
    }
    if(m=="GetSearchPath"){
        need(c.arg(1)!=0,err_badvalue);
        const auto required=static_cast<std::uint32_t>(root.search_path.size()+1);
        if(c.arg(2)){
            need(c.get32(c.arg(1))>=required,err_badvalue);
            std::vector<std::uint8_t> bytes(root.search_path.begin(),root.search_path.end());bytes.push_back(0);
            c.memory.write(GuestAddress{c.arg(2)},bytes);
        }
        c.put32(c.arg(1),required);
        return ok;
    }
    if(m=="SetDefaultTextureColors"){root.texture_colors=c.u(1);return ok;}
    if(m=="SetDefaultTextureShades"){root.texture_shades=c.u(1);return ok;}
    if(m=="GetDevices"){
        const auto out=out_arg(1);
        std::vector<Ref> items;
        for(const auto& o:alive(root,Kind::Device))if(static_cast<const Device&>(*o).initialized)items.push_back({o,create_slot(c,*o)});
        c.put(out,make_array(c,Kind::DeviceArray,std::move(items),c.self));
        return ok;
    }
    if(m=="GetNamedObject"){
        const auto out=out_arg(2);
        need(c.arg(1)!=0,err_badvalue);
        const auto name=read_text(c,c.arg(1),4096);
        for(const auto& w:root.created){
            const auto o=w.lock();
            if(!o || !o->block || array_kind(o->kind) || o->name!=name)continue;
            return give(c,out,o,0);
        }
        return err_notfound;
    }
    if(m=="RegisterClient"){
        need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);
        const auto guid=c.guid(c.arg(1));
        auto [it,inserted]=root.clients.try_emplace(guid,root.next_client);
        if(inserted)++root.next_client;
        c.put32(c.arg(2),it->second);
        return ok;
    }
    if(m=="UnregisterClient"){
        need(c.arg(1)!=0,err_badvalue);
        return root.clients.erase(c.guid(c.arg(1)))?ok:err_clientnotregistered;
    }
    if(m=="SetOptions"){need(c.u(1)==1 || c.u(1)==2,err_badvalue);root.options=c.u(1);return ok;}
    if(m=="GetOptions"){need(c.arg(1)!=0,err_badvalue);c.put32(c.arg(1),root.options);return ok;}
    return std::nullopt;
}
Task rm_async(Ctx& c){
    const auto root=self_root(c);
    const auto m=c.method;
    if(m=="Tick")co_return co_await tick(c,root,c.f(1));
    if(m=="Load")co_return co_await load_objects(c);
    if(m=="EnumerateObjects"){
        if(!c.arg(1))co_return std::uint64_t{err_badvalue};
        // 回呼：void (CDECL*)(IDirect3DRMObject*, void*)；每個物件先 AddRef，由回呼放開。
        std::vector<std::shared_ptr<Object>> objects;
        for(const auto& w:root->created)if(auto o=w.lock();o && o->block && !array_kind(o->kind))objects.push_back(o);
        for(const auto& o:objects){
            if(!o->block)continue;
            add_ref(*o);
            (void)co_await invoke({c.arg(1),{pointer_of(c,*o,0U),c.arg(2)},0});
        }
        co_return std::uint64_t{ok};
    }
    if(m=="CreateTextureFromSurface"){
        if(!c.arg(2))co_return std::uint64_t{err_badvalue};
        c.put(c.arg(2),0);
        if(!c.arg(1))co_return std::uint64_t{err_badvalue};
        auto t=make<Texture>(c);t->colors=root->texture_colors;t->shades=root->texture_shades;
        Image image;
        const auto hr=co_await read_surface(c,c.arg(1),image,nullptr);
        if(failed(hr)){release(c,t);co_return hr;}
        t->image=std::move(image);t->surface=c.arg(1);t->initialized=true;
        (void)co_await com_add_ref(c,t->surface);
        co_return std::uint64_t{hand_out(c,c.arg(2),t)};
    }
    // 建立裝置：失敗時放開新物件。
    const bool clipper=m=="CreateDeviceFromClipper",surface=m=="CreateDeviceFromSurface",d3d=m=="CreateDeviceFromD3D";
    if(clipper || surface || d3d){
        const unsigned out_index=clipper?5U:surface?(c.version>=3?5U:4U):3U;
        if(!c.arg(out_index))co_return std::uint64_t{err_badvalue};
        c.put(c.arg(out_index),0);
        auto d=make<Device>(c);
        std::uint64_t hr=ok;
        // 配置失敗等例外也要放開新裝置（catch 內不 co_await）。
        try{
            if(clipper)hr=co_await init_from_clipper(c,d,c.arg(1),c.u(3),c.u(4));
            else if(surface)hr=co_await init_from_surface(c,d,c.arg(2),c.arg(3));
            else hr=co_await init_from_d3d(c,d,c.arg(1),c.arg(2),c.version>=2?2U:1U);
        }catch(const Failure& f){hr=f.code;}catch(...){release(c,d);throw;}
        if(hr!=ok){release(c,d);co_return hr;}
        co_return std::uint64_t{hand_out(c,c.arg(out_index),d)};
    }
    co_return std::uint64_t{e_notimpl};
}

// ---- 分派 ----
bool is_async(const Ctx& c){
    const auto m=c.method;
    switch(c.self->kind){
    case Kind::Frame:return m=="Move" || m=="Load" || m=="SetSceneBackgroundDepth" || m=="GetSceneBackgroundDepth";
    case Kind::MeshBuilder:case Kind::ProgressiveMesh:case Kind::AnimationSet:return m=="Load";
    case Kind::Texture:return m=="InitFromSurface" || m=="GetSurface" || (m=="Changed" && static_cast<const Texture&>(*c.self).surface);
    case Kind::Device:return m=="InitFromClipper" || m=="InitFromSurface" || m=="InitFromD3D" || m=="InitFromD3D2" || m=="Update" ||
                             m=="GetDirect3DDevice" || m=="GetDirect3DDevice2";
    case Kind::Viewport:return m=="Clear" || m=="Render";
    case Kind::Rm:return m=="CreateDeviceFromClipper" || m=="CreateDeviceFromSurface" || m=="CreateDeviceFromD3D" ||
                         m=="CreateTextureFromSurface" || m=="Load" || m=="EnumerateObjects" || m=="Tick";
    default:return false;
    }
}
Task frame_async(Ctx& c){
    const auto f=std::static_pointer_cast<Frame>(c.self);
    const auto m=c.method;
    if(m=="Move")co_return co_await move_frame(c,f,c.f(1),0);
    if(m=="Load")co_return co_await load_frame(c,f);
    if(m=="SetSceneBackgroundDepth"){
        const auto old=f->background_depth_surface;
        if(c.arg(1))(void)co_await com_add_ref(c,c.arg(1));
        f->background_depth_surface=c.arg(1);
        (void)co_await com_release(c,old);
        co_return std::uint64_t{ok};
    }
    if(m=="GetSceneBackgroundDepth"){
        if(!c.arg(1))co_return std::uint64_t{err_badvalue};
        const auto surface=f->background_depth_surface;
        if(surface)(void)co_await com_add_ref(c,surface);
        c.put(c.arg(1),surface);
        co_return std::uint64_t{ok};
    }
    co_return std::uint64_t{e_notimpl};
}
Task async_method(Ctx& c){
    switch(c.self->kind){
    case Kind::Frame:co_return co_await frame_async(c);
    case Kind::MeshBuilder:co_return co_await load_builder(c,std::static_pointer_cast<MeshBuilder>(c.self));
    case Kind::ProgressiveMesh:co_return co_await load_progressive(c,std::static_pointer_cast<ProgressiveMesh>(c.self));
    case Kind::AnimationSet:co_return co_await load_animation_set(c,std::static_pointer_cast<AnimationSet>(c.self));
    case Kind::Texture:co_return co_await texture_async(c);
    case Kind::Device:co_return co_await device_async(c);
    case Kind::Viewport:co_return co_await viewport_async(c);
    case Kind::Rm:co_return co_await rm_async(c);
    default:co_return std::uint64_t{e_notimpl};
    }
}
std::optional<std::uint64_t> sync_method(Ctx& c){
    using Handler=std::optional<std::uint64_t>(*)(Ctx&);
    static constexpr Handler handlers[]{
        frame_method,face_method,mesh_method,builder_method,progressive_method,light_method,material_method,texture_method,wrap_method,
        animation_method,animation_set_method,user_visual_method,shadow_method,clipped_method,interpolator_method,device_method,
        viewport_method,rm_method,
    };
    for(const auto handler:handlers)if(auto r=handler(c))return r;
    return std::nullopt;
}
Task dispatch_inner(Ctx& c){
    const auto found=lookup(c,c.arg(0));
    if(!found)co_return std::uint64_t{err_badobject};
    c.self=found->first;c.slot=found->second;
    if(auto r=common_method(c))co_return *r;
    if(c.recording)co_return std::uint64_t{record_method(c)};
    if(auto r=array_method(c))co_return *r;
    if(is_async(c))co_return co_await async_method(c);
    if(auto r=sync_method(c))co_return *r;
    co_return std::uint64_t{e_notimpl};
}
Task dispatch(Ctx& c,char ret){
    std::uint64_t result=0;
    bool failure=false;
    try{
        result=co_await dispatch_inner(c);
    }catch(const Failure& f){
        result=f.code;failure=true;
    }
    // 非 HRESULT 的回傳（DWORD、BOOL、D3DVALUE）在失敗時傳回 0；D3DVALUE 一律推入浮點結果。
    if(ret!='h' && failure)result=0;
    if(ret=='f'){if(!c.float_return)c.float_return=0.0f;result=0;}
    co_return result;
}
Task create_root(Ctx& c){
    const auto out=c.arg(0);
    if(!out)co_return std::uint64_t{err_badvalue};
    auto root=std::make_shared<Root>();
    register_object(c,root,nullptr);
    c.put(out,pointer_of(c,*root,0U));
    co_return std::uint64_t{ok};
}
}
}
