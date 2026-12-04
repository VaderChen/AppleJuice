#pragma once
// 同一個模板走訪負責接收客體記憶體、還原可鎖定的資料，以及依檔案格式輸出。
namespace x64arm::d3d9_xfile {
inline void xcheck(bool ok) {
    if (!ok)
        throw std::invalid_argument("X-file 資料與模板不符");
}
enum class ScalarKind { Uint, Sint, Float, Double, String };
struct Scalar {
    ScalarKind kind;
    unsigned width;
};
inline std::optional<Scalar> scalar_type(std::string_view s) {
    if (s == "DWORD")
        return Scalar{ScalarKind::Uint, 4};
    if (s == "WORD")
        return Scalar{ScalarKind::Uint, 2};
    if (s == "BYTE" || s == "UCHAR")
        return Scalar{ScalarKind::Uint, 1};
    if (s == "SDWORD")
        return Scalar{ScalarKind::Sint, 4};
    if (s == "SWORD")
        return Scalar{ScalarKind::Sint, 2};
    if (s == "CHAR")
        return Scalar{ScalarKind::Sint, 1};
    if (s == "FLOAT" || s == "float")
        return Scalar{ScalarKind::Float, 4};
    if (s == "DOUBLE" || s == "double")
        return Scalar{ScalarKind::Double, 8};
    if (s == "STRING" || s == "CSTRING" || s == "LPSTR")
        return Scalar{ScalarKind::String, 0};
    return {};
}
using MemberBoundary = std::function<void(const Member &, bool)>;
template <class Field, class Separator>
void visit_members(const Templates &templates, const Template &def, Field &field, Separator &separator,
                   unsigned depth = 0, const MemberBoundary *boundary = nullptr) {
    xcheck(depth < 128);
    std::map<std::string, std::uint64_t> integers;
    for (const auto &member : def.members) {
        if (boundary)
            (*boundary)(member, true);
        std::uint64_t count = 1;
        for (const auto &dim : member.dimensions) {
            std::uint64_t n{};
            if (dim.numeric) {
                xcheck(dim.number >= 0 && dim.number <= 16777216 && std::floor(dim.number) == dim.number);
                n = static_cast<unsigned>(dim.number);
            } else {
                const auto it = integers.find(dim.text);
                xcheck(it != integers.end());
                n = it->second;
            }
            xcheck(n <= 16777216 && (!n || count <= 16777216 / n));
            count *= n;
        }
        const auto scalar = scalar_type(member.type);
        const Template *nested = nullptr;
        if (!scalar) {
            const auto it = templates.find(member.type);
            xcheck(it != templates.end());
            nested = &it->second;
        }
        for (std::uint64_t i = 0; i < count; ++i) {
            if (scalar) {
                const auto value = field(*scalar);
                if (member.dimensions.empty() && (scalar->kind == ScalarKind::Uint || scalar->kind == ScalarKind::Sint))
                    integers[member.name] = value;
            } else
                visit_members(templates, *nested, field, separator, depth + 1);
            if (i + 1 < count)
                separator(',');
        }
        separator(';');
        if (boundary)
            (*boundary)(member, false);
    }
}
struct PayloadReader {
    std::span<const std::uint8_t> bytes;
    std::uint64_t number(unsigned n) {
        xcheck(n <= 8 && n <= bytes.size());
        std::uint64_t v = 0;
        for (unsigned i = 0; i < n; ++i)
            v |= std::uint64_t(bytes[i]) << (i * 8);
        bytes = bytes.subspan(n);
        return v;
    }
    std::string_view string() {
        const auto end = std::find(bytes.begin(), bytes.end(), 0);
        xcheck(end != bytes.end());
        const std::string_view value(reinterpret_cast<const char *>(bytes.data()),
                                     static_cast<std::size_t>(end - bytes.begin()));
        bytes = bytes.subspan(value.size() + 1);
        return value;
    }
};
inline void append_number(std::vector<std::uint8_t> &bytes, std::uint64_t value, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}
template <class ReadString>
std::vector<std::uint8_t> import_payload(const Templates &templates, const DataNode &node,
                                         std::span<const std::uint8_t> packed, unsigned ps, ReadString string) {
    PayloadReader in{packed};
    std::vector<std::uint8_t> result;
    auto field = [&](Scalar s) {
        auto n = in.number(s.width ? s.width : ps);
        if (s.kind == ScalarKind::String) {
            xcheck(n != 0);
            auto text = string(n);
            xcheck(result.size() + text.size() + 1 <= 512U * 1024U * 1024U);
            result.insert(result.end(), text.begin(), text.end());
            result.push_back(0);
        } else {
            xcheck(result.size() <= 512U * 1024U * 1024U - s.width);
            append_number(result, n, s.width);
        }
        return n;
    };
    auto skip = [](char) {};
    visit_members(templates, templates.at(node.type), field, skip);
    xcheck(in.bytes.empty());
    return result;
}
struct LockedPayload {
    std::vector<std::uint8_t> bytes;
    std::vector<std::pair<std::size_t, std::size_t>> strings;
    std::size_t packed_size{};
};
using PayloadMembers = std::map<std::string,std::pair<std::size_t,std::size_t>,std::less<>>;
inline LockedPayload export_payload(const Templates &templates, const DataNode &node, unsigned ps,
                                    PayloadMembers *members = nullptr) {
    PayloadReader in{node.bytes};
    LockedPayload result;
    std::vector<std::uint8_t> text;
    auto field = [&](Scalar s) -> std::uint64_t {
        xcheck(result.bytes.size() + text.size() <= 512U * 1024U * 1024U - (s.width ? s.width : ps));
        if (s.kind != ScalarKind::String) {
            auto n = in.number(s.width);
            append_number(result.bytes, n, s.width);
            return n;
        }
        const auto value = in.string();
        xcheck(result.bytes.size() + text.size() + ps + value.size() + 1 <= 512U * 1024U * 1024U);
        result.strings.emplace_back(result.bytes.size(), text.size());
        append_number(result.bytes, 0, ps);
        text.insert(text.end(), value.begin(), value.end());
        text.push_back(0);
        return 0;
    };
    auto skip = [](char) {};
    std::size_t start=0;
    const MemberBoundary boundary=[&](const Member &member,bool begin){
        if(begin)start=result.bytes.size();
        else members->try_emplace(member.name,start,result.bytes.size()-start);
    };
    visit_members(templates, templates.at(node.type), field, skip,0,members?&boundary:nullptr);
    xcheck(in.bytes.empty());
    result.packed_size = result.bytes.size();
    result.bytes.insert(result.bytes.end(), text.begin(), text.end());
    return result;
}
inline void write_payload(Writer &writer, const Templates &templates, const DataNode &node) {
    PayloadReader in{node.bytes};
    auto field = [&](Scalar s) -> std::uint64_t {
        if (s.kind == ScalarKind::String) {
            writer.string(in.string());
            return 0;
        }
        auto v = in.number(s.width);
        switch (s.kind) {
        case ScalarKind::Float:
            writer.real(std::bit_cast<float>(static_cast<std::uint32_t>(v)));
            break;
        case ScalarKind::Double:
            writer.real(std::bit_cast<double>(v));
            break;
        case ScalarKind::Sint: {
            const auto sign = std::uint64_t{1} << (s.width * 8 - 1);
            writer.signed_integer(static_cast<std::int32_t>((v ^ sign) - sign));
            break;
        }
        default:
            writer.integer(static_cast<unsigned>(v));
            break;
        }
        return v;
    };
    auto sep = [&](char c) { writer.punct(c); };
    visit_members(templates, templates.at(node.type), field, sep);
    xcheck(in.bytes.empty());
}
inline std::vector<std::uint8_t> save_document(const Document &doc, unsigned format,
                                               const std::set<std::string> *selected_templates = nullptr) {
    const bool wide = std::any_of(doc.templates.begin(), doc.templates.end(), [](const auto &entry) {
        return std::any_of(entry.second.members.begin(), entry.second.members.end(),
                           [](const auto &m) { return m.type == "DOUBLE" || m.type == "double"; });
    });
    Writer writer(format, wide);
    std::set<std::string> written, visiting;
    const auto definition = [&](auto &&self, const std::string &name, unsigned depth) -> void {
        if (written.contains(name))
            return;
        xcheck(depth < 128 && visiting.insert(name).second);
        const auto &def = doc.templates.at(name);
        for (const auto &m : def.members)
            if (!scalar_type(m.type)) {
                xcheck(doc.templates.contains(m.type));
                self(self, m.type, depth + 1);
            }
        std::string text = "template " + name + " { " + guid_string(def.id);
        for (const auto &m : def.members) {
            if (!m.dimensions.empty())
                text += " array";
            text += " " + m.type + " " + m.name;
            for (const auto &d : m.dimensions)
                text += "[" + (d.numeric ? std::to_string(static_cast<unsigned>(d.number)) : d.text) + "]";
            text += ";";
        }
        if (def.open)
            text += " [...]";
        else if (!def.children.empty()) {
            text += " [";
            bool first = true;
            for (const auto &c : def.children) {
                if (!first)
                    text += ",";
                text += c;
                first = false;
            }
            text += "]";
        }
        writer.templates(text + " }");
        visiting.erase(name);
        written.insert(name);
    };
    for (const auto &entry : doc.templates)
        if (!selected_templates || selected_templates->contains(entry.first))
            definition(definition, entry.first, 0);
    const auto node = [&](auto &&self, unsigned index, unsigned depth) -> void {
        xcheck(depth < 128 && index < doc.nodes.size());
        const auto &n = doc.nodes[index];
        if (!n.reference.empty()) {
            writer.punct('{');
            if (n.reference == "@guid")
                writer.guid(n.id);
            else
                writer.name(n.reference);
        } else {
            writer.name(n.type);
            if (!n.name.empty())
                writer.name(n.name);
            writer.punct('{');
            if (n.id != FileGuid{})
                writer.guid(n.id);
            write_payload(writer, doc.templates, n);
            for (auto child : n.children)
                self(self, child, depth + 1);
        }
        writer.end();
    };
    for (auto root : doc.roots)
        node(node, root, 0);
    return writer.finish();
}
} // namespace x64arm::d3d9_xfile
