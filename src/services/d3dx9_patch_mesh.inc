        // 曲面保留控制網格；只有細分完成才一次發布可供 DrawSubset 使用的頂點與索引。
        const auto create_patch_mesh = [&](unsigned type, unsigned degree, unsigned basis, unsigned patches,
                                           unsigned vertices, const std::vector<std::uint8_t> &decl, std::uint64_t device,
                                           unsigned options = 0, bool legacy = false) {
            require(type >= 1 && type <= 3 &&
                    (degree == 1 || degree == 2 || degree == 3 || degree == 5 || (legacy && type == 2 && degree == 4)));
            require(basis <= 2 && (!basis || type == 1) && (basis != 2 || degree == 3) && (type != 3 || degree == 3));
            const unsigned controls = type == 1   ? (degree + 1) * (degree + 1)
                                      : type == 2 ? (degree + 1) * (degree + 2) / 2
                                                  : 3;
            for (std::size_t e = 0; e + 8 < decl.size(); e += 8) {
                const auto method = decl[e + 5], format = decl[e + 4];
                if (method == 5)
                    require(type == 3 && format >= 1 && format <= 3);
                if (method == 6)
                    require(type == 3 && format == 17 && decl[e + 6] == 13);
            }
            auto state_data = std::make_shared<PatchMeshState>();
            state_data->type = type;
            state_data->degree = degree;
            state_data->basis = basis;
            state_data->controls = controls;
            auto mesh = make_mesh(patches, vertices, options, decl, device, Kind::PatchMesh, controls);
            mesh->patch = std::move(state_data);
            return mesh;
        };
        const auto patch_element = [&](const Object &mesh, const Object &vb, unsigned id, unsigned off, unsigned type) {
            auto [v, n] = decode_vertex_element(type, vb.pixels.data() + std::size_t(id) * mesh.stream_stride + off);
            if (n < 4)
                v[3] = 1;
            if (type == 4)
                std::swap(v[0], v[2]);
            return v;
        };
        bool patch_handled = true;
        if (symbol == "D3DXCreatePatchMesh") {
            output(6);
            require(arg(0));
            const auto desc = read(arg(0), 12);
            auto mesh = create_patch_mesh(word(desc, 0), word(desc, 4), word(desc, 8), u(1), u(2),
                                          declaration(arg(4), true, true), arg(5));
            try {
                store_pointer(arg(6), mesh->root);
            } catch (...) {
                release(mesh->root);
                throw;
            }
        } else if (symbol == "D3DXCreateNPatchMesh") {
            output(1);
            auto src = get(arg(0), Kind::Mesh), vb = get(src->vertex_buffer, Kind::VertexBuffer);
            require(!src->mapped && !vb->mapped && offset_of(*src, 0, 0) != UINT32_MAX);
            const auto ix = mesh_indices(*src);
            auto mesh =
                create_patch_mesh(3, 3, 0, src->height, src->width, src->presentation, src->parent, src->flags & 0xffeU);
            try {
                get(mesh->vertex_buffer, Kind::VertexBuffer)->pixels = vb->pixels;
                auto ib = get(mesh->index_buffer, Kind::IndexBuffer);
                const unsigned width = (mesh->flags & 1) ? 4 : 2;
                for (std::size_t i = 0; i < ix.size(); ++i)
                    std::memcpy(ib->pixels.data() + i * width, &ix[i], width);
                mesh->pixels = src->pixels;
                store_pointer(arg(1), mesh->root);
            } catch (...) {
                release(mesh->root);
                throw;
            }
        } else if (symbol == "D3DXLoadPatchMeshFromXof") {
            output(6);
            if (arg(3))
                output(3);
            if (arg(4))
                output(4);
            if (arg(5))
                memory.store(GuestAddress{arg(5)}, 32, 0);
            auto data = get(arg(0), Kind::XData);
            require(data->x_document && data->x_index < data->x_document->nodes.size());
            d3d9_xfile::PatchFile info;
            d3d9_xfile::Mesh source;
            try {
                std::vector<d3d9_xfile::Token> tokens;
                d3d9_xfile::node_tokens(*data->x_document, data->x_index, tokens);
                source = d3d9_xfile::Parser(std::move(tokens)).parse_patch(info);
            } catch (const std::invalid_argument &) {
                throw Failure{0x88760b59U};
            }
            const auto count = static_cast<unsigned>(source.attributes.size()),
                       vertices = static_cast<unsigned>(source.vertices.size());
            const auto &doc=*data->x_document;
            const auto &ref=doc.nodes.at(data->x_index);
            const auto &node=ref.target==UINT32_MAX?ref:doc.nodes.at(ref.target);
            auto [decl,extra]=loaded_extensions(doc,node,source,info.vertices,true);
            auto mesh =
                create_patch_mesh(info.type, info.degree, info.basis, count, vertices, decl, arg(2), u(1), info.legacy);
            std::shared_ptr<Object> materials, effects;
            try {
                write_loaded_mesh(*mesh, source);
                write_loaded_extensions(*mesh,source,extra);
                if (arg(3))
                    materials = material_buffer(source.materials);
                if (arg(4))
                    effects = effect_buffer(source.materials);
                if (arg(3))
                    store_pointer(arg(3), materials->root);
                if (arg(4))
                    store_pointer(arg(4), effects->root);
                if (arg(5))
                    memory.store(GuestAddress{arg(5)}, 32, source.materials.size());
                store_pointer(arg(6), mesh->root);
            } catch (...) {
                if (materials)
                    release(materials->root);
                if (effects)
                    release(effects->root);
                release(mesh->root);
                throw;
            }
        } else if (symbol.starts_with("PatchMesh.")) {
            const auto name = symbol.substr(10);
            auto mesh = get(arg(0), Kind::PatchMesh);
            auto &patch = *mesh->patch;
            const bool tri = patch.type != 1;
            const auto sides = tri ? 3U : 4U, degree = patch.degree, controls = patch.controls;
            auto vb = get(mesh->vertex_buffer, Kind::VertexBuffer), ib = get(mesh->index_buffer, Kind::IndexBuffer);
            const auto attribute = [&](unsigned id, unsigned usage) {
                auto e = offset_of(*mesh, usage, 0);
                require(e != UINT32_MAX);
                const auto &d = mesh->presentation;
                const auto v = patch_element(*mesh, *vb, id, d[e + 2] | (unsigned(d[e + 3]) << 8), d[e + 4]);
                return Vector{float(v[0]), float(v[1]), float(v[2]), float(v[3])};
            };
            const auto edge_point = [&](unsigned side, unsigned j) {
                if (patch.type == 3)
                    return (side + j) % 3;
                if (!tri) {
                    const unsigned row = degree + 1;
                    switch (side) {
                    case 0:
                        return j;
                    case 1:
                        return degree + j * row;
                    case 2:
                        return controls - 1 - j;
                    default:
                        return (degree - j) * row;
                    }
                }
                switch (side) {
                case 0:
                    return j * (j + 1) / 2 + j;
                case 1:
                    return controls - 1 - j;
                default:
                    return (degree - j) * (degree - j + 1) / 2;
                }
            };
            const auto update_adjacency = [&](const std::vector<unsigned> &ix, float tolerance) {
                if (!patch.neighbors.empty() && patch.vb_generation == vb->content_generation &&
                    patch.ib_generation == ib->content_generation && patch.tolerance == tolerance)
                    return;
                std::vector<Vector> points(mesh->width);
                for (unsigned i = 0; i < points.size(); ++i)
                    points[i] = attribute(i, 0);
                const auto reps = vertex_representatives(points, tolerance);
                std::map<std::vector<unsigned>, std::vector<unsigned>> edges;
                std::vector<unsigned> neighbors(std::size_t(mesh->height) * sides, UINT32_MAX);
                const auto edge_degree = patch.type == 3 ? 1U : degree;
                for (unsigned i = 0; i < neighbors.size(); ++i) {
                    std::vector<unsigned> edge(edge_degree + 1);
                    for (unsigned j = 0; j <= edge_degree; ++j)
                        edge[j] = reps[ix[(i / sides) * controls + edge_point(i % sides, j)]];
                    const std::vector<unsigned> reverse(edge.rbegin(), edge.rend());
                    auto &matches = edges[reverse];
                    auto it =
                        std::find_if(matches.begin(), matches.end(), [&](unsigned k) { return k / sides != i / sides; });
                    if (it == matches.end())
                        edges[edge].push_back(i);
                    else {
                        neighbors[i] = *it;
                        neighbors[*it] = i;
                        matches.erase(it);
                    }
                }
                patch.neighbors = std::move(neighbors);
                patch.tolerance = tolerance;
                patch.vb_generation = vb->content_generation;
                patch.ib_generation = ib->content_generation;
            };
            if (name == "GetNumPatches")
                result = mesh->height;
            else if (name == "GetControlVerticesPerPatch")
                result = controls;
            else if (name == "GetPatchInfo") {
                require(arg(1));
                const std::array info{patch.type, degree, patch.basis};
                memory.write(GuestAddress{arg(1)},
                             std::span(reinterpret_cast<const std::uint8_t *>(info.data()), sizeof(info)));
            } else if (name == "GetTessSize") {
                const auto level = scalar_arg(1);
                require(level > 0 && level <= 32 && arg(3) && arg(4));
                std::array<float, 4> factors;
                factors.fill(std::ceil(level) + 1);
                const auto plan = rtpatch::layout(tri, factors);
                const auto faces = std::uint64_t(mesh->height) * plan.faces,
                           vertices = std::uint64_t(mesh->height) * plan.vertices;
                require(faces <= UINT32_MAX && vertices <= UINT32_MAX);
                memory.store(GuestAddress{arg(3)}, 32, faces);
                memory.store(GuestAddress{arg(4)}, 32, vertices);
            } else if (name == "GenerateAdjacency" || name == "Optimize") {
                require(!vb->mapped && !ib->mapped);
                update_adjacency(mesh_indices(*mesh), name == "Optimize" ? patch.tolerance : scalar_arg(1));
                if (name == "Optimize")
                    patch.optimized = true;
            } else if (name == "CloneMesh") {
                output(3);
                require(!vb->mapped && !ib->mapped && !mesh->mapped);
                auto clone = create_patch_mesh(patch.type, degree, patch.basis, mesh->height, mesh->width,
                                               declaration(arg(2), true, true), mesh->parent, u(1), degree == 4);
                try {
                    auto dst = get(clone->vertex_buffer, Kind::VertexBuffer);
                    if (mesh->presentation == clone->presentation)
                        dst->pixels = vb->pixels;
                    else
                        for (std::size_t e = 0; e + 8 < clone->presentation.size(); e += 8) {
                            const auto &d = clone->presentation;
                            const auto &s = mesh->presentation;
                            const auto f = offset_of(*mesh, d[e + 6], d[e + 7]);
                            if (f == UINT32_MAX || d[e + 4] == 17 || s[f + 4] == 17)
                                continue;
                            const unsigned dest = d[e + 2] | (unsigned(d[e + 3]) << 8),
                                           src = s[f + 2] | (unsigned(s[f + 3]) << 8);
                            for (unsigned i = 0; i < mesh->width; ++i)
                                rtpatch::encode(dst->pixels.data() + std::size_t(i) * clone->stream_stride + dest, d[e + 4],
                                                patch_element(*mesh, *vb, i, src, s[f + 4]));
                        }
                    auto clone_ib = get(clone->index_buffer, Kind::IndexBuffer);
                    if (!((mesh->flags ^ clone->flags) & 1))
                        clone_ib->pixels = ib->pixels;
                    else {
                        const auto indices = mesh_indices(*mesh);
                        const unsigned bytes = (clone->flags & 1) ? 4 : 2;
                        for (std::size_t i = 0; i < indices.size(); ++i)
                            std::memcpy(clone_ib->pixels.data() + i * bytes, &indices[i], bytes);
                    }
                    clone->pixels = mesh->pixels;
                    clone->patch->displacement = patch.displacement;
                    clone->patch->tolerance = patch.tolerance;
                    if (!patch.neighbors.empty() && patch.vb_generation == vb->content_generation &&
                        patch.ib_generation == ib->content_generation) {
                        clone->patch->neighbors = patch.neighbors;
                        clone->patch->vb_generation = dst->content_generation;
                        clone->patch->ib_generation = clone_ib->content_generation;
                    }
                    if (mesh->helper_refs[0]) {
                        hold(get(mesh->helper_refs[0], Kind::Texture));
                        clone->helper_refs[0] = mesh->helper_refs[0];
                    }
                    store_pointer(arg(3), clone->root);
                } catch (...) {
                    release(clone->root);
                    throw;
                }
            } else if (name == "SetDisplaceParam") {
                require(u(2) >= 1 && u(2) <= 2 && u(3) >= 1 && u(3) <= 2 && u(4) <= 2 && u(5) >= 1 && u(5) <= 5 &&
                        std::isfinite(real(u(6))));
                if (arg(1)) {
                    auto texture = get(arg(1), Kind::Texture);
                    require(texture->parent == mesh->parent);
                    hold(texture);
                }
                if (mesh->helper_refs[0])
                    release(mesh->helper_refs[0]);
                mesh->helper_refs[0] = arg(1);
                patch.displacement = {u(2), u(3), u(4), u(5), u(6)};
            } else if (name == "GetDisplaceParam") {
                for (unsigned i = 0; i < 5; ++i)
                    if (arg(i + 2))
                        memory.store(GuestAddress{arg(i + 2)}, 32, patch.displacement[i]);
                if (arg(1)) {
                    store_pointer(arg(1), mesh->helper_refs[0]);
                    if (mesh->helper_refs[0])
                        hold(get(mesh->helper_refs[0], Kind::Texture));
                }
            } else if (name == "Tessellate" || name == "TessellateAdaptive") {
#include "d3dx9_patch_mesh_tessellate.inc"
            } else
                patch_handled = false;
        } else
            patch_handled = false;
