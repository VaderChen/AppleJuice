    const bool pm_stream_handled = symbol == "D3DXCreatePMeshFromStream" || symbol == "PMesh.Save";
    if (pm_stream_handled) {
        const bool reading = symbol == "D3DXCreatePMeshFromStream";
        auto &ops = bridge.pm_streams;
        const auto stack = state.reg(Gpr::Rsp);
        auto it = std::find_if(ops.begin(), ops.end(), [&](const auto &entry) {
            return entry.second.thread == threads_.current && entry.second.stack == stack &&
                   entry.second.service.symbol == symbol;
        });
        const auto stream = arg(reading ? 0 : 1);
        constexpr unsigned capacity = 65536;
        if (it == ops.end()) {
            if (reading) {
                output(6);
                if (arg(3))
                    output(3);
                if (arg(4))
                    output(4);
                if (arg(5))
                    memory.store(GuestAddress{arg(5)}, 32, 0);
                (void)get(arg(2), Kind::Device);
            }
            require(stream);
            D3DXMeshStreamOperation new_op;
            new_op.service = service;
            new_op.thread = threads_.current;
            new_op.stack = stack;
            if (!reading) {
                auto mesh = get(arg(0), Kind::PMesh);
                new_op.bytes = d3d9_xfile::save_document(pm_document(mesh, arg(2), arg(3), u(4)), 0);
            }
            it = ops.emplace(++bridge.next_atlas_operation, std::move(new_op)).first;
            it->second.buffer = allocate_heap(memory, capacity + 4);
            require(it->second.buffer, out_of_memory);
        }
        auto &op = it->second;
        const auto count_at = op.buffer + capacity;
        if (op.returned) {
            op.returned = false;
            require(!(op.hr & 0x80000000U), op.hr);
            const auto count = static_cast<unsigned>(memory.load(GuestAddress{count_at}, 32));
            require(count <= op.requested, reading ? 0x8003001eU : 0x8003001dU);
            if (reading) {
                require(op.bytes.size() + count <= 512U * 1024U * 1024U, out_of_memory);
                const auto prior = op.bytes.size();
                op.bytes.resize(prior + count);
                if (count)
                    memory.read(GuestAddress{op.buffer}, std::span(op.bytes).subspan(prior));
                op.eof = !count || op.hr == 1;
            } else {
                require(count, 0x8003001dU);
                op.offset += count;
            }
        }
        if (reading ? !op.eof : op.offset < op.bytes.size()) {
            op.requested = reading
                               ? capacity
                               : static_cast<unsigned>(std::min<std::size_t>(capacity, op.bytes.size() - op.offset));
            if (!reading)
                memory.write(GuestAddress{op.buffer}, std::span(op.bytes).subspan(op.offset, op.requested));
            memory.store(GuestAddress{count_at}, 32, 0);
            const auto vtable = memory.load(GuestAddress{stream}, pb);
            const auto target = memory.load(GuestAddress{vtable + (reading ? 3 : 4) * ps}, pb);
            require(target);
            start_callbacks(state, memory, {{target, {stream, op.buffer, op.requested, count_at}}},
                            Continuation::D3DXProgressOperation, it->first);
            return std::nullopt;
        }
        if (reading) {
            // 回呼可重新進入客體並改變映射；在發布任一輸出前一起核對。
            for (unsigned i : {3U, 4U, 5U, 6U})
                if (arg(i))
                    memory.check(GuestAddress{arg(i)}, i == 5 ? 4 : ps, Access::Write);
            try {
                decode_pm(op.bytes, u(1), arg(2), arg(3), arg(4), arg(5), arg(6));
            } catch (const std::invalid_argument &) {
                throw Failure{0x88760b59U};
            }
        }
    }
