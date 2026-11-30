        const auto loaded_declaration=[&](const d3d9_xfile::Mesh& source){
            return fvf_decl(2U|(source.normals?0x10U:0U)|(source.uv?0x100U:0U)|(source.has_colors?0x40U:0U));
        };
            struct ExtraStream {
                unsigned offset, stride;
                std::span<const std::uint8_t> bytes;
            };
        const auto loaded_extensions=[&](const d3d9_xfile::Document& doc,const d3d9_xfile::DataNode& node,
                                      const d3d9_xfile::Mesh& source,unsigned original_count,bool patch){
            auto decl = loaded_declaration(source);
            unsigned stride = stride_of(decl);
            std::vector<ExtraStream> extra;
            for (auto index : node.children) {
                const auto &child_ref = doc.nodes.at(index);
                const auto &child = child_ref.target == UINT32_MAX ? child_ref : doc.nodes.at(child_ref.target);
                if (child.type != "FVFData" && child.type != "DeclData")
                    continue;
                const auto &bytes = child.bytes;
                std::size_t cursor = 0;
                const auto next = [&]() {
                    require(cursor + 4 <= bytes.size(), 0x88760b59U);
                    auto n = word(bytes, cursor);
                    cursor += 4;
                    return n;
                };
                std::vector<std::array<unsigned, 4>> elements;
                if (child.type == "FVFData") {
                    auto fvf = next();
                    if (!(fvf & 0x400e))
                        fvf |= 2;
                    const auto layout = fvf_decl(fvf);
                    for (std::size_t e = 8; e + 8 < layout.size(); e += 8)
                        elements.push_back({layout[e + 4], 0U, layout[e + 6], layout[e + 7]});
                } else {
                    const auto n = next();
                    require(n <= 64, 0x88760b59U);
                    for (unsigned i = 0; i < n; ++i)
                        elements.push_back({next(), next(), next(), next()});
                }
                const unsigned begin = stride;
                for (auto [type, method, usage, usage_index] : elements) {
                    require((patch || (type<17 && method==0)) && type <= 17 && method <= 6 && usage <= 13 && usage_index < 16 &&
                                (type < 17 || method == 4 || method == 6),
                            0x88760b59U);
                    for (std::size_t e = 0; e + 8 < decl.size(); e += 8)
                        if (decl[e + 6] == usage && decl[e + 7] == usage_index) {
                            decl.erase(decl.begin() + static_cast<std::ptrdiff_t>(e),
                                       decl.begin() + static_cast<std::ptrdiff_t>(e + 8));
                            break;
                        }
                    const auto off = type == 17 ? 0U : stride;
                    decl.insert(decl.end() - 8, {0, 0, static_cast<std::uint8_t>(off), static_cast<std::uint8_t>(off >> 8),
                                                 static_cast<std::uint8_t>(type), static_cast<std::uint8_t>(method),
                                                 static_cast<std::uint8_t>(usage), static_cast<std::uint8_t>(usage_index)});
                    if (type != 17)
                        stride += element_bytes(type);
                }
                const auto size = std::uint64_t(next()) * 4;
                require(size == bytes.size() - cursor && size == std::uint64_t(original_count) * (stride - begin) &&
                            decl.size() <= 65 * 8,
                        0x88760b59U);
                if (size)
                    extra.push_back({begin, stride - begin, std::span(bytes).subspan(cursor)});
            }
            require(stride_of(decl) == stride, 0x88760b59U);
            return std::pair{std::move(decl),std::move(extra)};
        };
        const auto write_loaded_extensions=[&](Object& mesh,const d3d9_xfile::Mesh& source,const std::vector<ExtraStream>& extra){
            auto vb=get(mesh.vertex_buffer,Kind::VertexBuffer);
            for(const auto& stream:extra)for(unsigned i=0;i<mesh.width;++i)
                std::memcpy(vb->pixels.data()+std::size_t(i)*mesh.stream_stride+stream.offset,
                            stream.bytes.data()+std::size_t(source.original_vertices.at(i))*stream.stride,stream.stride);
        };
        const auto write_loaded_mesh=[&](Object& mesh,const d3d9_xfile::Mesh& source){
            auto vb=get(mesh.vertex_buffer,Kind::VertexBuffer),ib=get(mesh.index_buffer,Kind::IndexBuffer);for(unsigned i=0;i<mesh.width;++i){unsigned at=i*mesh.stream_stride;for(unsigned c=0;c<3;++c){put(vb->pixels,at,bits(source.vertices[i][c]));at+=4;}if(source.normals)for(unsigned c=3;c<6;++c){put(vb->pixels,at,bits(source.vertices[i][c]));at+=4;}if(source.has_colors){put(vb->pixels,at,source.colors[i]);at+=4;}if(source.uv)for(unsigned c=6;c<8;++c){put(vb->pixels,at,bits(source.vertices[i][c]));at+=4;}}
                for(unsigned i=0;i<source.indices.size();++i){if(mesh.flags&1)put(ib->pixels,i*4,source.indices[i]);else{require(source.indices[i]<=65535);ib->pixels[i*2]=static_cast<std::uint8_t>(source.indices[i]);ib->pixels[i*2+1]=static_cast<std::uint8_t>(source.indices[i]>>8);}}
                for(unsigned i=0;i<mesh.height;++i)put(mesh.pixels,i*4,source.attributes[i]);
        };
        const auto make_loaded_mesh=[&](const d3d9_xfile::Mesh& source,unsigned options,std::uint64_t device){
            auto mesh=make_mesh(static_cast<unsigned>(source.indices.size()/3),static_cast<unsigned>(source.vertices.size()),options|(source.vertices.size()>65536?1U:0U),loaded_declaration(source),device);
            try{write_loaded_mesh(*mesh,source);return mesh;}catch(...){release(mesh->root);throw;}
        };
        const auto material_buffer=[&](const std::vector<d3d9_xfile::Material>& materials){
            const unsigned material_size=x86_?72:80,pointer_at=x86_?68:72;std::vector<std::uint8_t> data(materials.size()*material_size);for(const auto& material:materials)if(!material.texture.empty())data.resize(data.size()+material.texture.size()+1);auto buffer=blob(data);
            try{buffer->mapped=allocate_heap(memory,std::max<std::size_t>(data.size(),1));require(buffer->mapped,out_of_memory);std::size_t string_at=materials.size()*material_size;for(unsigned i=0;i<materials.size();++i){const auto& m=materials[i];for(unsigned c=0;c<17;++c)put(data,i*material_size+c*4,bits(m.values[c]));if(!m.texture.empty()){const auto address=buffer->mapped+string_at;std::memcpy(data.data()+i*material_size+pointer_at,&address,ps);std::copy(m.texture.begin(),m.texture.end(),data.data()+string_at);string_at+=m.texture.size()+1;}}buffer->pixels=data;memory.write(GuestAddress{buffer->mapped},data);return buffer;}catch(...){release(buffer->root);throw;}
        };
        const auto effect_buffer=[&](const std::vector<d3d9_xfile::Material>& materials){
            const unsigned instance_size=3*ps,default_size=x86_?16:24;std::vector<std::uint8_t> data(materials.size()*instance_size);struct Fixup {std::size_t at,target;};std::vector<Fixup> fixups;
            const auto append=[&](std::span<const std::uint8_t> bytes,unsigned alignment){const auto at=(data.size()+alignment-1)/alignment*alignment;data.resize(at+bytes.size());std::copy(bytes.begin(),bytes.end(),data.begin()+static_cast<std::ptrdiff_t>(at));return at;};
            const auto text_at=[&](const std::string& text){std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);return append(bytes,1);};
            for(unsigned i=0;i<materials.size();++i){const auto& m=materials[i];const auto at=i*instance_size;if(!m.effect.empty())fixups.push_back({at,text_at(m.effect)});put(data,at+ps,static_cast<unsigned>(m.defaults.size()));if(m.defaults.empty())continue;const auto defaults=append(std::vector<std::uint8_t>(m.defaults.size()*default_size),ps);fixups.push_back({at+2*ps,defaults});for(unsigned j=0;j<m.defaults.size();++j){const auto& v=m.defaults[j];const auto entry=defaults+j*default_size;fixups.push_back({entry,text_at(v.name)});put(data,entry+ps,v.type);put(data,entry+ps+4,static_cast<unsigned>(v.bytes.size()));fixups.push_back({entry+ps+8,append(v.bytes,4)});}}
            auto buffer=blob(data);try{buffer->mapped=allocate_heap(memory,std::max<std::size_t>(data.size(),1));require(buffer->mapped,out_of_memory);for(const auto& fixup:fixups){const auto pointer=buffer->mapped+fixup.target;std::memcpy(data.data()+fixup.at,&pointer,ps);}buffer->pixels=data;memory.write(GuestAddress{buffer->mapped},data);return buffer;}catch(...){release(buffer->root);throw;}
        };
