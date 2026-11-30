    const bool sp = symbol == "D3DXCreateSPMesh", progressive = sp || symbol == "D3DXGeneratePMesh";
    const unsigned destination = sp ? 4 : 6;
    output(destination);
    auto source = get(arg(0), Kind::Mesh);
    auto vb = get(source->vertex_buffer, Kind::VertexBuffer);
    require(!source->mapped && !vb->mapped && arg(1) && (sp || u(5) == 1 || u(5) == 2));
    mesh_simplify::Input input;
    const auto ix = mesh_indices(*source);
    input.adjacency.resize(ix.size());
    memory.read(GuestAddress{arg(1)},
                std::span(reinterpret_cast<std::uint8_t *>(input.adjacency.data()), ix.size() * 4));
    for (unsigned f = 0; f < source->height; ++f) {
        input.faces.push_back({ix[f * 3], ix[f * 3 + 1], ix[f * 3 + 2]});
        input.materials.push_back(word(source->pixels, f * 4));
    }
    std::array<float, 15> weights{1, 1, 1};
    if (arg(2))
        memory.read(GuestAddress{arg(2)}, std::span(reinterpret_cast<std::uint8_t *>(weights.data()), sizeof(weights)));
    for (float w : weights)
        require(std::isfinite(w) && w >= 0);
    input.position_weight = weights[0];
    input.boundary_weight = weights[1];
    if (arg(3)) {
        const auto bytes = read(arg(3), std::size_t(source->width) * 4);
        for (unsigned i = 0; i < source->width; ++i) {
            const auto w = real(word(bytes, i * 4));
            require(std::isfinite(w) && w >= 0);
            input.vertex_weights.push_back(w);
        }
    }
    struct Channel {
        unsigned offset, type;
        double scale;
    };
    std::vector<Channel> channels;
    const auto &decl = source->presentation;
    auto position = offset_of(*source, 0, 0);
    if (position == UINT32_MAX)
        position = offset_of(*source, 9, 0);
    require(position != UINT32_MAX);
    const auto element_offset = [&](std::size_t e) { return unsigned(decl[e + 2]) | (unsigned(decl[e + 3]) << 8); };
    for (std::size_t e = 0; e + 8 < decl.size(); e += 8) {
        const auto usage = decl[e + 6], index = decl[e + 7];
        float weight = 0;
        if (usage == 3)
            weight = weights[2];
        else if (usage == 10 && index < 2)
            weight = weights[3U + index];
        else if (usage == 5 && index < 8)
            weight = weights[5U + index];
        else if (usage == 6 || usage == 7)
            weight = weights[13U + (usage - 6U)];
        if (weight > 0)
            channels.push_back({element_offset(e), decl[e + 4], std::sqrt(double(weight))});
    }
    for (unsigned i = 0; i < source->width; ++i) {
        const auto *vertex = vb->pixels.data() + std::size_t(i) * source->stream_stride;
        auto [p, n] = decode_vertex_element(decl[position + 4], vertex + element_offset(position));
        require(n >= 3 && std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]));
        input.positions.push_back({p[0], p[1], p[2]});
        for (const auto &channel : channels) {
            const auto [v, size] = decode_vertex_element(channel.type, vertex + channel.offset);
            for (unsigned k = 0; k < size; ++k) {
                require(std::isfinite(v[k]));
                input.features.push_back(channel.scale * v[k]);
            }
        }
    }
    mesh_simplify::Result reduced;
    std::vector<mesh_simplify::Collapse> history;
    result = mesh_simplify::reduce(input, sp ? 0 : u(4), !sp && u(5) == 2, reduced, progressive ? &history : nullptr);
    if (!result && progressive) {
        auto topology = std::make_shared<mesh_simplify::ProgressiveTopology>();
        topology->initialize(input, history);
        auto mesh = make_mesh(source->height, source->width, source->flags & ~0x1000U, decl, source->parent,
                              sp ? Kind::SPMesh : Kind::PMesh);
        try {
            auto lod = std::make_shared<mesh_simplify::ProgressiveMesh>();
            lod->topology = topology;
            lod->last = topology->levels();
            lod->weights = weights;
            if (sp) {
                lod->vertex_weights.assign(source->width, 1.F);
                if (!input.vertex_weights.empty())
                    std::copy(input.vertex_weights.begin(), input.vertex_weights.end(), lod->vertex_weights.begin());
            }
            mesh->progressive = std::move(lod);
            mesh->fvf = source->fvf;
            auto target = get(mesh->vertex_buffer, Kind::VertexBuffer);
            for (unsigned i = 0; i < source->width; ++i)
                std::copy_n(vb->pixels.data() + std::size_t(topology->original_vertices[i]) * source->stream_stride,
                            source->stream_stride, target->pixels.data() + std::size_t(i) * source->stream_stride);
            set_progressive_level(mesh, 0);
            store_pointer(arg(destination), mesh->root);
        } catch (...) {
            release(mesh->root);
            throw;
        }
    } else if (!result) {
        auto mesh =
            make_mesh(static_cast<unsigned>(reduced.faces.size()), static_cast<unsigned>(reduced.vertices.size()),
                      source->flags & ~0x1000U, decl, source->parent);
        try {
            mesh->fvf = source->fvf;
            auto target = get(mesh->vertex_buffer, Kind::VertexBuffer),
                 indices = get(mesh->index_buffer, Kind::IndexBuffer);
            for (std::size_t i = 0; i < reduced.vertices.size(); ++i)
                std::copy_n(vb->pixels.data() + std::size_t(reduced.vertices[i]) * source->stream_stride,
                            source->stream_stride, target->pixels.data() + i * source->stream_stride);
            for (std::size_t i = 0; i < reduced.indices.size(); ++i) {
                const auto v = reduced.indices[i];
                if (mesh->flags & 1)
                    put(indices->pixels, i * 4, v);
                else {
                    indices->pixels[2 * i] = static_cast<std::uint8_t>(v);
                    indices->pixels[2 * i + 1] = static_cast<std::uint8_t>(v >> 8);
                }
            }
            for (std::size_t i = 0; i < reduced.faces.size(); ++i)
                put(mesh->pixels, i * 4, input.materials[reduced.faces[i]]);
            store_pointer(arg(6), mesh->root);
        } catch (...) {
            release(mesh->root);
            throw;
        }
    }
