        struct Channel {
            unsigned input, output, in_type, out_type, method, usage, usage_index;
        };
        const auto patch_channels = [&](const auto &in_decl, const Object &output_mesh, unsigned &input_stride) {
            std::vector<Channel> channels;
            input_stride = 0;
            for (std::size_t i = 0; i + 8 < in_decl.size(); i += 8) {
                const unsigned type = in_decl[i + 4], method = in_decl[i + 5],
                               from = in_decl[i + 2] | (unsigned(in_decl[i + 3]) << 8);
                if (type != 17)
                    input_stride = std::max(input_stride, from + element_bytes(type));
                const auto e = offset_of(output_mesh, in_decl[i + 6], in_decl[i + 7]);
                if (e == UINT32_MAX)
                    continue;
                require(!method || method >= 4 || type == 2 || type == 3 || type == 4 || type == 5 || type == 7);
                const auto &dst = output_mesh.presentation;
                channels.push_back({from, unsigned(dst[e + 2]) | (unsigned(dst[e + 3]) << 8), type, dst[e + 4], method,
                                    in_decl[i + 6], in_decl[i + 7]});
            }
            return channels;
        };
        struct Term {
            std::uint64_t point;
            rtpatch::Weight coeff;
        };
        const auto sample_patch_channel = [&](const Channel &ch, const auto &terms, rtpatch::UV uv,
                                              const auto &read_point) {
            std::array<double, 4> value{}, du{}, dv{};
            if (ch.method == 4)
                value = {uv[0], uv[1], 0, 1};
            else {
                for (const auto &[point, coeff] : terms) {
                    const auto sample = read_point(point, ch);
                    for (unsigned c = 0; c < 4; ++c) {
                        value[c] += coeff.value * sample[c];
                        du[c] += coeff.du * sample[c];
                        dv[c] += coeff.dv * sample[c];
                    }
                }
                if (ch.method == 1)
                    value = du;
                if (ch.method == 2)
                    value = dv;
                if (ch.method == 3)
                    value = {du[1] * dv[2] - du[2] * dv[1], du[2] * dv[0] - du[0] * dv[2], du[0] * dv[1] - du[1] * dv[0],
                             0};
            }
            return value;
        };
        const bool rtpatch_handled = symbol == "D3DXRectPatchSize" || symbol == "D3DXTriPatchSize" ||
                                     symbol == "D3DXTessellateRectPatch" || symbol == "D3DXTessellateTriPatch";
        if (rtpatch_handled) {
            const bool query = symbol.ends_with("Size"), tri = symbol.find("TriPatch") != symbol.npos;
            const auto address = arg(query ? 0 : 1);
            require(address && (!query || (arg(1) && arg(2))));
            std::array<float, 4> factors{};
            memory.read(GuestAddress{address},
                        std::span(reinterpret_cast<std::uint8_t *>(factors.data()), tri ? 12U : 16U));
            const auto plan = rtpatch::layout(tri, factors);
            if (query) {
                memory.store(GuestAddress{arg(1)}, 32, plan.faces);
                memory.store(GuestAddress{arg(2)}, 32, plan.vertices);
            } else {
                auto mesh = get(arg(4), Kind::Mesh), source = get(arg(0), Kind::VertexBuffer);
                auto vb = get(mesh->vertex_buffer, Kind::VertexBuffer), ib = get(mesh->index_buffer, Kind::IndexBuffer);
                require(arg(3) && !mesh->mapped && !source->mapped && !vb->mapped && !ib->mapped &&
                        mesh->width >= plan.vertices && mesh->height >= plan.faces);
                const unsigned index_bytes = (mesh->flags & 1) ? 4 : 2;
                const auto vertex_size = std::uint64_t(plan.vertices) * mesh->stream_stride;
                const auto index_size = std::uint64_t(plan.faces) * 3 * index_bytes;
                require(vertex_size <= UINT32_MAX && vertex_size <= vb->pixels.size() && index_size <= UINT32_MAX &&
                        index_size <= ib->pixels.size());
                const auto desc = read(arg(3), tri ? 16 : 28);
                rtpatch::Surface surface{};
                surface.tri = tri;
                surface.degree = word(desc, tri ? 12 : 24);
                surface.basis = word(desc, tri ? 8 : 20);
                const auto degree = surface.degree, basis = surface.basis;
                require(degree == 1 || degree == 2 || degree == 3 || degree == 5);
                if (tri) {
                    require(!basis && word(desc, 4) == (degree + 1) * (degree + 2) / 2);
                    surface.first = word(desc, 0);
                } else {
                    surface.width = word(desc, 8);
                    surface.height = word(desc, 12);
                    surface.stride = word(desc, 16);
                    const auto x = word(desc, 0), y = word(desc, 4);
                    require(basis <= 2 && (basis != 2 || degree == 3) && surface.width > degree &&
                            surface.height > degree &&
                            (basis || (surface.width == degree + 1 && surface.height == degree + 1)) &&
                            x <= surface.stride && surface.width <= surface.stride - x);
                    surface.first = std::uint64_t(y) * surface.stride + x;
                }
                const auto in_decl = declaration(arg(2), true);
                unsigned input_stride = 0;
                const auto channels = patch_channels(in_decl, *mesh, input_stride);
                require(!channels.empty());
                if (input_stride) {
                    const auto capacity = source->pixels.size() / input_stride;
                    const std::uint64_t extent =
                        tri ? word(desc, 4) : std::uint64_t(surface.height - 1) * surface.stride + surface.width;
                    require(surface.first <= capacity && extent <= capacity - surface.first);
                }
                const auto topology = rtpatch::topology(plan);
                require(topology.uv.size() == plan.vertices && topology.faces.size() == plan.faces);
                auto vertices = vb->pixels, indices = ib->pixels;
                for (unsigned i = 0; i < plan.vertices; ++i) {
                    const auto uv = topology.uv[i];
                    std::array<Term, 36> terms;
                    unsigned count_terms = 0;
                    surface.weights(
                        uv, [&](std::uint64_t point, rtpatch::Weight coeff) { terms[count_terms++] = {point, coeff}; });
                    for (const auto &ch : channels) {
                        const auto value = sample_patch_channel(
                            ch, std::span(terms).first(count_terms), uv, [&](auto point, const auto &channel) {
                                auto [v, n] = decode_vertex_element(
                                    channel.in_type, source->pixels.data() + point * input_stride + channel.input);
                                if (n < 4)
                                    v[3] = 1;
                                if (channel.in_type == 4)
                                    std::swap(v[0], v[2]);
                                return v;
                            });
                        rtpatch::encode(vertices.data() + std::size_t(i) * mesh->stream_stride + ch.output, ch.out_type,
                                        value);
                    }
                }
                for (unsigned f = 0; f < plan.faces; ++f)
                    for (unsigned c = 0; c < 3; ++c) {
                        const auto ix = topology.faces[f][c];
                        std::memcpy(indices.data() + (std::size_t(f) * 3 + c) * index_bytes, &ix, index_bytes);
                    }
                if (vb->lock_shadow)
                    memory.write(GuestAddress{vb->lock_shadow}, vertices);
                if (ib->lock_shadow)
                    memory.write(GuestAddress{ib->lock_shadow}, indices);
                const auto publish = [&](Object &buffer, auto &data, unsigned written) {
                    buffer.pixels.swap(data);
                    ++buffer.content_generation;
                    buffer.upload_rename = true;
                    buffer.upload_begin = 0;
                    buffer.upload_end = std::max(buffer.upload_end, written);
                };
                publish(*vb, vertices, static_cast<unsigned>(vertex_size));
                publish(*ib, indices, static_cast<unsigned>(index_size));
                std::fill_n(mesh->pixels.begin(), std::size_t(plan.faces) * 4, 0);
                mesh->attributes.clear();
            }
        }
