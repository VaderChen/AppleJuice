                output(3);
                const auto mesh = get(arg(0), Kind::Mesh);
                const auto vb = get(mesh->vertex_buffer, Kind::VertexBuffer);
                const unsigned palette_size = u(1);
                require(arg(2) && palette_size && palette_size <= 65536 && !mesh->mapped && !vb->mapped);
                const auto indices = mesh_indices(*mesh);
                const auto& layout = mesh->presentation;
                const auto weight_element = offset_of(*mesh, 1, 0);
                const auto index_element = offset_of(*mesh, 2, 0);
                const auto offset = [&](unsigned element) {
                    return unsigned(layout[element + 2]) | (unsigned(layout[element + 3]) << 8);
                };
                const bool fifth_beta = mesh->fvf && (mesh->fvf & 0xd00eU) == 14U && index_element != UINT32_MAX;
                const bool indexed = index_element != UINT32_MAX && !fifth_beta;
                struct Subset { unsigned first, count; std::uint64_t palette; };
                std::vector<Subset> subsets;
                std::vector<unsigned> face_group(mesh->height, UINT32_MAX);
                // 同一個材質可拆成多個骨骼組合；以組合表的面範圍判定完整性。
                unsigned covered = 0;
                for (unsigned group = 0; mesh->attributes.empty() ? covered < mesh->height
                                                                   : group < mesh->attributes.size(); ++group) {
                    const auto record = arg(2) + std::uint64_t(group) * (x86_ ? 24U : 32U);
                    const auto field = [&](unsigned at) {
                        return static_cast<unsigned>(memory.load(GuestAddress{record + at}, 32));
                    };
                    const auto first_face = field(4), faces = field(8), first = field(12), count = field(16);
                    const auto palette = memory.load(GuestAddress{record + (x86_ ? 20U : 24U)}, pb);
                    require(palette && first_face <= mesh->height && faces <= mesh->height - first_face &&
                            first <= mesh->width && count <= mesh->width - first);
                    require(faces || !mesh->attributes.empty());
                    subsets.push_back({first, count, palette});
                    for (unsigned f = first_face; f < first_face + faces; ++f) {
                        require(face_group[f] == UINT32_MAX);
                        face_group[f] = group;
                    }
                    covered += faces;
                }
                require(covered == mesh->height);
                using Influences = std::vector<std::pair<unsigned, float>>;
                std::vector<Influences> influences(mesh->width);
                std::vector<unsigned> last_group(mesh->width, UINT32_MAX);
                unsigned bone_count = palette_size;
                const auto unpack_vertex = [&](unsigned v, unsigned group) {
                    const auto& subset = subsets[group];
                    require(v >= subset.first && v - subset.first < subset.count);
                    if (last_group[v] == group) return;
                    const auto* data = vb->pixels.data() + std::size_t(v) * mesh->stream_stride;
                    std::array<double, 6> weights{};
                    unsigned count = 0;
                    if (weight_element != UINT32_MAX) {
                        const auto type = layout[weight_element + 4];
                        auto [channels, n] = decode_vertex_element(type, data + offset(weight_element));
                        if (type == 4) std::swap(channels[0], channels[2]);
                        std::copy_n(channels.begin(), n, weights.begin());
                        count = n;
                    }
                    if (fifth_beta) {
                        require(count == 4 && layout[index_element + 4] == 0);
                        weights[count++] = decode_vertex_element(0, data + offset(index_element)).first[0];
                    }
                    // 固定功能格式省略最後一個權重，四個索引都有對應顯式權重時例外。
                    const bool implicit = !indexed || count < 4;
                    if (implicit) {
                        double last = 1;
                        for (unsigned i = 0; i < count; ++i) last -= weights[i];
                        weights[count++] = std::max(0.0, last);
                    }
                    std::array<unsigned, 6> slots{0, 1, 2, 3, 4, 5};
                    if (indexed) {
                        const auto type = layout[index_element + 4];
                        const auto* values = data + offset(index_element);
                        if (type == 4 || type == 5) {
                            std::copy_n(values, 4, slots.begin());
                            if (type == 4) std::swap(slots[0], slots[2]);
                        } else {
                            const auto [channels, n] = decode_vertex_element(type, values);
                            require(count <= n);
                            for (unsigned i = 0; i < count; ++i) {
                                if (weights[i] == 0) continue;
                                require(channels[i] >= 0 && channels[i] < palette_size && channels[i] == std::floor(channels[i]));
                                slots[i] = static_cast<unsigned>(channels[i]);
                            }
                        }
                    }
                    Influences decoded;
                    for (unsigned i = 0; i < count; ++i) {
                        require(std::isfinite(weights[i]) && weights[i] >= 0 && weights[i] <= 1);
                        if (weights[i] == 0) continue;
                        // 浮點正規化有時會在空的末槽剩下不到一個單精度單位。
                        const bool rounding = implicit && i + 1 == count &&
                            weights[i] <= std::numeric_limits<float>::epsilon() * 4;
                        if (slots[i] >= palette_size && rounding) continue;
                        require(slots[i] < palette_size);
                        const auto bone = static_cast<unsigned>(memory.load(GuestAddress{subset.palette + 4ULL * slots[i]}, 32));
                        if (bone == UINT32_MAX && rounding) continue;
                        require(bone < 65536);
                        bone_count = std::max(bone_count, bone + 1);
                        auto it = std::find_if(decoded.begin(), decoded.end(), [bone](auto item) { return item.first == bone; });
                        if (it == decoded.end()) decoded.emplace_back(bone, static_cast<float>(weights[i]));
                        else it->second += static_cast<float>(weights[i]);
                    }
                    std::sort(decoded.begin(), decoded.end());
                    if (last_group[v] == UINT32_MAX) influences[v] = std::move(decoded);
                    else require(influences[v] == decoded);
                    last_group[v] = group;
                };
                for (unsigned f = 0; f < mesh->height; ++f) {
                    for (unsigned c = 0; c < 3; ++c) unpack_vertex(indices[f * 3 + c], face_group[f]);
                }
                // 頂點範圍可能重疊。已被面引用的點使用該面的調色盤，未使用的點取涵蓋它的區段。
                std::set<unsigned> unused;
                for (unsigned v = 0; v < mesh->width; ++v)
                    if (last_group[v] == UINT32_MAX) unused.insert(unused.end(), v);
                for (unsigned g = 0; g < subsets.size() && !unused.empty(); ++g) {
                    const auto& subset = subsets[g];
                    auto it = unused.lower_bound(subset.first);
                    while (it != unused.end() && *it < subset.first + subset.count) {
                        unpack_vertex(*it, g);
                        it = unused.erase(it);
                    }
                }
                auto skin = make_skin(mesh->width, layout, bone_count);
                try {
                    for (unsigned v = 0; v < mesh->width; ++v)
                        for (auto [id, weight] : influences[v]) {
                            auto& bone = skin->skin->bones[id];
                            bone.vertices.push_back(v);
                            bone.weights.push_back(weight);
                        }
                    store_pointer(arg(3), skin->root);
                } catch (...) {
                    release(skin->root);
                    throw;
                }
