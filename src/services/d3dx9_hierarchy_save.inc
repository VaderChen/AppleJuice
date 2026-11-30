    const bool hierarchy_save_handled =
        symbol == "D3DXSaveMeshHierarchyToFileA" || symbol == "D3DXSaveMeshHierarchyToFileW";
    if (hierarchy_save_handled) {
        mesh_handled = true;
        require(arg(0) && arg(2) && u(1) <= 3);
        auto &operations = bridge.hierarchy_operations;
        auto it = std::find_if(operations.begin(), operations.end(), [&](const auto &entry) {
            const auto &op = entry.second;
            return op.service.symbol == service.symbol && op.stack == state.reg(Gpr::Rsp) &&
                   op.thread == threads_.current;
        });
        if (it == operations.end()) {
            D3DXHierarchyOperation op;
            op.id = ++bridge.next_atlas_operation;
            op.service = service;
            op.thread = threads_.current;
            op.stack = state.reg(Gpr::Rsp);
            it = operations.emplace(op.id, std::move(op)).first;
        }
        auto &work = it->second;
        if (work.returned) {
            work.returned = false;
            require(!(work.callback_result & 0x80000000U), work.callback_result);
        }
        const auto saver = arg(4);
        const auto pointer = [&](std::uint64_t at) { return memory.load(GuestAddress{at}, pb); };
        const auto callback = [&](unsigned slot, std::vector<std::uint64_t> args) {
            const auto target = pointer(pointer(saver) + slot * ps);
            require(target);
            args.insert(args.begin(), saver);
            return GuestCallback{target, std::move(args)};
        };
        const auto owned = [&](Kind kind, std::uint64_t parent) {
            auto obj = create(kind, parent);
            try {
                work.owned.push_back(obj->root);
            } catch (...) {
                release(obj->root);
                throw;
            }
            return obj;
        };
        if (work.phase == 0) {
            auto file = owned(Kind::XFile, 0);
            file->x_templates = std::make_shared<d3d9_xfile::Templates>(d3d9_xfile::hierarchy_templates());
            ++work.phase;
            if (saver) {
                start_callbacks(state, memory, {callback(4, {file->root})}, Continuation::D3DXProgressOperation,
                                work.id);
                return std::nullopt;
            }
        }
        if (work.phase == 1) {
            auto save = owned(Kind::XSave, work.owned[0]);
            save->flags = u(1);
            const auto path = symbol.ends_with('W') ? utf16_to_utf8(read_utf16(memory, GuestAddress{arg(0)}))
                                                    : ansi_to_utf8(read_ansi(memory, arg(0)));
            require(!path.empty());
            save->x_save_path = d3dx_path(path);
            save->x_document = std::make_shared<d3d9_xfile::Document>();
            save->x_document->templates = *get(work.owned[0], Kind::XFile)->x_templates;
            ++work.phase;
            if (saver) {
                start_callbacks(state, memory, {callback(5, {save->root})}, Continuation::D3DXProgressOperation,
                                work.id);
                return std::nullopt;
            }
        }
        auto save = get(work.owned[1], Kind::XSave);
        if (work.phase == 2) {
            ++work.phase;
            if (saver) {
                start_callbacks(state, memory, {callback(2, {save->root})}, Continuation::D3DXProgressOperation,
                                work.id);
                return std::nullopt;
            }
        }
        if (work.phase == 3) {
            auto &doc = *save->x_document;
            const auto add = [&](unsigned parent, std::string type, std::string name = {},
                                 std::vector<std::uint8_t> bytes = {}) {
                require(doc.nodes.size() < 1048576);
                d3d9_xfile::DataNode node;
                node.type = std::move(type);
                node.name = std::move(name);
                node.bytes = std::move(bytes);
                node.type_id = doc.templates.at(node.type).id;
                const auto index = static_cast<unsigned>(doc.nodes.size());
                doc.nodes.push_back(std::move(node));
                (parent == UINT32_MAX ? doc.roots : doc.nodes[parent].children).push_back(index);
                return index;
            };
            const auto child_callback = [&](unsigned slot, std::uint64_t guest, unsigned index) {
                if (!saver)
                    return;
                auto child = owned(Kind::XSaveData, save->root);
                child->x_document = save->x_document;
                child->x_index = index;
                work.save_callbacks.push_back(callback(slot, {guest, save->root, child->root}));
            };
            const auto label = [&](std::uint64_t object) {
                const auto at = pointer(object);
                return at ? read_ansi(memory, at) : std::string{};
            };
            const auto number = [](auto &bytes, std::uint64_t value, unsigned width = 4) {
                d3d9_xfile::append_number(bytes, value, width);
            };
            std::set<std::uint64_t> frames, containers;
            const auto frame_tree = [&](auto &&self, std::uint64_t address, unsigned parent, unsigned depth) -> void {
                require(depth < 128);
                for (; address; address = pointer(address + 64 + 2 * ps)) {
                    require(frames.insert(address).second && frames.size() <= 65536);
                    const auto frame = add(parent, "Frame", label(address));
                    add(frame, "FrameTransformMatrix", {}, read(address + ps, 64));
                    for (auto container = pointer(address + 64 + ps); container;
                         container = pointer(container + 8 * ps)) {
                        require(containers.insert(container).second && containers.size() <= 1048576);
                        const auto kind = memory.load(GuestAddress{container + ps}, 32);
                        require(kind>=1 && kind<=3);
                        auto mesh=get(pointer(container+2*ps),kind==3?Kind::PatchMesh:kind==2?Kind::PMesh:Kind::Mesh);
                        const auto materials=pointer(container+3*ps),effects=pointer(container+4*ps);
                        const auto material_count=static_cast<unsigned>(memory.load(GuestAddress{container+5*ps},32));
                        d3d9_xfile::Document geometry;
                        std::vector<unsigned> file_vertices;
                        if(kind==2)geometry=pm_document(mesh,materials,effects,material_count,&file_vertices);
                        else{
                            d3d9_xfile::Writer writer(1);
                            serialize_mesh(writer,mesh,{},materials,effects,material_count);
                            geometry=d3d9_xfile::DocumentParser(writer.finish(),doc.templates).parse();
                        }
                        require(geometry.roots.size() == 1 && geometry.nodes.size() <= 1048576 - doc.nodes.size());
                        doc.templates.insert(geometry.templates.begin(), geometry.templates.end());
                        const auto base = static_cast<unsigned>(doc.nodes.size()), index = base + geometry.roots[0];
                        for (auto &node : geometry.nodes) {
                            for (auto &child : node.children)
                                child += base;
                            doc.nodes.push_back(std::move(node));
                        }
                        doc.nodes[index].name = label(container);
                        doc.nodes[frame].children.push_back(index);
                        if (const auto skin_ptr = pointer(container + 7 * ps)) {
                            const auto skin = get(skin_ptr, Kind::Skin)->skin;
                            require(skin && skin->vertices == mesh->width && skin->bones.size() <= 65535);
                            const auto influences = skin->influences();
                            std::size_t per_vertex = 0, per_face = 0;
                            for (const auto &v : influences)
                                per_vertex = std::max(per_vertex, v.size());
                            const auto ix = mesh_indices(*mesh);
                            const unsigned controls = mesh->patch ? mesh->patch->controls : 3;
                            for (std::size_t start = 0; start < ix.size(); start += controls) {
                                std::set<unsigned> bones;
                                for (auto id : std::span(ix).subspan(start, controls))
                                    for (auto [b, w] : influences[id]) {
                                        (void)w;
                                        bones.insert(b);
                                    }
                                per_face = std::max(per_face, bones.size());
                            }
                            std::vector<std::uint8_t> header;
                            number(header, per_vertex, 2);
                            number(header, per_face, 2);
                            number(header, skin->bones.size(), 2);
                            add(index, "XSkinMeshHeader", {}, std::move(header));
                            std::vector<std::vector<unsigned>> copies;
                            if(!file_vertices.empty()){
                                copies.resize(mesh->width);
                                for(unsigned v=0;v<file_vertices.size();++v)copies.at(file_vertices[v]).push_back(v);
                            }
                            for (const auto &bone : skin->bones) {
                                std::vector<std::uint8_t> bytes(bone.name.begin(), bone.name.end());
                                bytes.push_back(0);
                                if(copies.empty()){
                                    number(bytes,bone.vertices.size());
                                    for(auto v:bone.vertices)number(bytes,v);
                                    for(auto w:bone.weights)number(bytes,bits(w));
                                }else{
                                    std::vector<unsigned> vertices;std::vector<float> weights;
                                    for(std::size_t i=0;i<bone.vertices.size();++i){
                                        for(auto v:copies.at(bone.vertices[i])){
                                            vertices.push_back(v);weights.push_back(bone.weights[i]);
                                        }
                                    }
                                    number(bytes,vertices.size());for(auto v:vertices)number(bytes,v);
                                    for(auto w:weights)number(bytes,bits(w));
                                }
                                for (float v : bone.offset)
                                    number(bytes, bits(v));
                                add(index, "SkinWeights", {}, std::move(bytes));
                            }
                        }
                        child_callback(1, container, index);
                    }
                    child_callback(0, address, frame);
                    if (auto child = pointer(address + 64 + 3 * ps))
                        self(self, child, frame, depth + 1);
                }
            };
            frame_tree(frame_tree, arg(2), UINT32_MAX, 0);
            if (arg(3)) {
                const auto ctrl = get(arg(3), Kind::AnimController)->animation_controller;
                require(ctrl != nullptr);
                // .x 全檔只有一個整數時基。不同動畫集按各自的每秒 tick 數換算時間。
                const auto first = std::find_if(ctrl->sets.begin(), ctrl->sets.end(), [&](auto handle) {
                    return bridge.objects.at(handle)->kind != Kind::CompressedSet;
                });
                if (first != ctrl->sets.end()) {
                    const auto ticks = bridge.objects.at(*first)->animation_set->ticks;
                    require(std::isfinite(ticks) && ticks > 0);
                    const auto rate = std::clamp(std::round(ticks), 1., double(UINT32_MAX));
                    std::vector<std::uint8_t> clock;
                    number(clock, static_cast<unsigned>(rate));
                    add(UINT32_MAX, "AnimTicksPerSecond", {}, std::move(clock));
                    for (auto handle : ctrl->sets) {
                        const auto object = bridge.objects.at(handle);
                        if (object->kind == Kind::CompressedSet)
                            continue;
                        const auto set = object->animation_set;
                        require(set && set->ticks > 0);
                        const auto index = add(UINT32_MAX, "AnimationSet", set->name);
                        for (const auto &track : set->animations) {
                            const auto anim = add(index, "Animation");
                            d3d9_xfile::DataNode ref;
                            ref.reference = track.name;
                            require(!ref.reference.empty());
                            doc.nodes[anim].children.push_back(static_cast<unsigned>(doc.nodes.size()));
                            doc.nodes.push_back(std::move(ref));
                            for (unsigned ch = 0; ch < 3; ++ch) {
                                const auto &keys = track.keys[ch];
                                if (keys.empty())
                                    continue;
                                std::vector<std::uint8_t> data;
                                number(data, ch == 0 ? 1U : ch == 1 ? 0U : 2U);
                                number(data, keys.size());
                                for (const auto &key : keys) {
                                    const auto time = std::round(key.time * rate / set->ticks);
                                    require(time >= 0 && time <= UINT32_MAX);
                                    number(data, static_cast<unsigned>(time));
                                    number(data, ch == 1 ? 4 : 3);
                                    if (ch == 1)
                                        number(data, bits(key.value[3]));
                                    for (unsigned c = 0; c < 3; ++c)
                                        number(data, bits(ch == 1 ? -key.value[c] : key.value[c]));
                                }
                                add(anim, "AnimationKey", {}, std::move(data));
                            }
                        }
                    }
                }
            }
            if (saver)
                work.save_callbacks.push_back(callback(3, {save->root}));
            ++work.phase;
        }
        if (work.index < work.save_callbacks.size()) {
            auto cb = std::move(work.save_callbacks[work.index++]);
            start_callbacks(state, memory, {std::move(cb)}, Continuation::D3DXProgressOperation, work.id);
            return std::nullopt;
        }
        save_bytes(save->x_save_path, d3d9_xfile::save_document(*save->x_document, save->flags));
    }
