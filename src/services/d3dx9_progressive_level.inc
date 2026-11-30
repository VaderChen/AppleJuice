    const auto set_progressive_level = [&](const std::shared_ptr<Object> &mesh, unsigned level) {
        auto &lod = *mesh->progressive;
        const auto &topology = *lod.topology;
        auto ib = get(mesh->index_buffer, Kind::IndexBuffer);
        require(!ib->mapped && !mesh->mapped && !get(mesh->vertex_buffer, Kind::VertexBuffer)->mapped);
        const auto geometry = topology.geometry(level);
        const auto face_count = topology.face_counts.at(level);
        require(geometry.faces.size() == face_count);
        const auto index_size = (mesh->flags & 1) ? 4U : 2U;
        std::vector<std::uint8_t> indices(geometry.indices.size() * index_size), attributes(geometry.faces.size() * 4);
        for (std::size_t i = 0; i < geometry.indices.size(); ++i) {
            const auto value = geometry.indices[i];
            if (index_size == 4)
                put(indices, i * 4, value);
            else {
                indices[i * 2] = static_cast<std::uint8_t>(value);
                indices[i * 2 + 1] = static_cast<std::uint8_t>(value >> 8);
            }
        }
        for (std::size_t i = 0; i < geometry.faces.size(); ++i)
            put(attributes, i * 4, topology.materials[geometry.faces[i]]);
        require(indices.size() <= ib->pixels.size());
        if (ib->lock_shadow)
            memory.write(GuestAddress{ib->lock_shadow}, indices);
        std::copy(indices.begin(), indices.end(), ib->pixels.begin());
        ++ib->content_generation;
        ib->upload_rename = true;
        ib->upload_begin = 0;
        ib->upload_end = static_cast<unsigned>(indices.size());
        mesh->pixels = std::move(attributes);
        mesh->attributes.clear();
        mesh->width = topology.vertices(level);
        mesh->height = face_count;
        lod.level = level;
    };
