// d3drm 幾何物件：IDirect3DRMMesh、IDirect3DRMMeshBuilder／2／3、IDirect3DRMFace／2、IDirect3DRMProgressiveMesh 的同步方法。
// 網格建立器維持 uvs、vertex_colors 與 vertices 等長；面物件加入建立器後改以（擁有者、索引）指向建立器的面。
namespace d3drm {
namespace {
std::shared_ptr<MeshBuilder> clone_builder(Ctx& c,const MeshBuilder& source,const std::shared_ptr<Object>& root,unsigned depth); // d3drm_root.inc
constexpr std::uint32_t max_elements=1U<<24;

void keep_parallel(MeshBuilder& b){
    b.uvs.resize(b.vertices.size(),{0,0});
    b.vertex_colors.resize(b.vertices.size(),0xffffffffU);
}
// 面資料：已加入建立器者取建立器內的面，否則取面物件自己保存的資料。
Face& face_data(FaceObject& f){
    if(const auto owner=f.owner.lock();owner && f.index<owner->faces.size())return owner->faces[f.index];
    return f.face;
}
std::shared_ptr<MeshBuilder> face_owner(const FaceObject& f){return f.owner.lock();}
Vec face_vertex(const FaceObject& f,std::uint32_t index){
    if(const auto owner=face_owner(f))return index<owner->vertices.size()?owner->vertices[index]:Vec{};
    return index<f.vertices.size()?f.vertices[index]:Vec{};
}
Vec face_normal_at(const FaceObject& f,const Face& face,std::size_t k){
    if(k>=face.normals.size())return Vec{};
    const auto n=face.normals[k];
    if(const auto owner=face_owner(f))return n<owner->normals.size()?owner->normals[n]:Vec{};
    return n<f.normals.size()?f.normals[n]:Vec{};
}
// 建立器的面重新排列後，更新面物件的索引；被刪除的面物件改為獨立保存資料。
void reindex_faces(MeshBuilder& b,const std::shared_ptr<MeshBuilder>& self){
    for(std::size_t i=0;i<b.faces.size();++i)
        if(const auto o=b.faces[i].object.lock()){auto& fo=static_cast<FaceObject&>(*o);fo.owner=self;fo.index=i;}
}
void detach_face(Ctx& c,const MeshBuilder& b,FaceObject& fo,const Face& face){
    fo.face=face;fo.face.object.reset();fo.vertices.clear();fo.normals.clear();fo.uvs.clear();
    for(std::size_t k=0;k<face.vertices.size();++k){
        const auto v=face.vertices[k];
        fo.face.vertices[k]=static_cast<std::uint32_t>(fo.vertices.size());
        fo.vertices.push_back(v<b.vertices.size()?b.vertices[v]:Vec{});
        fo.uvs.push_back(v<b.uvs.size()?b.uvs[v]:std::array<float,2>{0,0});
    }
    for(std::size_t k=0;k<face.normals.size();++k){
        const auto n=face.normals[k];
        fo.face.normals[k]=static_cast<std::uint32_t>(fo.normals.size());
        fo.normals.push_back(n<b.normals.size()?b.normals[n]:Vec{});
    }
    fo.owner.reset();fo.index=0;
    sync(c,fo);
}
// 依條件刪除面（被刪除面的面物件轉為獨立）。
template<class Pred> void erase_faces(Ctx& c,const std::shared_ptr<MeshBuilder>& self,Pred&& doomed){
    auto& b=*self;
    std::vector<Face> kept;
    for(auto& face:b.faces){
        if(!doomed(face)){kept.push_back(std::move(face));continue;}
        if(const auto o=face.object.lock())detach_face(c,b,static_cast<FaceObject&>(*o),face);
    }
    b.faces=std::move(kept);
    reindex_faces(b,self);
}
// 讀取以 0 結束的面資料（計數後接索引；pairs 時為頂點／法線索引對）。
std::vector<std::uint32_t> read_face_data(const Ctx& c,std::uint64_t p,bool pairs){
    std::vector<std::uint32_t> out;
    if(!p)return out;
    for(std::uint64_t at=p;;){
        const auto count=c.get32(at);at+=4;out.push_back(count);
        if(!count)break;
        need(count<=65536,err_badvalue);
        const auto n=static_cast<std::size_t>(count)*(pairs?2U:1U);
        need(out.size()+n<max_elements,err_badvalue);
        for(std::size_t i=0;i<n;++i){out.push_back(c.get32(at));at+=4;}
    }
    return out;
}
std::vector<std::uint32_t> face_data_of(const MeshBuilder& b,bool pairs){
    std::vector<std::uint32_t> out;
    for(const auto& f:b.faces){
        out.push_back(static_cast<std::uint32_t>(f.vertices.size()));
        for(std::size_t k=0;k<f.vertices.size();++k){
            out.push_back(f.vertices[k]);
            if(pairs)out.push_back(k<f.normals.size()?f.normals[k]:0U);
        }
    }
    out.push_back(0);
    return out;
}
// 計數＋緩衝區的輸出慣例：緩衝區為 NULL 時只回報數量；容量不足時回報數量並傳回 D3DRMERR_BADVALUE。
template<class Write> std::uint32_t write_counted(const Ctx& c,std::uint64_t count_ptr,std::uint64_t buffer,std::size_t have,Write&& write){
    if(!count_ptr)return ok;
    const auto room=c.get32(count_ptr);
    c.put32(count_ptr,static_cast<std::uint32_t>(have));
    if(!buffer)return ok;
    need(room>=have,err_badvalue);
    write();
    return ok;
}
std::uint32_t get_vertices(const Ctx& c,const MeshBuilder& b,unsigned first_arg){
    const bool pairs=!b.normals.empty();
    const auto faces=face_data_of(b,pairs);
    const auto r1=write_counted(c,c.arg(first_arg),c.arg(first_arg+1),b.vertices.size(),[&]{for(std::size_t i=0;i<b.vertices.size();++i)c.putv(c.arg(first_arg+1)+i*12,b.vertices[i]);});
    const auto r2=write_counted(c,c.arg(first_arg+2),c.arg(first_arg+3),b.normals.size(),[&]{for(std::size_t i=0;i<b.normals.size();++i)c.putv(c.arg(first_arg+3)+i*12,b.normals[i]);});
    const auto r3=write_counted(c,c.arg(first_arg+4),c.arg(first_arg+5),faces.size(),[&]{for(std::size_t i=0;i<faces.size();++i)c.put32(c.arg(first_arg+5)+i*4,faces[i]);});
    return r1?r1:r2?r2:r3;
}
std::shared_ptr<FaceObject> face_object(Ctx& c,const std::shared_ptr<MeshBuilder>& b,std::size_t index,const std::shared_ptr<Object>& root){
    auto& face=b->faces[index];
    if(const auto o=face.object.lock())return std::static_pointer_cast<FaceObject>(o);
    auto fo=std::make_shared<FaceObject>();fo->owner=b;fo->index=index;
    register_object(c,fo,root);fo->refs=0; // 只由陣列或呼叫端持有
    face.object=fo;sync(c,*fo);
    return fo;
}
std::uint64_t face_array(Ctx& c,const std::shared_ptr<MeshBuilder>& b,const std::vector<std::size_t>& indices,const std::shared_ptr<Object>& root,unsigned slot){
    std::vector<Ref> items;
    for(const auto i:indices)items.push_back({face_object(c,b,i,root),slot});
    return make_array(c,Kind::FaceArray,std::move(items),root);
}
std::shared_ptr<MeshBuilder> new_builder(Ctx& c,const std::shared_ptr<Object>& root){
    auto b=std::make_shared<MeshBuilder>();register_object(c,b,root);return b;
}
std::shared_ptr<Texture> texture_arg(const Ctx& c,std::uint64_t p){
    if(!p)return nullptr;
    auto t=object_as<Texture>(c,p,{Kind::Texture});need(t!=nullptr,err_badobject);return t;
}
std::shared_ptr<Material> material_arg(const Ctx& c,std::uint64_t p){
    if(!p)return nullptr;
    auto m=object_as<Material>(c,p,{Kind::Material});need(m!=nullptr,err_badobject);return m;
}

// ---- IDirect3DRMFace／Face2 ----
std::optional<std::uint64_t> face_method(Ctx& c){
    if(c.self->kind!=Kind::Face)return std::nullopt;
    auto& fo=static_cast<FaceObject&>(*c.self);
    auto& face=face_data(fo);
    const auto owner=face_owner(fo);
    const auto m=c.method;
    if(m=="AddVertex"){
        if(owner){
            owner->vertices.push_back(vec(c.f(1),c.f(2),c.f(3)));keep_parallel(*owner);
            face.vertices.push_back(static_cast<std::uint32_t>(owner->vertices.size()-1));owner->touch();
        }else{fo.vertices.push_back(vec(c.f(1),c.f(2),c.f(3)));fo.uvs.push_back({0,0});face.vertices.push_back(static_cast<std::uint32_t>(fo.vertices.size()-1));}
        fo.touch();return ok;
    }
    if(m=="AddVertexAndNormalIndexed"){
        need(owner!=nullptr,err_badvalue);
        need(c.u(1)<owner->vertices.size() && c.u(2)<owner->normals.size(),err_badvalue);
        if(face.normals.size()<face.vertices.size())face.normals.resize(face.vertices.size(),c.u(2));
        face.vertices.push_back(c.u(1));face.normals.push_back(c.u(2));owner->touch();fo.touch();return ok;
    }
    if(m=="SetColor"){face.color=color_from(c.u(1));fo.touch();return ok;}
    if(m=="SetColorRGB"){face.color=Color{c.f(1),c.f(2),c.f(3),1};fo.touch();return ok;}
    if(m=="GetColor")return color_to(face.color);
    if(m=="SetTexture"){face.texture=texture_arg(c,c.arg(1));if(owner)sync(c,*owner);else sync(c,fo);return ok;}
    if(m=="GetTexture"){need(c.arg(1)!=0,err_badvalue);if(!face.texture){c.put(c.arg(1),0);return ok;}return give(c,c.arg(1),face.texture,c.version>=2?2U:0U);}
    if(m=="SetMaterial"){face.material=material_arg(c,c.arg(1));if(owner)sync(c,*owner);else sync(c,fo);return ok;}
    if(m=="GetMaterial"){need(c.arg(1)!=0,err_badvalue);if(!face.material){c.put(c.arg(1),0);return ok;}return give(c,c.arg(1),face.material,c.version>=2?1U:0U);}
    if(m=="SetTextureTopology"){face.texture_topology_u=c.u(1)!=0;face.texture_topology_v=c.u(2)!=0;return ok;}
    if(m=="GetTextureTopology"){need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);c.put32(c.arg(1),face.texture_topology_u);c.put32(c.arg(2),face.texture_topology_v);return ok;}
    if(m=="SetTextureCoordinates" || m=="GetTextureCoordinates"){
        need(c.u(1)<face.vertices.size(),err_badvalue);
        const auto v=face.vertices[c.u(1)];
        auto& uvs=owner?owner->uvs:fo.uvs;
        need(v<uvs.size(),err_badvalue);
        if(m=="SetTextureCoordinates"){uvs[v]={c.f(2),c.f(3)};if(owner)owner->touch();return ok;}
        need(c.arg(2)!=0 && c.arg(3)!=0,err_badvalue);
        c.putf(c.arg(2),uvs[v][0]);c.putf(c.arg(3),uvs[v][1]);return ok;
    }
    if(m=="GetVertex"){
        need(c.u(1)<face.vertices.size(),err_badvalue);
        if(c.arg(2))c.putv(c.arg(2),face_vertex(fo,face.vertices[c.u(1)]));
        if(c.arg(3))c.putv(c.arg(3),face_normal_at(fo,face,c.u(1)));
        return ok;
    }
    if(m=="GetVertices"){
        need(c.arg(1)!=0,err_badvalue);
        const auto n=face.vertices.size();
        const auto room=c.get32(c.arg(1));c.put32(c.arg(1),static_cast<std::uint32_t>(n));
        if(!c.arg(2) && !c.arg(3))return ok;
        need(room>=n,err_badvalue);
        for(std::size_t k=0;k<n;++k){
            if(c.arg(2))c.putv(c.arg(2)+k*12,face_vertex(fo,face.vertices[k]));
            if(c.arg(3))c.putv(c.arg(3)+k*12,face_normal_at(fo,face,k));
        }
        return ok;
    }
    if(m=="GetNormal"){
        need(c.arg(1)!=0,err_badvalue);
        Vec n{};
        if(face.vertices.size()>=3){
            const auto a=face_vertex(fo,face.vertices[0]),b=face_vertex(fo,face.vertices[1]),d=face_vertex(fo,face.vertices[2]);
            n=rm_cross(rm_sub(b,a),rm_sub(d,a));
            if(rm_length(n)>0)n=rm_unit(n);
        }
        c.putv(c.arg(1),n);return ok;
    }
    if(m=="GetVertexCount")return face.vertices.size();
    if(m=="GetVertexIndex" || m=="GetTextureCoordinateIndex"){
        if(c.u(1)>=face.vertices.size())return 0xffffffffU;
        return face.vertices[c.u(1)];
    }
    return std::nullopt;
}

// ---- IDirect3DRMMesh ----
Group* group_at(Mesh& mesh,std::uint64_t id){
    const auto index=static_cast<std::int32_t>(static_cast<std::uint32_t>(id));
    if(index<0 || static_cast<std::size_t>(index)>=mesh.groups.size())return nullptr;
    return &mesh.groups[static_cast<std::size_t>(index)];
}
std::optional<std::uint64_t> mesh_method(Ctx& c){
    if(c.self->kind!=Kind::Mesh)return std::nullopt;
    auto& mesh=static_cast<Mesh&>(*c.self);
    const auto m=c.method;
    if(m=="Scale" || m=="Translate"){
        for(auto& g:mesh.groups)for(unsigned i=0;i<g.vertex_count;++i){
            float* v=&g.vertices[static_cast<std::size_t>(i)*9];
            if(m=="Scale"){v[0]*=c.f(1);v[1]*=c.f(2);v[2]*=c.f(3);}else{v[0]+=c.f(1);v[1]+=c.f(2);v[2]+=c.f(3);}
        }
        mesh.touch();return ok;
    }
    if(m=="GetBox"){need(c.arg(1)!=0,err_badvalue);const auto b=bounds(mesh);put_box(c,c.arg(1),b);return ok;}
    if(m=="AddGroup"){
        const auto vcount=c.u(1),fcount=c.u(2),per=c.u(3);
        need(c.arg(4)!=0 && c.arg(5)!=0,err_badvalue);
        need(vcount>0 && fcount>0 && vcount<max_elements && fcount<max_elements,err_badvalue);
        need(per==0 || per>=3,err_badvalue);
        Group g;g.vertex_count=vcount;g.face_count=fcount;g.vertex_per_face=per;
        g.vertices.assign(static_cast<std::size_t>(vcount)*9,0.0f);
        for(unsigned i=0;i<vcount;++i)g.vertices[static_cast<std::size_t>(i)*9+8]=std::bit_cast<float>(0xffffffffU);
        std::uint64_t at=c.arg(4);
        for(unsigned f=0;f<fcount;++f){
            std::uint32_t size=per;
            if(!per){size=c.get32(at);at+=4;need(size>=3 && size<=65536,err_badvalue);}
            g.face_sizes.push_back(size);
            for(std::uint32_t k=0;k<size;++k){const auto index=c.get32(at);at+=4;need(index<vcount,err_badvalue);g.indices.push_back(index);}
            need(g.indices.size()<max_elements,err_badvalue);
        }
        c.put32(c.arg(5),static_cast<std::uint32_t>(mesh.groups.size()));
        mesh.groups.push_back(std::move(g));mesh.touch();return ok;
    }
    if(m=="GetGroupCount")return mesh.groups.size();
    auto* g=group_at(mesh,c.arg(1));
    if(m=="SetVertices" || m=="GetVertices"){
        need(g!=nullptr && c.arg(4)!=0,err_badvalue);
        const std::uint64_t index=c.u(2),count=c.u(3);
        need(index+count<=g->vertex_count,err_badvalue);
        for(std::uint64_t i=0;i<count;++i){
            float* v=&g->vertices[static_cast<std::size_t>(index+i)*9];
            const auto p=c.arg(4)+i*36;
            for(unsigned k=0;k<9;++k){
                if(m=="SetVertices")v[k]=std::bit_cast<float>(c.get32(p+k*4));
                else c.put32(p+k*4,std::bit_cast<std::uint32_t>(v[k]));
            }
        }
        if(m=="SetVertices")mesh.touch();
        return ok;
    }
    if(m=="SetGroupColor"){need(g!=nullptr,err_badvalue);g->color=color_from(c.u(2));mesh.touch();return ok;}
    if(m=="SetGroupColorRGB"){need(g!=nullptr,err_badvalue);g->color=Color{c.f(2),c.f(3),c.f(4),1};mesh.touch();return ok;}
    if(m=="SetGroupMapping"){need(g!=nullptr,err_badvalue);g->mapping=c.u(2);return ok;}
    if(m=="SetGroupQuality"){need(g!=nullptr,err_badvalue);g->quality=c.u(2);return ok;}
    if(m=="SetGroupMaterial"){need(g!=nullptr,err_badvalue);g->material=material_arg(c,c.arg(2));sync(c,mesh);return ok;}
    if(m=="SetGroupTexture"){need(g!=nullptr,err_badvalue);g->texture=texture_arg(c,c.arg(2));sync(c,mesh);return ok;}
    if(m=="GetGroup"){
        need(g!=nullptr,err_badvalue);
        if(c.arg(2))c.put32(c.arg(2),g->vertex_count);
        if(c.arg(3))c.put32(c.arg(3),g->face_count);
        if(c.arg(4))c.put32(c.arg(4),g->vertex_per_face);
        std::vector<std::uint32_t> data;std::size_t at=0;
        for(unsigned f=0;f<g->face_count;++f){
            const auto size=g->vertex_per_face?g->vertex_per_face:g->face_sizes[f];
            if(!g->vertex_per_face)data.push_back(size);
            for(unsigned k=0;k<size && at<g->indices.size();++k)data.push_back(g->indices[at++]);
        }
        return write_counted(c,c.arg(5),c.arg(6),data.size(),[&]{for(std::size_t i=0;i<data.size();++i)c.put32(c.arg(6)+i*4,data[i]);});
    }
    if(m=="GetGroupColor")return g?color_to(g->color):0U;
    if(m=="GetGroupMapping")return g?g->mapping:0U;
    if(m=="GetGroupQuality")return g?g->quality:0U;
    if(m=="GetGroupMaterial"){need(g!=nullptr && c.arg(2)!=0,err_badvalue);if(!g->material){c.put(c.arg(2),0);return ok;}return give(c,c.arg(2),g->material,0);}
    if(m=="GetGroupTexture"){need(g!=nullptr && c.arg(2)!=0,err_badvalue);if(!g->texture){c.put(c.arg(2),0);return ok;}return give(c,c.arg(2),g->texture,0);}
    return std::nullopt;
}

// ---- IDirect3DRMMeshBuilder／2／3 ----
std::shared_ptr<MeshBuilder> top_builder(const std::shared_ptr<MeshBuilder>& b){
    auto cur=b;
    for(unsigned guard=0;guard<256;++guard){
        const auto parent=cur->parent.lock();
        if(!parent || parent->kind!=Kind::MeshBuilder)break;
        cur=std::static_pointer_cast<MeshBuilder>(parent);
    }
    return cur;
}
std::optional<std::uint64_t> builder_method(Ctx& c){
    if(c.self->kind!=Kind::MeshBuilder)return std::nullopt;
    const auto self=std::static_pointer_cast<MeshBuilder>(c.self);
    auto& b=*self;
    keep_parallel(b);
    const auto m=c.method;
    const auto root=root_of(c,b);
    const unsigned face_slot=c.version>=3?1U:0U;
    if(m=="Scale" || m=="Translate"){
        for(auto& v:b.vertices){
            if(m=="Scale")v=vec(v.x*c.f(1),v.y*c.f(2),v.z*c.f(3));
            else v=vec(v.x+c.f(1),v.y+c.f(2),v.z+c.f(3));
        }
        if(m=="Scale" && !(c.f(1)==c.f(2) && c.f(2)==c.f(3)))
            for(auto& n:b.normals)if(rm_length(n)>0){n=vec(n.x/(c.f(1)!=0?c.f(1):1),n.y/(c.f(2)!=0?c.f(2):1),n.z/(c.f(3)!=0?c.f(3):1));n=rm_unit(n);}
        b.touch();return ok;
    }
    if(m=="GetBox"){need(c.arg(1)!=0,err_badvalue);const auto box=bounds(b);if(box.empty)return err_boxnotset;put_box(c,c.arg(1),box);return ok;}
    if(m=="SetColorSource"){need(c.u(1)<=1,err_badvalue);b.color_source=c.u(1);b.touch();return ok;}
    if(m=="GetColorSource")return b.color_source;
    if(m=="GenerateNormals"){
        if(c.version>=3)generate_normals(b,c.f(1),c.u(2));else generate_normals(b,0,0);
        b.touch();return ok;
    }
    if(m=="GenerateNormals2"){generate_normals(b,c.f(1),c.u(2));b.touch();return ok;}
    if(m=="AddMesh"){
        const auto mesh=object_as<Mesh>(c,c.arg(1),{Kind::Mesh});need(mesh!=nullptr,err_badobject);
        append_mesh(b,*mesh,nullptr);keep_parallel(b);sync(c,b);return ok;
    }
    if(m=="AddMeshBuilder"){
        const auto other=object_as<MeshBuilder>(c,c.arg(1),{Kind::MeshBuilder});need(other!=nullptr,err_badobject);
        need(other!=self,err_badvalue);
        const std::uint32_t flags=c.version>=3?c.u(2):0U;
        if(flags&2U){ // FLATTENSUBMESHES
            std::vector<std::shared_ptr<MeshBuilder>> stack{other};
            for(std::size_t i=0;i<stack.size() && i<4096;++i){
                append(b,*stack[i],nullptr,false);
                for(const auto& s:stack[i]->submeshes)if(s.object && s.object->kind==Kind::MeshBuilder)stack.push_back(std::static_pointer_cast<MeshBuilder>(s.object));
            }
        }else{
            append(b,*other,nullptr,false);
            // 未指定 NOSUBMESHES（4）時連同子網格一起加入：各自複製一份，父網格改為本建立器。
            if(!(flags&4U)){
                const auto subs=other->submeshes;
                for(const auto& s:subs){
                    if(!s.object || s.object->kind!=Kind::MeshBuilder || b.submeshes.size()>=4096)continue;
                    auto copy=clone_builder(c,static_cast<const MeshBuilder&>(*s.object),root,0);
                    copy->parent=self;b.submeshes.push_back({copy,s.slot});sync(c,b);release(c,copy);
                }
            }
        }
        if(!(flags&1U) && !b.app_data)b.app_data=other->app_data;
        keep_parallel(b);sync(c,b);return ok;
    }
    if(m=="AddFrame"){
        const auto frame=need_frame(c,c.arg(1));
        flatten(frame,b);keep_parallel(b);sync(c,b);return ok;
    }
    if(m=="AddFace"){
        const auto fo=object_as<FaceObject>(c,c.arg(1),{Kind::Face});need(fo!=nullptr,err_badobject);
        if(face_owner(*fo))return err_faceused;
        auto face=fo->face;
        const auto vb=static_cast<std::uint32_t>(b.vertices.size()),nb=static_cast<std::uint32_t>(b.normals.size());
        for(std::size_t i=0;i<fo->vertices.size();++i){b.vertices.push_back(fo->vertices[i]);b.uvs.push_back(i<fo->uvs.size()?fo->uvs[i]:std::array<float,2>{0,0});b.vertex_colors.push_back(0xffffffffU);}
        for(const auto& n:fo->normals)b.normals.push_back(n);
        for(auto& v:face.vertices)v+=vb;
        for(auto& n:face.normals)n+=nb;
        face.object=fo;
        fo->owner=self;fo->index=b.faces.size();
        b.faces.push_back(std::move(face));
        fo->face=Face{};fo->vertices.clear();fo->normals.clear();fo->uvs.clear();
        sync(c,b);sync(c,*fo);b.touch();return ok; // 先加入新持有者再放開舊的
    }
    if(m=="AddFaces"){
        const auto vcount=c.u(1),ncount=c.u(3);
        need(vcount<max_elements && ncount<max_elements,err_badvalue);
        need((vcount==0 || c.arg(2)!=0) && (ncount==0 || c.arg(4)!=0),err_badvalue);
        const auto vb=b.vertices.size(),nb=b.normals.size();
        const auto data=read_face_data(c,c.arg(5),ncount!=0);
        auto backup=b;
        for(std::uint32_t i=0;i<vcount;++i)b.vertices.push_back(c.getv(c.arg(2)+static_cast<std::uint64_t>(i)*12));
        for(std::uint32_t i=0;i<ncount;++i)b.normals.push_back(c.getv(c.arg(4)+static_cast<std::uint64_t>(i)*12));
        keep_parallel(b);
        std::vector<std::size_t> created;
        if(!add_faces(b,data,vb,nb,ncount!=0,&created)){
            b.vertices=std::move(backup.vertices);b.normals=std::move(backup.normals);b.faces=std::move(backup.faces);keep_parallel(b);
            return err_badvalue;
        }
        if(c.arg(6))c.put(c.arg(6),face_array(c,self,created,root,face_slot));
        return ok;
    }
    if(m=="AddFacesIndexed"){
        need(c.arg(2)!=0,err_badvalue);
        const bool pairs=(c.u(1)&1U)==0;
        need(!pairs || !b.normals.empty(),err_badvalue);
        const auto data=read_face_data(c,c.arg(2),pairs);
        const auto first=b.faces.size();
        std::vector<std::size_t> created;
        if(!add_faces(b,data,0,0,pairs,&created))return err_badvalue;
        if(c.arg(3))c.put32(c.arg(3),static_cast<std::uint32_t>(first));
        if(c.arg(4))c.put32(c.arg(4),static_cast<std::uint32_t>(created.size()));
        return ok;
    }
    if(m=="AddTriangles"){
        const auto flags=c.u(1),format=c.u(2),count=c.u(3);
        need(c.arg(4)!=0 && count>=3 && count<max_elements,err_badvalue);
        need(flags==1 || flags==2 || flags==4,err_badvalue);
        const bool normals=(format&2U)!=0,colors=(format&4U)!=0,uvs=(format&8U)!=0;
        const std::uint64_t stride=12U+(normals?12U:0U)+(colors?4U:0U)+(uvs?8U:0U);
        const auto vb=static_cast<std::uint32_t>(b.vertices.size()),nb=static_cast<std::uint32_t>(b.normals.size());
        for(std::uint32_t i=0;i<count;++i){
            auto p=c.arg(4)+i*stride;
            b.vertices.push_back(c.getv(p));p+=12;
            if(normals){b.normals.push_back(c.getv(p));p+=12;}
            b.vertex_colors.push_back(colors?c.get32(p):0xffffffffU);if(colors)p+=4;
            b.uvs.push_back(uvs?std::array<float,2>{c.getf(p),c.getf(p+4)}:std::array<float,2>{0,0});
        }
        const auto tri=[&](std::uint32_t a,std::uint32_t d,std::uint32_t e){
            Face f;f.vertices={vb+a,vb+d,vb+e};
            if(normals)f.normals={nb+a,nb+d,nb+e};
            b.faces.push_back(std::move(f));
        };
        if(flags==4)for(std::uint32_t i=0;i+2<count;i+=3)tri(i,i+1,i+2);
        else if(flags==1)for(std::uint32_t i=0;i+2<count;++i){if(i&1)tri(i+1,i,i+2);else tri(i,i+1,i+2);}
        else for(std::uint32_t i=1;i+1<count;++i)tri(0,i,i+1);
        if(colors)b.color_source=1;
        b.touch();return ok;
    }
    if(m=="ReserveSpace"){
        need(c.u(1)<max_elements && c.u(2)<max_elements && c.u(3)<max_elements,err_badvalue);
        b.vertices.reserve(b.vertices.size()+c.u(1));b.normals.reserve(b.normals.size()+c.u(2));b.faces.reserve(b.faces.size()+c.u(3));return ok;
    }
    if(m=="SetColor" || m=="SetColorRGB"){
        const auto color=m=="SetColor"?color_from(c.u(1)):Color{c.f(1),c.f(2),c.f(3),1};
        for(auto& f:b.faces)f.color=color;
        b.touch();return ok;
    }
    if(m=="SetTexture"){const auto t=texture_arg(c,c.arg(1));for(auto& f:b.faces)f.texture=t;sync(c,b);b.touch();return ok;}
    if(m=="SetMaterial"){const auto mat=material_arg(c,c.arg(1));for(auto& f:b.faces)f.material=mat;sync(c,b);b.touch();return ok;}
    if(m=="SetTextureTopology"){for(auto& f:b.faces){f.texture_topology_u=c.u(1)!=0;f.texture_topology_v=c.u(2)!=0;}return ok;}
    if(m=="SetQuality"){b.quality=c.u(1);return ok;}
    if(m=="GetQuality")return b.quality;
    if(m=="SetPerspective"){b.perspective=c.u(1)!=0;return ok;}
    if(m=="GetPerspective")return b.perspective?1U:0U;
    if(m=="SetVertex"){need(c.u(1)<b.vertices.size(),err_badvalue);b.vertices[c.u(1)]=vec(c.f(2),c.f(3),c.f(4));b.touch();return ok;}
    if(m=="SetNormal"){need(c.u(1)<b.normals.size(),err_badvalue);b.normals[c.u(1)]=vec(c.f(2),c.f(3),c.f(4));b.touch();return ok;}
    if(m=="SetTextureCoordinates"){need(c.u(1)<b.vertices.size(),err_badvalue);b.uvs[c.u(1)]={c.f(2),c.f(3)};b.touch();return ok;}
    if(m=="GetTextureCoordinates"){
        need(c.u(1)<b.vertices.size() && c.arg(2)!=0 && c.arg(3)!=0,err_badvalue);
        c.putf(c.arg(2),b.uvs[c.u(1)][0]);c.putf(c.arg(3),b.uvs[c.u(1)][1]);return ok;
    }
    if(m=="SetVertexColor"){need(c.u(1)<b.vertices.size(),err_badvalue);b.vertex_colors[c.u(1)]=c.u(2);b.touch();return ok;}
    if(m=="SetVertexColorRGB"){need(c.u(1)<b.vertices.size(),err_badvalue);b.vertex_colors[c.u(1)]=rm_color(c.f(2),c.f(3),c.f(4),1.0f);b.touch();return ok;}
    if(m=="GetVertexColor")return c.u(1)<b.vertices.size()?b.vertex_colors[c.u(1)]:0U;
    if(m=="GetFaces"){
        need(c.arg(1)!=0,err_badvalue);
        std::vector<std::size_t> all(b.faces.size());for(std::size_t i=0;i<all.size();++i)all[i]=i;
        c.put(c.arg(1),face_array(c,self,all,root,face_slot));return ok;
    }
    if(m=="GetGeometry" || (m=="GetVertices" && c.version<3))return get_vertices(c,b,1);
    if(m=="GetVertices" || m=="GetNormals"){
        // MeshBuilder3::GetVertices／GetNormals(start, *count, buffer)
        const auto& list=m=="GetVertices"?b.vertices:b.normals;
        need(c.arg(2)!=0,err_badvalue);
        const auto start=c.u(1);need(start<=list.size(),err_badvalue);
        const auto available=list.size()-start;
        if(!c.arg(3)){c.put32(c.arg(2),static_cast<std::uint32_t>(available));return ok;}
        const auto n=std::min<std::size_t>(c.get32(c.arg(2)),available);
        for(std::size_t i=0;i<n;++i)c.putv(c.arg(3)+i*12,list[start+i]);
        c.put32(c.arg(2),static_cast<std::uint32_t>(n));return ok;
    }
    if(m=="SetVertices" || m=="SetNormals"){
        auto& list=m=="SetVertices"?b.vertices:b.normals;
        const std::uint64_t start=c.u(1),count=c.u(2);
        need(count==0 || c.arg(3)!=0,err_badvalue);
        need(start+count<=list.size(),err_badvalue);
        for(std::uint64_t i=0;i<count;++i)list[static_cast<std::size_t>(start+i)]=c.getv(c.arg(3)+i*12);
        b.touch();return ok;
    }
    if(m=="GetVertex" || m=="GetNormal"){
        const auto& list=m=="GetVertex"?b.vertices:b.normals;
        need(c.u(1)<list.size() && c.arg(2)!=0,err_badvalue);
        c.putv(c.arg(2),list[c.u(1)]);return ok;
    }
    if(m=="AddVertex"){b.vertices.push_back(vec(c.f(1),c.f(2),c.f(3)));keep_parallel(b);b.touch();return b.vertices.size()-1;}
    if(m=="AddNormal"){b.normals.push_back(vec(c.f(1),c.f(2),c.f(3)));b.touch();return b.normals.size()-1;}
    if(m=="CreateFace"){
        need(c.arg(1)!=0,err_badvalue);
        b.faces.push_back(Face{});
        auto fo=std::make_shared<FaceObject>();fo->owner=self;fo->index=b.faces.size()-1;
        register_object(c,fo,root);b.faces.back().object=fo;sync(c,*fo);b.touch();
        return give_new(c,c.arg(1),fo,face_slot);
    }
    if(m=="GetFace"){
        need(c.arg(2)!=0,err_badvalue);
        if(c.u(1)>=b.faces.size()){c.put(c.arg(2),0);return err_badvalue;}
        const auto fo=face_object(c,self,c.u(1),root);
        return give(c,c.arg(2),fo,face_slot);
    }
    if(m=="GetFaceCount")return b.faces.size();
    if(m=="GetVertexCount")return b.vertices.size();
    if(m=="GetNormalCount")return b.normals.size();
    if(m=="CreateMesh"){
        need(c.arg(1)!=0,err_badvalue);
        auto mesh=build_mesh(b);register_object(c,mesh,root);sync(c,*mesh);
        return give_new(c,c.arg(1),mesh,0);
    }
    if(m=="DeleteVertices" || m=="DeleteNormals"){
        const bool vertices=m=="DeleteVertices";
        auto& list=vertices?b.vertices:b.normals;
        const std::uint64_t first=c.u(1),count=c.u(2);
        need(first+count<=list.size(),err_badvalue);
        if(!count)return ok;
        const auto lo=static_cast<std::uint32_t>(first),hi=static_cast<std::uint32_t>(first+count);
        const auto shift=[&](std::uint32_t i){return i>=hi?i-static_cast<std::uint32_t>(count):i;};
        if(vertices)erase_faces(c,self,[&](const Face& f){return std::any_of(f.vertices.begin(),f.vertices.end(),[&](std::uint32_t v){return v>=lo && v<hi;});});
        for(auto& f:b.faces){
            if(vertices)for(auto& v:f.vertices)v=shift(v);
            else{
                if(std::any_of(f.normals.begin(),f.normals.end(),[&](std::uint32_t n){return n>=lo && n<hi;}))f.normals.clear();
                for(auto& n:f.normals)n=shift(n);
            }
        }
        list.erase(list.begin()+static_cast<std::ptrdiff_t>(first),list.begin()+static_cast<std::ptrdiff_t>(first+count));
        if(vertices){
            b.uvs.erase(b.uvs.begin()+static_cast<std::ptrdiff_t>(first),b.uvs.begin()+static_cast<std::ptrdiff_t>(first+count));
            b.vertex_colors.erase(b.vertex_colors.begin()+static_cast<std::ptrdiff_t>(first),b.vertex_colors.begin()+static_cast<std::ptrdiff_t>(first+count));
        }
        sync(c,b);b.touch();return ok;
    }
    if(m=="DeleteFace"){
        const auto fo=object_as<FaceObject>(c,c.arg(1),{Kind::Face});need(fo!=nullptr,err_badobject);
        need(face_owner(*fo)==self,err_badvalue);
        const auto index=fo->index;
        erase_faces(c,self,[&](const Face& f){return &f==&b.faces[index];});
        sync(c,b);b.touch();return ok;
    }
    if(m=="Empty"){
        erase_faces(c,self,[](const Face&){return true;});
        b.vertices.clear();b.normals.clear();b.uvs.clear();b.vertex_colors.clear();
        if(c.u(1)==0){for(const auto& s:b.submeshes)if(s.object)static_cast<MeshBuilder&>(*s.object).parent.reset();b.submeshes.clear();}
        sync(c,b);b.touch();return ok;
    }
    if(m=="Optimize"){optimize(b);reindex_faces(b,self);keep_parallel(b);b.touch();return ok;}
    if(m=="CreateSubMesh"){
        need(c.arg(1)!=0,err_badvalue);
        auto sub=new_builder(c,root);sub->parent=self;
        b.submeshes.push_back({sub,2});sync(c,b);
        return give_new(c,c.arg(1),sub,2);
    }
    if(m=="GetParentMesh"){
        need(c.arg(2)!=0,err_badvalue);
        const auto parent=b.parent.lock();
        if(!parent){c.put(c.arg(2),0);return ok;}
        if(c.u(1)&2U){const auto top=top_builder(self);return give(c,c.arg(2),top,2);}
        return give(c,c.arg(2),parent,2);
    }
    if(m=="GetSubMeshes"){
        need(c.arg(1)!=0,err_badvalue);
        const auto count=b.submeshes.size();
        if(!c.arg(2)){c.put32(c.arg(1),static_cast<std::uint32_t>(count));return ok;}
        const auto room=c.get32(c.arg(1));c.put32(c.arg(1),static_cast<std::uint32_t>(count));
        need(room>=count,err_badvalue);
        for(std::size_t i=0;i<count;++i)(void)give(c,c.arg(2)+i*c.unit,b.submeshes[i].object,2);
        return ok;
    }
    if(m=="DeleteSubMesh"){
        const auto sub=object_as<MeshBuilder>(c,c.arg(1),{Kind::MeshBuilder});need(sub!=nullptr,err_badobject);
        const auto it=std::find_if(b.submeshes.begin(),b.submeshes.end(),[&](const Ref& r){return r.object==sub;});
        need(it!=b.submeshes.end(),err_badvalue);
        b.submeshes.erase(it);sub->parent.reset();sync(c,b);return ok;
    }
    if(m=="Enable"){need((c.u(1)&~3U)==0,err_badvalue);b.enable=c.u(1);return ok;}
    if(m=="GetEnable"){need(c.arg(1)!=0,err_badvalue);c.put32(c.arg(1),b.enable);return ok;}
    if(m=="Save"){
        need(c.arg(1)!=0,err_badvalue);need(c.u(2)<=2,err_badvalue);
        const auto text=write_x(b,b.name,c.u(3),[](const Texture& t){return t.name;});
        return c.h.write_file(read_text(c,c.arg(1),260),text)?ok:err_badfile;
    }
    return std::nullopt;
}

// ---- IDirect3DRMProgressiveMesh ----
std::uint32_t pm_min_vertices(const ProgressiveMesh& pm){
    if(!pm.base)return 0;
    const auto full=static_cast<std::uint32_t>(pm.base->vertices.size());
    const auto collapses=static_cast<std::uint32_t>(pm.collapses.size());
    return std::max(pm.min_detail,full>collapses?full-collapses:0U);
}
std::uint32_t pm_max_vertices(const ProgressiveMesh& pm){return pm.base?static_cast<std::uint32_t>(pm.base->vertices.size()):0U;}
std::uint32_t pm_current(const ProgressiveMesh& pm){return pm.vertex_target?pm.vertex_target:pm_max_vertices(pm);}
std::uint32_t pm_faces(const ProgressiveMesh& pm,std::uint32_t vertices){
    if(!pm.base)return 0;
    return static_cast<std::uint32_t>(progressive_level(pm,vertices)->faces.size());
}
std::optional<std::uint64_t> progressive_method(Ctx& c){
    if(c.self->kind!=Kind::ProgressiveMesh)return std::nullopt;
    auto& pm=static_cast<ProgressiveMesh&>(*c.self);
    const auto m=c.method;
    if(m=="GetLoadStatus"){
        need(c.arg(1)!=0,err_badvalue);
        const auto p=c.arg(1);
        const auto verts=pm_max_vertices(pm),faces=pm.base?static_cast<std::uint32_t>(pm.base->faces.size()):0U;
        c.put32(p,32);c.put32(p+4,verts*12+faces*16);c.put32(p+8,verts*12+faces*16);c.put32(p+12,verts*12+faces*16);
        c.put32(p+16,verts);c.put32(p+20,faces);c.put32(p+24,pm.base?ok:err_notfound);
        c.put32(p+28,pm.base?(0x01U|0x04U|0x08U|0x10U):0U);
        return ok;
    }
    if(m=="SetMinRenderDetail"){
        if(c.f(1)<0 || c.f(1)>1)return err_badvalue;
        const auto full=pm_max_vertices(pm);
        pm.min_detail=static_cast<std::uint32_t>(c.f(1)*static_cast<float>(full));return ok;
    }
    if(m=="Abort")return ok;
    if(m=="GetVertexDetail"){need(c.arg(1)!=0,err_badvalue);c.put32(c.arg(1),pm_current(pm));return ok;}
    if(m=="GetFaceDetail"){need(c.arg(1)!=0,err_badvalue);c.put32(c.arg(1),pm_faces(pm,pm_current(pm)));return ok;}
    if(m=="SetVertexDetail"){
        if(!pm.base)return err_badvalue;
        if(c.u(1)<pm_min_vertices(pm) || c.u(1)>pm_max_vertices(pm))return err_badvalue;
        pm.vertex_target=c.u(1);pm.touch();return ok;
    }
    if(m=="SetFaceDetail"){
        if(!pm.base)return err_badvalue;
        // 二分搜尋面數不超過目標的最大頂點數。
        std::uint32_t lo=pm_min_vertices(pm),hi=pm_max_vertices(pm);
        if(c.u(1)<pm_faces(pm,lo) || c.u(1)>pm_faces(pm,hi))return err_badvalue;
        while(lo<hi){const auto mid=lo+(hi-lo+1)/2;if(pm_faces(pm,mid)<=c.u(1))lo=mid;else hi=mid-1;}
        pm.vertex_target=lo;pm.touch();return ok;
    }
    if(m=="GetVertexDetailRange" || m=="GetFaceDetailRange"){
        need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);
        const auto lo=pm_min_vertices(pm),hi=pm_max_vertices(pm);
        if(m=="GetVertexDetailRange"){c.put32(c.arg(1),lo);c.put32(c.arg(2),hi);}
        else{c.put32(c.arg(1),pm_faces(pm,lo));c.put32(c.arg(2),pm_faces(pm,hi));}
        return ok;
    }
    if(m=="GetDetail"){
        need(c.arg(1)!=0,err_badvalue);
        const auto lo=pm_min_vertices(pm),hi=pm_max_vertices(pm);
        c.putf(c.arg(1),hi>lo?static_cast<float>(pm_current(pm)-lo)/static_cast<float>(hi-lo):1.0f);
        return ok;
    }
    if(m=="SetDetail"){
        if(c.f(1)<0 || c.f(1)>1)return err_badvalue;
        const auto lo=pm_min_vertices(pm),hi=pm_max_vertices(pm);
        pm.detail=c.f(1);pm.vertex_target=lo+static_cast<std::uint32_t>(std::lround(c.f(1)*static_cast<float>(hi-lo)));pm.touch();return ok;
    }
    if(m=="RegisterEvents"){
        // 載入是同步的：已完成的事件立即觸發。
        need((c.u(2)&~3U)==0,err_badvalue);
        if(c.arg(1) && pm.base)(void)c.h.service("kernel32.dll","SetEvent",{c.arg(1)});
        return ok;
    }
    if(m=="CreateMesh"){
        need(c.arg(1)!=0,err_badvalue);
        if(!pm.base)return err_badvalue;
        auto mesh=build_mesh(*progressive_level(pm,pm_current(pm)));
        for(auto& g:mesh->groups)g.quality=pm.quality;
        register_object(c,mesh,root_of(c,pm));sync(c,*mesh);
        return give_new(c,c.arg(1),mesh,0);
    }
    if(m=="Duplicate"){
        need(c.arg(1)!=0,err_badvalue);
        auto copy=std::make_shared<ProgressiveMesh>();
        copy->base=pm.base;copy->collapses=pm.collapses;copy->detail=pm.detail;copy->min_detail=pm.min_detail;
        copy->vertex_target=pm.vertex_target;copy->quality=pm.quality;copy->status_flags=pm.status_flags;
        register_object(c,copy,root_of(c,pm));sync(c,*copy);
        return give_new(c,c.arg(1),copy,0);
    }
    if(m=="GetBox"){
        need(c.arg(1)!=0,err_badvalue);
        if(!pm.base)return err_boxnotset;
        put_box(c,c.arg(1),bounds(*progressive_level(pm,pm_current(pm))));return ok;
    }
    if(m=="SetQuality"){pm.quality=c.u(1);return ok;}
    if(m=="GetQuality"){need(c.arg(1)!=0,err_badvalue);c.put32(c.arg(1),pm.quality);return ok;}
    return std::nullopt;
}
}
}
