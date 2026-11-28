// 表頭串接各路徑深度的樹根。所有連結、大小寫變體與列舉位置均保存在呼叫者的客體結構中。
struct PrefixTable {
    using Address = std::uint64_t;
    Splay tree;
    Address table;
    bool wide;

    unsigned link_offset() const { return (wide ? 3U : 2U) * tree.p; }
    Address links(Address e) const { return e + link_offset(); }
    Address entry(Address l) const { return l - link_offset(); }
    Address next(Address e) const { return tree.ld(e + tree.p); }
    void set_next(Address e, Address n) const { tree.st(e + tree.p, n); }
    Address variant(Address e) const { return tree.ld(e + 2 * tree.p); }
    void set_variant(Address e, Address n) const { tree.st(e + 2 * tree.p, n); }
    unsigned base_tag() const { return wide ? 0x800U : 0x200U; }
    unsigned tag(Address e) const { return static_cast<unsigned>(tree.m.load(GuestAddress{e}, 16)); }
    void set_tag(Address e, unsigned value) const { tree.m.store(GuestAddress{e}, 16, value); }
    unsigned depth(Address e) const { return static_cast<unsigned>(tree.m.load(GuestAddress{e + 2}, 16)); }
    std::u16string text(Address descriptor) const {
        const auto header = read_counted_header(tree.m, descriptor, tree.p == 4);
        if (wide)
            return read_counted_wide(tree.m, header);
        const auto narrow = read_counted_narrow(tree.m, header);
        std::u16string result;
        result.reserve(narrow.size());
        bool trail = false;
        for (char byte : narrow) {
            const auto c = static_cast<unsigned char>(byte);
            // 雙位元組尾碼 0x5c 是字元的一部分，只有獨立的反斜線才分隔路徑。
            result.push_back(trail && c == '\\' ? 0x15c : c);
            trail = !trail && ansi_lead_byte(c);
        }
        return result;
    }
    std::u16string name(Address e) const { return text(tree.ld(links(e) + 3 * tree.p)); }
    static unsigned path_depth(std::u16string_view s) {
        unsigned count = 1;
        for (std::size_t i = 1; i < s.size(); ++i)
            if (s[i - 1] == u'\\')
                ++count;
        return count;
    }
    unsigned rank(char16_t c, bool fold) const {
        if (c == u'\\')
            return 0;
        if (!wide)
            return 1U + (c & 255U);
        return 1U + (fold ? unicode_case_unit(c, true) : c);
    }
    int compare(std::u16string_view a, std::u16string_view b, unsigned sensitive) const {
        const auto common = std::min(a.size(), b.size());
        for (std::size_t i = 0; i < common; ++i) {
            if (a[i] == b[i])
                continue;
            auto x = rank(a[i], i >= sensitive), y = rank(b[i], i >= sensitive);
            if (x != y)
                return x < y ? -1 : 1;
        }
        return a.size() < b.size() ? -1 : a.size() > b.size() ? 1 : 0;
    }
    Address group_before(unsigned length, Address prev) const {
        while (next(prev) != table && depth(next(prev)) > length)
            prev = next(prev);
        return prev;
    }
    void init() const {
        tree.m.store(GuestAddress{table}, 32, base_tag());
        set_next(table, table);
        if (wide)
            set_variant(table, 0);
    }
    void install_root(Address prev, Address old, Address root, Address following) const {
        set_next(prev, root ? root : following);
        if (old && old != root) {
            set_tag(old, base_tag() + 2);
            set_next(old, 0);
        }
        if (root) {
            set_tag(root, base_tag() + 1);
            set_next(root, following);
        }
    }
    void promote(Address prev, Address e) const {
        const auto old = next(prev);
        if (old == e)
            return;
        const auto following = next(old);
        tree.splay(links(e));
        install_root(prev, old, e, following);
    }
    bool insert(Address descriptor, Address fresh) const {
        const auto key = text(descriptor);
        const auto length = path_depth(key);
        const auto prev = group_before(length, table), group = next(prev);
        const bool same_group = group != table && depth(group) == length;
        Address parent = 0, same = 0;
        bool right = false;
        for (Address at = same_group ? links(group) : 0; at;) {
            parent = at;
            const int order = compare(key, name(entry(at)), 0);
            if (order == 0) {
                if (!wide)
                    return false;
                same = entry(at);
                auto e = same;
                do {
                    if (name(e) == key)
                        return false;
                    e = variant(e);
                } while (e != same);
                break;
            }
            right = order > 0;
            at = right ? tree.right(at) : tree.left(at);
        }
        const auto node = links(fresh);
        tree.set_parent(node, node);
        tree.set_left(node, 0);
        tree.set_right(node, 0);
        tree.st(node + 3 * tree.p, descriptor);
        tree.m.store(GuestAddress{fresh + 2}, 16, length);
        set_next(fresh, 0);
        if (wide)
            set_variant(fresh, fresh);
        if (same) {
            set_variant(fresh, variant(same));
            set_variant(same, fresh);
            set_tag(fresh, base_tag() + 3);
        } else if (!parent) {
            install_root(prev, 0, fresh, group);
        } else {
            tree.set_parent(node, parent);
            if (right)
                tree.set_right(parent, node);
            else
                tree.set_left(parent, node);
            set_tag(fresh, base_tag() + 2);
            promote(prev, entry(parent));
        }
        return true;
    }
    Address find(Address descriptor, unsigned sensitive) const {
        const auto full = text(descriptor);
        const std::u16string_view path = full;
        auto length = path.size();
        auto level = path_depth(path);
        Address prev = table;
        for (;;) {
            if (length == path.size() || path[length] == u'\\' || (length == 1 && path[0] == u'\\')) {
                prev = group_before(level, prev);
                const auto root = next(prev);
                if (root == table)
                    return 0;
                if (depth(root) == level) {
                    const auto key = path.substr(0, length);
                    auto node = links(root);
                    while (node) {
                        const auto current = entry(node);
                        const auto order = compare(key, name(current), 0);
                        if (order) {
                            node = order < 0 ? tree.left(node) : tree.right(node);
                            continue;
                        }
                        if (!wide || !sensitive) {
                            promote(prev, current);
                            return current;
                        }
                        auto e = current;
                        do {
                            if (!compare(key, name(e), sensitive))
                                return e;
                            e = variant(e);
                        } while (e != current);
                        break;
                    }
                }
            }
            if (!length)
                break;
            --length;
            if (length && path[length - 1] == u'\\')
                --level;
        }
        return 0;
    }
    void remove(Address e) const {
        if (wide)
            set_variant(table, 0);
        if (wide && tag(e) == base_tag() + 3) {
            auto tail = variant(e);
            while (variant(tail) != e)
                tail = variant(tail);
            set_variant(tail, variant(e));
            return;
        }
        const auto prev = group_before(depth(e), table), old = next(prev);
        if (old == table || depth(old) != depth(e))
            return;
        promote(prev, e);
        const auto following = next(e), node = links(e);
        if (wide && variant(e) != e) {
            auto replacement = variant(e);
            while (variant(replacement) != e)
                replacement = variant(replacement);
            set_variant(replacement, variant(e));
            const auto target = links(replacement), left = tree.left(node), right = tree.right(node);
            tree.set_parent(target, target);
            tree.set_left(target, left);
            tree.set_right(target, right);
            if (left)
                tree.set_parent(left, target);
            if (right)
                tree.set_parent(right, target);
            install_root(prev, e, replacement, following);
        } else {
            auto [root, touched] = tree.remove(node, node);
            if (touched)
                root = tree.splay(touched);
            install_root(prev, e, root ? entry(root) : 0, following);
        }
    }
    Address enumerate(bool restart) const {
        const auto last = variant(table);
        Address group = next(table), result = 0;
        if (!restart && last) {
            const auto peer = variant(last);
            if (tag(peer) == base_tag() + 3)
                result = peer;
            else {
                const auto successor = tree.real_successor(links(peer));
                if (successor)
                    result = entry(successor);
                else {
                    auto l = links(peer);
                    while (!tree.root(l))
                        l = tree.parent(l);
                    group = next(entry(l));
                }
            }
        }
        if (!result && group != table)
            result = entry(tree.leftmost(links(group)));
        if (result)
            set_variant(table, result);
        return result;
    }
};
