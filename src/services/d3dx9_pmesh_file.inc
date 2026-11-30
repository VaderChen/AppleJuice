    const auto pm_document = [&](const std::shared_ptr<Object> &mesh, std::uint64_t materials, std::uint64_t effects,
                                 unsigned count, std::vector<unsigned> *file_vertices = nullptr) {
        const auto &lod = *mesh->progressive;
        require(lod.first == lod.last, 0x80004001U);
        const auto ix = mesh_indices(*mesh);
        std::vector<unsigned> attributes(mesh->height);
        for (unsigned i = 0; i < mesh->height; ++i)
            attributes[i] = word(mesh->pixels, i * 4);
        auto layout = d3d9_xfile::fixed_pm_layout(mesh->width, ix, attributes,lod.topology->logical_ids);
        const auto vertices = static_cast<unsigned>(layout.vertices.size());
        auto packed = make_mesh(mesh->height, vertices, (mesh->flags & ~0x1000U) | (vertices > 65536 ? 1U : 0U),
                                mesh->presentation, mesh->parent);
        d3d9_xfile::Writer writer(1);
        try {
            auto source = get(mesh->vertex_buffer, Kind::VertexBuffer),
                 target = get(packed->vertex_buffer, Kind::VertexBuffer);
            require(!mesh->mapped && !source->mapped);
            for (unsigned i = 0; i < vertices; ++i)
                std::copy_n(source->pixels.data() + std::size_t(layout.vertices[i]) * mesh->stream_stride,
                            mesh->stream_stride, target->pixels.data() + std::size_t(i) * mesh->stream_stride);
            auto indices = get(packed->index_buffer, Kind::IndexBuffer);
            for (unsigned i = 0; i < layout.indices.size(); ++i) {
                const auto index = layout.indices[i];
                if (packed->flags & 1)
                    put(indices->pixels, i * 4, index);
                else {
                    indices->pixels[i * 2] = static_cast<std::uint8_t>(index);
                    indices->pixels[i * 2 + 1] = static_cast<std::uint8_t>(index >> 8);
                }
            }
            for (unsigned i = 0; i < layout.faces.size(); ++i)
                put(packed->pixels, i * 4, attributes[layout.faces[i]]);
            serialize_mesh(writer, packed, {}, materials, effects, count);
        } catch (...) {
            release(packed->root);
            throw;
        }
        release(packed->root);
        auto doc = d3d9_xfile::DocumentParser(writer.finish(), d3d9_xfile::hierarchy_templates()).parse();
        const auto add = [&](const std::string &type, std::vector<std::uint8_t> bytes) {
            d3d9_xfile::DataNode n;
            n.type = type;
            n.type_id = doc.templates.at(type).id;
            n.bytes = std::move(bytes);
            doc.nodes.at(doc.roots.at(0)).children.push_back(static_cast<unsigned>(doc.nodes.size()));
            doc.nodes.push_back(std::move(n));
        };
        const auto &logical = lod.topology->logical_ids;
        if (!logical.empty() || vertices != mesh->width) {
            std::vector<unsigned> ids;
            ids.reserve(vertices);
            for (auto v : layout.vertices)
                ids.push_back(logical.empty() ? v : logical.at(v));
            const auto logical_count=layout.info.max_vertices;
            std::vector<std::uint8_t> data;
            d3d9_xfile::append_number(data, vertices, 4);
            d3d9_xfile::append_number(data, logical_count, 4);
            for (auto v : ids)
                d3d9_xfile::append_number(data, v, 4);
            add("VertexDuplicationIndices", std::move(data));
        }
        add("PMInfo", layout.info.encode());
        if (file_vertices)
            *file_vertices = std::move(layout.vertices);
        return doc;
    };
    const auto make_file_pm = [&](const d3d9_xfile::Document &doc, const d3d9_xfile::DataNode &node,
                                  const d3d9_xfile::Mesh &source, unsigned flags, std::uint64_t device) {
        constexpr unsigned bad_data = 0x88760b59U;
        const auto child = [&](std::string_view type) -> const d3d9_xfile::DataNode * {
            const d3d9_xfile::DataNode *found = nullptr;
            for (auto id : node.children) {
                const auto &ref = doc.nodes[id];
                const auto &data = ref.target == UINT32_MAX ? ref : doc.nodes.at(ref.target);
                if (data.type == type) {
                    require(!found, bad_data);
                    found = &data;
                }
            }
            return found;
        };
        const auto *metadata = child("PMInfo");
        require(metadata && metadata->type_id == d3d9_xfile::hierarchy_templates().at("PMInfo").id, bad_data);
        const auto info = d3d9_xfile::PMInfo::decode(metadata->bytes);
        require(info.splits.empty(), 0x80004001U);
        require(info.mispredictions.empty() && info.min_vertices == info.max_vertices, bad_data);
        require(node.type_id == d3d9_xfile::hierarchy_templates().at("Mesh").id && node.bytes.size() >= 4, bad_data);
        const auto vertices = word(node.bytes, 0), faces = static_cast<unsigned>(source.attributes.size());
        require(source.vertices.size() == vertices && info.max_vertices && info.max_vertices <= vertices, bad_data);
        auto topology = std::make_shared<mesh_simplify::ProgressiveTopology>();
        topology->face_counts = {faces};
        topology->errors = {0.F};
        topology->original_vertices.resize(vertices);
        std::iota(topology->original_vertices.begin(), topology->original_vertices.end(), 0U);
        topology->ancestor = topology->original_vertices;
        auto representatives = topology->original_vertices;
        if (const auto *duplicates = child("VertexDuplicationIndices")) {
            require(duplicates->bytes.size() == 8 + std::size_t(vertices) * 4 &&
                        word(duplicates->bytes, 0) == vertices && word(duplicates->bytes, 4) == info.max_vertices,
                    bad_data);
            for (unsigned i = 0; i < vertices; ++i) {
                representatives[i] = word(duplicates->bytes, 8 + i * 4);
                require(representatives[i] < info.max_vertices, bad_data);
            }
            topology->logical_ids = representatives;
        }else if(info.max_vertices<vertices){
            std::map<std::array<float,3>,unsigned> positions;
            for(unsigned i=0;i<vertices;++i){
                const auto& v=source.vertices[i];const std::array<float,3> point{v[0],v[1],v[2]};
                const auto entry=positions.try_emplace(point,static_cast<unsigned>(positions.size()));
                representatives[i]=entry.first->second;
            }
            require(positions.size()==info.max_vertices,bad_data);topology->logical_ids=representatives;
        }
        topology->adjacency = adjacency_from_reps(source.indices, representatives);
        topology->faces.resize(faces);
        for (unsigned i = 0; i < faces; ++i)
            std::copy_n(source.indices.begin() + i * 3, 3, topology->faces[i].begin());
        topology->materials.resize(faces);
        unsigned nf = 0, nv = 0;
        for (unsigned attr = 0; attr < info.ranges.size(); ++attr) {
            const auto r = info.ranges[attr];
            require(r.face_offset == nf && r.vertex_offset == nv && r.min_faces == r.max_faces &&
                        r.min_vertices == r.max_vertices && r.max_faces <= faces - nf &&
                        r.max_vertices <= vertices - nv,
                    bad_data);
            for (unsigned f = nf; f < nf + r.max_faces; ++f) {
                for (auto v : topology->faces[f])
                    require(v >= nv && v < nv + r.max_vertices, bad_data);
                topology->materials[f] = attr;
            }
            nf += r.max_faces;
            nv += r.max_vertices;
        }
        require(nf == faces && nv == vertices, bad_data);
        auto [decl, extra] = loaded_extensions(doc, node, source, vertices, false);
        auto mesh = make_mesh(faces, vertices, flags | (vertices > 65536 ? 1U : 0U), decl, device, Kind::PMesh);
        try {
            mesh->progressive = std::make_shared<mesh_simplify::ProgressiveMesh>();
            mesh->progressive->topology = topology;
            write_loaded_mesh(*mesh, source);
            write_loaded_extensions(*mesh, source, extra);
            set_progressive_level(mesh, 0);
            return mesh;
        } catch (...) {
            release(mesh->root);
            throw;
        }
    };
    const auto decode_pm = [&](const std::vector<std::uint8_t> &bytes, unsigned flags, std::uint64_t device,
                               std::uint64_t mat_out, std::uint64_t effect_out, std::uint64_t count_out,
                               std::uint64_t mesh_out) {
        constexpr unsigned bad_data = 0x88760b59U;
        auto doc = d3d9_xfile::DocumentParser(bytes, d3d9_xfile::hierarchy_templates()).parse();
        const auto root =
            std::find_if(doc.roots.begin(), doc.roots.end(), [&](unsigned id) { return doc.nodes[id].type == "Mesh"; });
        require(root != doc.roots.end(), bad_data);
        const auto &node = doc.nodes[*root];
        std::vector<d3d9_xfile::Token> tokens;
        d3d9_xfile::node_tokens(doc, *root, tokens);
        auto source = d3d9_xfile::Parser(std::move(tokens)).parse_progressive();
        auto mesh = make_file_pm(doc, node, source, flags, device);
        std::shared_ptr<Object> materials, effects;
        try {
            const bool has_materials = std::any_of(node.children.begin(), node.children.end(),
                                                   [&](unsigned i) { return doc.nodes[i].type == "MeshMaterialList"; });
            if (has_materials && mat_out)
                materials = material_buffer(source.materials);
            if (has_materials && effect_out)
                effects = effect_buffer(source.materials);
            if (materials)
                store_pointer(mat_out, materials->root);
            if (effects)
                store_pointer(effect_out, effects->root);
            if (count_out)
                memory.store(GuestAddress{count_out}, 32, has_materials ? source.materials.size() : 0U);
            store_pointer(mesh_out, mesh->root);
        } catch (...) {
            if (materials)
                release(materials->root);
            if (effects)
                release(effects->root);
            release(mesh->root);
            throw;
        }
    };
