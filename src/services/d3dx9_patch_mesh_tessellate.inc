            const bool adaptive = name == "TessellateAdaptive";
            auto target = get(arg(adaptive ? 4 : 2), Kind::Mesh);
            auto out_vb = get(target->vertex_buffer, Kind::VertexBuffer), out_ib = get(target->index_buffer, Kind::IndexBuffer);
            require(!mesh->mapped && !vb->mapped && !ib->mapped && !target->mapped && !out_vb->mapped && !out_ib->mapped);
            const auto ix = mesh_indices(*mesh);
            const auto level = adaptive ? float(u(2)) : scalar_arg(1), minimum = adaptive ? float(u(3)) : level;
            require(minimum > 0 && minimum <= level && level <= 32);
            Vector transform{};
            if (adaptive) {
                require(arg(1));
                memory.read(GuestAddress{arg(1)}, std::span(reinterpret_cast<std::uint8_t *>(transform.data()), 16));
                update_adjacency(ix, patch.tolerance);
            }
            const auto amount = [&](const Vector &v) {
                const double dot =
                    double(v[0]) * transform[0] + double(v[1]) * transform[1] + double(v[2]) * transform[2] + transform[3];
                require(std::isfinite(dot));
                return std::clamp(dot, double(minimum), double(level));
            };
            std::vector<std::array<float, 4>> factors(mesh->height);
            for (unsigned f = 0; f < mesh->height; ++f) {
                auto &edges = factors[f];
                edges.fill(std::ceil(level) + 1);
                if (adaptive)
                    for (unsigned s = 0; s < sides; ++s) {
                        auto endpoint = [&](unsigned side) {
                            return amount(attribute(ix[f * controls + edge_point(side, 0)], 0));
                        };
                        edges[s] = float(std::ceil((endpoint(s) + endpoint((s + 1) % sides)) / 2) + 1);
                    }
            }
            if (adaptive)
                for (unsigned i = 0; i < patch.neighbors.size(); ++i) {
                    const auto j = patch.neighbors[i];
                    if (j <= i || j == UINT32_MAX)
                        continue;
                    auto &a = factors[i / sides][i % sides];
                    auto &b = factors[j / sides][j % sides];
                    a = b = std::max(a, b);
                }
            unsigned stride{};
            const auto channels = patch_channels(mesh->presentation, *target, stride);
            require(!channels.empty() && stride == mesh->stream_stride);
            std::uint64_t nv = 0, nf = 0;
            for (const auto &edges : factors) {
                const auto plan = rtpatch::layout(tri, edges);
                nv += plan.vertices;
                nf += plan.faces;
            }
            require(nv <= target->width && nf <= target->height);
            const unsigned index_bytes = target->flags & 1 ? 4 : 2;
            require(index_bytes == 4 || nv <= 65536);
            auto vertices = out_vb->pixels, indices = out_ib->pixels, attributes = target->pixels;
            // 自適應模式的容量是上限，未使用的面清為退化三角形。
            std::fill(indices.begin(), indices.end(), 0);
            std::fill(attributes.begin(), attributes.end(), 0);
            std::map<unsigned, std::vector<std::uint8_t>> mip_data;
            const auto displacement = [&](std::array<double, 4> uv, double tess, unsigned sequential, bool presampled) {
                require(mesh->helper_refs[0] && (!adaptive || !presampled));
                auto texture = get(mesh->helper_refs[0], Kind::Texture);
                const auto &param = patch.displacement;
                double lod = adaptive ? std::log2(level / tess) + real(param[4]) : 0;
                const bool minifying = lod > 0;
                lod = std::clamp(lod, 0., double(texture->levels - 1));
                if (!adaptive || !param[2])
                    lod = 0;
                if (param[2] == 1)
                    lod = std::round(lod);
                const auto sample_level = [&](unsigned mip) {
                    auto surf = get(texture->subresources.at(mip), Kind::Surface);
                    require(!surf->mapped);
                    auto it = mip_data.find(mip);
                    if (it == mip_data.end()) {
                        read_surface(*surf);
                        const std::array extent{surf->width, surf->height, 1U};
                        it = mip_data
                                 .emplace(mip, texture_image::transform(surf->pixels, native_format(texture->format), extent,
                                                                        {0, 0, 0, surf->width, surf->height, 1}, 2, extent, 1))
                                 .first;
                    }
                    const auto pixel = [&](unsigned x, unsigned y) {
                        return double(real(word(it->second, (std::size_t(y) * surf->width + x) * 16)));
                    };
                    if (presampled) {
                        require(std::uint64_t(sequential) < std::uint64_t(surf->width) * surf->height);
                        return pixel(sequential % surf->width, sequential / surf->width);
                    }
                    for (unsigned i = 0; i < 2; ++i) {
                        require(std::isfinite(uv[i]));
                        if (param[3] == 1)
                            uv[i] -= std::floor(uv[i]);
                        else if (param[3] == 2) {
                            auto v = std::fmod(uv[i], 2.);
                            if (v < 0)
                                v += 2;
                            uv[i] = std::min(v, 2 - v);
                        } else if (param[3] == 5)
                            uv[i] = std::min(std::abs(uv[i]), 1.);
                        else
                            uv[i] = std::clamp(uv[i], -1., 2.);
                    }
                    const auto coord = [&](int v, int size) {
                        if (param[3] == 1)
                            return (v % size + size) % size;
                        if (param[3] == 4 && (v < 0 || v >= size))
                            return -1;
                        return std::clamp(v, 0, size - 1);
                    };
                    const auto fetch = [&](int x, int y) {
                        x = coord(x, int(surf->width));
                        y = coord(y, int(surf->height));
                        return x < 0 || y < 0 ? 0. : pixel(unsigned(x), unsigned(y));
                    };
                    const auto x = uv[0] * surf->width, y = uv[1] * surf->height;
                    if (param[minifying ? 0 : 1] == 1)
                        return fetch(int(std::floor(x)), int(std::floor(y)));
                    const int a = int(std::floor(x - .5)), b = int(std::floor(y - .5));
                    return std::lerp(std::lerp(fetch(a, b), fetch(a + 1, b), x - .5 - a),
                                     std::lerp(fetch(a, b + 1), fetch(a + 1, b + 1), x - .5 - a), y - .5 - b);
                };
                const auto lo = unsigned(std::floor(lod)), hi = unsigned(std::ceil(lod));
                const double first = sample_level(lo);
                return lo == hi ? first : std::lerp(first, sample_level(hi), lod - lo);
            };
            unsigned base = 0, face = 0;
            const unsigned d = patch.type == 3 ? 1 : degree;
            const rtpatch::Surface surface{tri, patch.basis, d, d + 1, d + 1, d + 1, 0};
            std::vector<Vector> generated_normals;
            if (patch.type == 3 && offset_of(*mesh, 3, 0) == UINT32_MAX) {
                generated_normals.resize(mesh->width);
                for (std::size_t i = 0; i < ix.size(); i += 3) {
                    const auto a = attribute(ix[i], 0);
                    const auto normal = cross3(subtract(attribute(ix[i+1], 0), a), subtract(attribute(ix[i+2], 0), a));
                    for (auto id : std::span(ix).subspan(i, 3))
                        for (unsigned c = 0; c < 3; ++c)
                            generated_normals[id][c] += normal[c];
                }
            }
            const auto pn_normal = [&](unsigned id) { return generated_normals.empty() ? attribute(id, 3) : generated_normals[id]; };
            auto cached = patch.cached_topology;
            auto previous = patch.cached_factors;
            for (unsigned f = 0; f < mesh->height; ++f) {
                if (!cached || previous != factors[f]) {
                    cached = std::make_shared<rtpatch::Topology>(rtpatch::topology(rtpatch::layout(tri, factors[f])));
                    previous = factors[f];
                }
                const auto &grid = *cached;
                const auto *ids = ix.data() + std::size_t(f) * controls;
                std::optional<rtpatch::PnTriangle> pn;
                if (patch.type == 3)
                    pn.emplace(std::array{attribute(ids[0], 0), attribute(ids[1], 0), attribute(ids[2], 0)},
                               std::array{pn_normal(ids[0]), pn_normal(ids[1]), pn_normal(ids[2])});
                for (unsigned i = 0; i < grid.uv.size(); ++i) {
                    const auto uv = grid.uv[i];
                    const std::array weights{float(1 - uv[0] - uv[1]), float(uv[0]), float(uv[1])};
                    std::array<Term, 36> terms;
                    unsigned count = 0;
                    surface.weights(uv, [&](auto k, auto weight) {
                        const std::array<unsigned, 3> pn_order{0, 2, 1};
                        const auto local = pn ? pn_order[k] : k;
                        terms[count++] = {ids[local], weight};
                    });
                    for (const auto &ch : channels) {
                        std::array<double, 4> value{};
                        if (pn && !ch.method && !ch.usage_index && (ch.usage == 0 || ch.usage == 3)) {
                            auto v = ch.usage == 0 ? pn->position(weights) : pn->normal(weights, true);
                            std::copy(v.begin(), v.end(), value.begin());
                        } else {
                            if (ch.method != 6)
                                value = sample_patch_channel(ch, std::span(terms).first(count), uv,
                                                             [&](auto id, const auto &channel) {
                                                                 return patch_element(*mesh, *vb, static_cast<unsigned>(id),
                                                                                      channel.input, channel.in_type);
                                                             });
                            if (ch.method == 5 || ch.method == 6) {
                                const auto height =
                                    displacement(value, adaptive ? amount(pn->position(weights)) : level, i, ch.method == 6);
                                value = {height, 0, 0, 1};
                            }
                        }
                        rtpatch::encode(vertices.data() + std::size_t(base + i) * target->stream_stride + ch.output,
                                        ch.out_type, value);
                    }
                }
                for (const auto &triangle : grid.faces) {
                    for (unsigned j = 0; j < 3; ++j) {
                        const unsigned id = base + triangle[j];
                        std::memcpy(indices.data() + (std::size_t(face) * 3 + j) * index_bytes, &id, index_bytes);
                    }
                    put(attributes, std::size_t(face++) * 4, word(mesh->pixels, std::size_t(f) * 4));
                }
                base += static_cast<unsigned>(grid.uv.size());
            }
            if (patch.optimized) {
                patch.cached_topology = std::move(cached);
                patch.cached_factors = previous;
            }
            if (out_vb->lock_shadow)
                memory.write(GuestAddress{out_vb->lock_shadow}, vertices);
            if (out_ib->lock_shadow)
                memory.write(GuestAddress{out_ib->lock_shadow}, indices);
            const auto publish = [](Object &buffer, auto &data) {
                buffer.pixels.swap(data);
                ++buffer.content_generation;
                buffer.upload_rename = true;
                buffer.upload_begin = 0;
                buffer.upload_end = static_cast<unsigned>(buffer.pixels.size());
            };
            publish(*out_vb, vertices);
            publish(*out_ib, indices);
            target->pixels.swap(attributes);
            target->attributes.clear();
