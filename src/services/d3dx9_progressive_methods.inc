    bool progressive_handled = false;
    if (mesh->progressive) {
        const bool sp = mesh->kind == Kind::SPMesh;
        auto &lod = *mesh->progressive;
        const auto &topology = *lod.topology;
        progressive_handled = true;
        const auto write_array = [&](unsigned parameter, const auto &values) {
            if (arg(parameter) && !values.empty())
                memory.write(GuestAddress{arg(parameter)},
                             std::span(reinterpret_cast<const std::uint8_t *>(values.data()),
                                       values.size() * sizeof(values[0])));
        };
        if (name == "GetMaxFaces")
            result = topology.face_counts[lod.first];
        else if (name == "GetMinFaces")
            result = topology.face_counts[lod.last];
        else if (name == "GetMaxVertices")
            result = topology.vertices(lod.first);
        else if (name == "GetMinVertices")
            result = topology.vertices(lod.last);
        else if (name == "SetNumFaces" || name == "SetNumVertices" || name == "ReduceFaces" ||
                 name == "ReduceVertices") {
            const auto level = topology.select(u(1), name.ends_with("Faces"), sp ? lod.level : lod.first, lod.last);
            if (lod.level != level)
                set_progressive_level(mesh, level);
        } else if (name == "GetVertexAttributeWeights" || name == "GetVertexWeights") {
            require(arg(1));
            if (name == "GetVertexWeights")
                write_array(1, lod.vertex_weights);
            else
                write_array(1, lod.weights);
        } else if (name == "GenerateVertexHistory") {
            require(arg(1));
            const auto count = topology.vertices(lod.first);
            std::vector<unsigned> history(topology.ancestor.begin(), topology.ancestor.begin() + count);
            for (unsigned v = 0; v < topology.vertices(lod.last); ++v)
                history[v] = v;
            write_array(1, history);
        } else if (name == "GetAdjacency") {
            require(arg(1));
            std::vector<unsigned> neighbors;
            topology.geometry(lod.level, &neighbors);
            neighbors.resize(std::size_t(topology.face_counts[lod.first]) * 3, UINT32_MAX);
            write_array(1, neighbors);
        } else if (name == "OptimizeBaseLOD") {
            require(!(u(1) & ~0x3f400000U));
            const auto current = topology.geometry(lod.level), full = topology.geometry(lod.first);
            std::vector<unsigned> neighbors;
            topology.geometry(lod.level, &neighbors);
            std::vector<unsigned> attrs;
            for (auto f : current.faces)
                attrs.push_back(topology.materials[f]);
            d3dx_mesh::Optimized optimized;
            const auto hr =
                d3dx_mesh::optimize(current.indices, mesh->width, neighbors, attrs, u(1) | 0x10000000U, optimized);
            require(!(hr & 0x80000000U), hr);
            // 只重排目前可見面的槽位，其餘層仍可使用原有的頂點收合紀錄。
            auto updated = std::make_shared<mesh_simplify::ProgressiveTopology>(topology);
            std::vector<unsigned> remap(full.faces.size()), full_index(topology.faces.size());
            std::iota(remap.begin(), remap.end(), 0U);
            for (unsigned i = 0; i < full.faces.size(); ++i)
                full_index[full.faces[i]] = i;
            for (unsigned i = 0; i < optimized.faces.size(); ++i) {
                const auto dest = current.faces[i], src = current.faces[optimized.faces[i]];
                updated->faces[dest] = topology.faces[src];
                updated->materials[dest] = topology.materials[src];
                remap[full_index[src]] = full_index[dest];
            }
            std::vector<unsigned> order(topology.faces.size());
            std::iota(order.begin(), order.end(), 0U);
            for (unsigned i = 0; i < current.faces.size(); ++i)
                order[current.faces[optimized.faces[i]]] = current.faces[i];
            for (unsigned i = 0; i < order.size(); ++i)
                for (unsigned k = 0; k < 3; ++k) {
                    const auto adjacent = topology.adjacency[i * 3 + k];
                    updated->adjacency[order[i] * 3 + k] = adjacent == UINT32_MAX ? UINT32_MAX : order[adjacent];
                }
            write_array(2, remap);
            auto previous = lod.topology;
            lod.topology = std::move(updated);
            try {
                set_progressive_level(mesh, lod.level);
            } catch (...) {
                lod.topology = std::move(previous);
                throw;
            }
        } else if (name == "TrimByFaces" || name == "TrimByVertices") {
            require(u(1) <= u(2));
            const bool faces = name == "TrimByFaces";
            require(u(1) >= (faces ? topology.face_counts[lod.last] : topology.vertices(lod.last)) &&
                    u(2) <= (faces ? topology.face_counts[lod.first] : topology.vertices(lod.first)));
            const auto first = topology.select(u(2), faces, lod.first, lod.last),
                       last = topology.select(u(1), faces, lod.first, lod.last);
            if (arg(3)) {
                const auto old = topology.geometry(lod.first), trimmed = topology.geometry(first);
                std::vector<unsigned> indices(topology.faces.size()), remap;
                for (unsigned i = 0; i < old.faces.size(); ++i)
                    indices[old.faces[i]] = i;
                for (auto i : trimmed.faces)
                    remap.push_back(indices[i]);
                write_array(3, remap);
            }
            if (arg(4)) {
                std::vector<unsigned> vertices(topology.vertices(first));
                std::iota(vertices.begin(), vertices.end(), 0U);
                write_array(4, vertices);
            }
            const auto level = std::clamp(lod.level, first, last);
            if (lod.level != level)
                set_progressive_level(mesh, level);
            lod.first = first;
            lod.last = last;
        } else
            progressive_handled = false;
    }
