    // 儲存介面與檔案資料各自持有引用。即使客體先釋放子介面，已加入的節點仍留在文件。
    const auto save_owner = kind == Kind::XSave ? object : get(object->parent, Kind::XSave);
    auto &doc = *save_owner->x_document;
    const bool root = kind == Kind::XSave;
    if (name == "GetFile" || name == "GetSave") {
        output(1);
        auto owner = bridge.objects.at(object->parent);
        store_pointer(arg(1), owner->root);
        hold(owner);
    } else if (name == "Save") {
        const auto bytes = d3d9_xfile::save_document(doc, save_owner->flags);
        save_bytes(save_owner->x_save_path, bytes);
    } else if (name == "AddDataObject" || name == "AddDataReference") {
        const bool reference = name == "AddDataReference";
        d3d9_xfile::DataNode node;
        if (reference) {
            require(!root && (arg(1) || arg(2)), bad_value);
            if (arg(2)) {
                memory.read(GuestAddress{arg(2)}, node.id);
                node.reference = "@guid";
            } else {
                node.reference = read_ansi(memory, arg(1));
                require(!node.reference.empty(), bad_value);
            }
        } else {
            if (arg(6))
                output(6);
            require(arg(1) && arg(4) <= 512U * 1024U * 1024U && (!arg(4) || arg(5)), bad_value);
            memory.read(GuestAddress{arg(1)}, node.type_id);
            const auto def = std::find_if(doc.templates.begin(), doc.templates.end(),
                                          [&](const auto &v) { return v.second.id == node.type_id; });
            require(def != doc.templates.end(), 0x88760386U);
            node.type = def->first;
            if (!root) {
                const auto &parent = doc.templates.at(doc.nodes.at(object->x_index).type);
                require(parent.open || parent.children.contains(node.type), 0x88760386U);
            }
            if (arg(2))
                node.name = read_ansi(memory, arg(2));
            if (arg(3))
                memory.read(GuestAddress{arg(3)}, node.id);
            const auto bytes = arg(4) ? read(arg(5), arg(4)) : std::vector<std::uint8_t>{};
            try {
                node.bytes = d3d9_xfile::import_payload(doc.templates, node, bytes, ps,
                                                        [&](auto ptr) { return read_ansi(memory, ptr); });
            } catch (const std::invalid_argument &) {
                throw Failure{bad_value};
            }
        }
        require(doc.nodes.size() < 1048576, bad_value);
        const auto index = static_cast<unsigned>(doc.nodes.size());
        doc.nodes.push_back(std::move(node));
        std::shared_ptr<Object> child;
        try {
            if (!reference && arg(6)) {
                child = create(Kind::XSaveData, save_owner->root);
                child->x_document = save_owner->x_document;
                child->x_index = index;
            }
            auto &children = root ? doc.roots : doc.nodes.at(object->x_index).children;
            children.push_back(index);
            try {
                if (child)
                    store_pointer(arg(6), child->root);
            } catch (...) {
                children.pop_back();
                throw;
            }
        } catch (...) {
            doc.nodes.pop_back();
            if (child)
                release(child->root);
            throw;
        }
    } else {
        const auto &node = doc.nodes.at(object->x_index);
        if (name == "GetName")
            xfile_name(node.name);
        else {
            require(arg(1), bad_value);
            memory.write(GuestAddress{arg(1)}, name == "GetId" ? node.id : node.type_id);
        }
    }
