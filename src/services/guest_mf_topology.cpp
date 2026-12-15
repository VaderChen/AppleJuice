// 透過標準 MF 介面協商拓撲；解碼器的配置及樣本處理沿用既有 MFT。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <mstcpip.h>
#include <mswsock.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mftransform.h>
#include <propsys.h>
#include <algorithm>
#include "guest_mf_com.hpp"

namespace {
using namespace guest_mf;
constexpr GUID topology_hardware_mode{0xd2d362fd,0x4e4f,0x4191,{0xa5,0x79,0xc6,0x18,0xb6,0x67,0x06,0xaf}};
constexpr GUID enumerate_source_types{0x6248c36d,0x5d0b,0x4f40,{0xa0,0xbb,0xb0,0xb3,0x05,0xf7,0x76,0x98}};

template<class T> class Array {
    T *items_{};
    size_t count_{};
public:
    Array() = default;
    Array(const Array&) = delete;
    Array& operator=(const Array&) = delete;
    ~Array() {
        if (!items_) return;
        for (size_t i = 0; i < count_; ++i) items_[i].~T();
        HeapFree(GetProcessHeap(), 0, items_);
    }
    bool allocate(size_t count) {
        if (count > SIZE_MAX / sizeof(T)) return false;
        if (!count) return true;
        items_ = static_cast<T *>(HeapAlloc(GetProcessHeap(), 0, count * sizeof(T)));
        if (!items_) return false;
        count_ = count;
        for (size_t i = 0; i < count_; ++i) new(items_ + i) T{};
        return true;
    }
    T& operator[](size_t index) { return items_[index]; }
    T *begin() { return items_; }
    T *end() { return items_ + count_; }
};

template<class T> HRESULT node_object(IMFTopologyNode *node, Ref<T>& out) {
    Ref<IUnknown> object;
    const HRESULT hr = node->GetObject(object.put());
    return FAILED(hr) ? hr : out.query(object.get());
}

HRESULT source_handler(IMFTopologyNode *node, IMFMediaTypeHandler **out) {
    Ref<IMFStreamDescriptor> descriptor;
    const HRESULT hr = node->GetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, __uuidof(IMFStreamDescriptor),
                                         reinterpret_cast<void **>(descriptor.put()));
    return FAILED(hr) ? hr : descriptor->GetMediaTypeHandler(out);
}

HRESULT sink_handler(IMFTopologyNode *node, IMFMediaTypeHandler **out) {
    Ref<IUnknown> object;
    HRESULT hr = node->GetObject(object.put());
    if (FAILED(hr)) return hr;
    Ref<IMFStreamSink> sink;
    hr = sink.query(object.get());
    if (SUCCEEDED(hr)) return sink->GetMediaTypeHandler(out);
    Ref<IMFActivate> activation;
    if (SUCCEEDED(activation.query(object.get()))) return MF_E_TOPO_SINK_ACTIVATES_UNSUPPORTED;
    return hr;
}

HRESULT transform_id(IMFTransform *transform, DWORD index, bool output, DWORD& id) {
    DWORD inputs = 0, outputs = 0;
    HRESULT hr = transform->GetStreamCount(&inputs, &outputs);
    if (FAILED(hr)) return hr;
    if (index >= (output ? outputs : inputs)) return MF_E_INVALIDSTREAMNUMBER;
    Array<DWORD> in_ids, out_ids;
    if (!in_ids.allocate(inputs) || !out_ids.allocate(outputs)) return E_OUTOFMEMORY;
    hr = transform->GetStreamIDs(inputs, in_ids.begin(), outputs, out_ids.begin());
    if (hr == E_NOTIMPL) id = index;
    else if (SUCCEEDED(hr)) id = output ? out_ids[index] : in_ids[index];
    return hr == E_NOTIMPL ? S_OK : hr;
}

HRESULT tee_type(IMFTopologyNode *node, IMFMediaType **out) {
    if (SUCCEEDED(node->GetInputPrefType(0, out))) return S_OK;
    UINT32 primary = 0;
    node->GetUINT32(MF_TOPONODE_PRIMARYOUTPUT, &primary);
    return node->GetOutputPrefType(primary, out);
}

bool equal_types(IMFMediaType *left, IMFMediaType *right) {
    if (left == right) return true;
    if (!left || !right) return false;
    DWORD flags = 0;
    return left->IsEqual(right, &flags) == S_OK;
}

struct Port {
    Ref<IMFMediaTypeHandler> handler;
    Ref<IMFTransform> transform;
    IMFTopologyNode *node{};
    MF_TOPOLOGY_TYPE kind{};
    DWORD index{}, id{};
    bool output{};

    HRESULT initialize(IMFTopologyNode *target, MF_TOPOLOGY_TYPE type, DWORD slot, bool is_output) {
        node = target;
        kind = type;
        index = slot;
        output = is_output;
        if (kind == MF_TOPOLOGY_TRANSFORM_NODE) {
            const HRESULT hr = node_object(node, transform);
            return FAILED(hr) ? hr : transform_id(transform.get(), index, output, id);
        }
        if (kind == MF_TOPOLOGY_TEE_NODE) return S_OK;
        if (index || output != (kind == MF_TOPOLOGY_SOURCESTREAM_NODE)) return MF_E_INVALIDSTREAMNUMBER;
        return output ? source_handler(node, handler.put()) : sink_handler(node, handler.put());
    }

    HRESULT current(IMFMediaType **out) const {
        if (handler) return handler->GetCurrentMediaType(out);
        if (transform) return output ? transform->GetOutputCurrentType(id, out) : transform->GetInputCurrentType(id, out);
        return tee_type(node, out);
    }

    HRESULT available(DWORD candidate, IMFMediaType **out) const {
        if (handler) return handler->GetMediaTypeByIndex(candidate, out);
        if (transform) return output ? transform->GetOutputAvailableType(id, candidate, out) :
            transform->GetInputAvailableType(id, candidate, out);
        return MF_E_NO_MORE_TYPES;
    }

    HRESULT test(IMFMediaType *type) const {
        if (handler) return handler->IsMediaTypeSupported(type, nullptr);
        if (transform) return output ? transform->SetOutputType(id, type, MFT_SET_TYPE_TEST_ONLY) :
            transform->SetInputType(id, type, MFT_SET_TYPE_TEST_ONLY);
        return S_OK;
    }

    HRESULT identity(Ref<IUnknown>& out) const {
        if (handler) return out.query(handler.get());
        if (transform) return out.query(transform.get());
        return E_NOINTERFACE;
    }
};

class TypeChanges {
    struct Change {
        Change *next{};
        Ref<IMFMediaTypeHandler> handler;
        Ref<IMFTransform> transform;
        Ref<IUnknown> identity;
        Ref<IMFMediaType> previous, selected;
        DWORD id{};
        bool output{}, applied{};

        HRESULT apply(IMFMediaType *type) const {
            if (handler) return handler->SetCurrentMediaType(type);
            return output ? transform->SetOutputType(id, type, 0) : transform->SetInputType(id, type, 0);
        }
    };

    Change *head_{};
    Array<Ref<IUnknown>> active_;
    WORD active_count_{};
    bool committed_{};

public:
    ~TypeChanges() {
        while (head_) {
            auto *change = head_;
            head_ = head_->next;
            if (!committed_ && change->applied)
                change->apply(change->previous.get());
            change->~Change();
            HeapFree(GetProcessHeap(), 0, change);
        }
    }

    HRESULT protect(IMFTopology *topology) {
        if (!topology) return S_OK;
        HRESULT hr = topology->GetNodeCount(&active_count_);
        if (FAILED(hr)) return hr;
        if (!active_.allocate(active_count_)) return E_OUTOFMEMORY;
        for (WORD i = 0; i < active_count_; ++i) {
            Ref<IMFTopologyNode> node;
            MF_TOPOLOGY_TYPE kind;
            hr = topology->GetNode(i, node.put());
            if (SUCCEEDED(hr)) hr = node->GetNodeType(&kind);
            if (FAILED(hr)) return hr;
            if (kind == MF_TOPOLOGY_TEE_NODE) continue;
            // 目前拓撲中已使用的 handler 與 MFT 都必須保持既有設定。
            if (kind == MF_TOPOLOGY_TRANSFORM_NODE) {
                Ref<IUnknown> object;
                hr = node->GetObject(object.put());
                if (SUCCEEDED(hr)) hr = active_[i].query(object.get());
            } else {
                Ref<IMFMediaTypeHandler> handler;
                hr = kind == MF_TOPOLOGY_SOURCESTREAM_NODE ? source_handler(node.get(), handler.put()) :
                    sink_handler(node.get(), handler.put());
                if (SUCCEEDED(hr)) hr = active_[i].query(handler.get());
            }
            if (FAILED(hr)) return hr;
        }
        return S_OK;
    }

    HRESULT select(const Port& port, IMFMediaType *selected) {
        if (!port.handler && !port.transform)
            return port.output ? port.node->SetOutputPrefType(port.index, selected) :
                port.node->SetInputPrefType(port.index, selected);
        Ref<IMFMediaType> previous;
        const HRESULT current = port.current(previous.put());
        if (SUCCEEDED(current) && equal_types(previous.get(), selected)) return S_OK;
        if (FAILED(current) && current != MF_E_NOT_INITIALIZED && current != MF_E_TRANSFORM_TYPE_NOT_SET &&
            current != MF_E_NOT_FOUND) return current;
        Ref<IUnknown> identity;
        HRESULT hr = port.identity(identity);
        if (FAILED(hr)) return hr;
        for (WORD i = 0; i < active_count_; ++i) {
            if (active_[i].get() == identity.get()) return MF_E_INVALIDREQUEST;
        }
        for (auto *existing = head_; existing; existing = existing->next) {
            if (existing->identity.get() == identity.get() &&
                ((existing->handler && port.handler) ||
                 (existing->transform && port.transform && existing->id == port.id && existing->output == port.output)))
                return equal_types(existing->selected.get(), selected) ? S_OK : MF_E_INVALIDMEDIATYPE;
        }
        auto *change = make<Change>();
        if (!change) return E_OUTOFMEMORY;
        change->handler.reset(port.handler.get());
        change->transform.reset(port.transform.get());
        change->identity.reset(identity.get());
        change->previous.reset(previous.get());
        change->selected.reset(selected);
        change->id = port.id;
        change->output = port.output;
        change->next = head_;
        head_ = change;
        if (port.transform) {
            hr = change->apply(selected);
            if (SUCCEEDED(hr)) change->applied = true;
            return hr;
        }
        return S_OK;
    }

    HRESULT commit() {
        for (auto *change = head_; change; change = change->next) {
            if (change->applied) continue;
            const HRESULT hr = change->apply(change->selected.get());
            if (FAILED(hr)) return hr;
            change->applied = true;
        }
        committed_ = true;
        return S_OK;
    }
};

struct Node {
    Ref<IMFTopologyNode> object;
    MF_TOPOLOGY_TYPE kind{};
    DWORD connections{}, incoming{};
};

struct NodeIndex {
    TOPOID id{};
    WORD index{};
};

struct Link {
    WORD target{};
    DWORD input{};
    bool connected{};
};

class Graph {
    Array<Node> nodes_;
    Array<NodeIndex> indices_;
    Array<Link> links_;
    Array<size_t> offsets_;
    Array<WORD> order_;
    WORD count_{};

public:
    WORD count() const { return count_; }
    WORD ordered(WORD index) { return order_[index]; }
    Node& node(WORD index) { return nodes_[index]; }
    Link& link(WORD index, DWORD output) { return links_[offsets_[index] + output]; }

    HRESULT initialize(IMFTopology *topology) {
        HRESULT hr = topology->GetNodeCount(&count_);
        if (FAILED(hr)) return hr;
        if (!count_) return MF_E_TOPO_UNSUPPORTED;
        if (!nodes_.allocate(count_) || !indices_.allocate(count_) || !offsets_.allocate(count_) ||
            !order_.allocate(count_)) return E_OUTOFMEMORY;
        size_t slots = 0;
        for (WORD i = 0; i < count_; ++i) {
            auto& node = nodes_[i];
            hr = topology->GetNode(i, node.object.put());
            if (SUCCEEDED(hr)) hr = node.object->GetNodeType(&node.kind);
            if (SUCCEEDED(hr)) hr = node.object->GetTopoNodeID(&indices_[i].id);
            if (SUCCEEDED(hr)) hr = node.object->GetOutputCount(&node.connections);
            if (FAILED(hr)) return hr;
            indices_[i].index = i;
            offsets_[i] = slots;
            if (node.connections > SIZE_MAX - slots) return E_OUTOFMEMORY;
            slots += node.connections;
        }
        const auto less = [](const NodeIndex& a, const NodeIndex& b) { return a.id < b.id; };
        std::sort(indices_.begin(), indices_.end(), less);
        if (std::adjacent_find(indices_.begin(), indices_.end(),
                              [](const auto& a, const auto& b) { return a.id == b.id; }) != indices_.end())
            return MF_E_TOPO_UNSUPPORTED;
        if (!links_.allocate(slots)) return E_OUTOFMEMORY;
        for (WORD i = 0; i < count_; ++i) {
            auto& node = nodes_[i];
            for (DWORD output = 0; output < node.connections; ++output) {
                auto& edge = link(i, output);
                Ref<IMFTopologyNode> target;
                hr = node.object->GetOutput(output, target.put(), &edge.input);
                if (hr == MF_E_NOT_FOUND) continue;
                if (FAILED(hr)) return hr;
                NodeIndex key;
                hr = target->GetTopoNodeID(&key.id);
                if (FAILED(hr)) return hr;
                const auto found = std::lower_bound(indices_.begin(), indices_.end(), key, less);
                if (found == indices_.end() || found->id != key.id) return MF_E_TOPO_UNSUPPORTED;
                edge.connected = true;
                edge.target = found->index;
                ++nodes_[edge.target].incoming;
            }
        }

        size_t scheduled = 0;
        for (WORD i = 0; i < count_; ++i) {
            if (!nodes_[i].incoming) order_[scheduled++] = i;
        }
        for (size_t cursor = 0; cursor < scheduled; ++cursor) {
            const auto index = order_[cursor];
            const auto& node = nodes_[index];
            for (DWORD output = 0; output < node.connections; ++output) {
                const auto& edge = link(index, output);
                if (edge.connected && !--nodes_[edge.target].incoming) order_[scheduled++] = edge.target;
            }
        }
        if (scheduled != count_) return MF_E_TOPO_LOOPS_IN_TOPOLOGY;
        for (WORD i = 0; i < count_; ++i) {
            const auto& node = nodes_[i];
            if (node.kind != MF_TOPOLOGY_SOURCESTREAM_NODE) {
                DWORD inputs = 0;
                hr = node.object->GetInputCount(&inputs);
                if (FAILED(hr)) return hr;
                if (!inputs) return MF_E_TOPO_UNSUPPORTED;
            }
        }
        return S_OK;
    }
};

struct ActivatedTransforms {
    IMFActivate **items{};
    UINT32 count{};
    ~ActivatedTransforms() {
        if (!items) return;
        for (UINT32 i = 0; i < count; ++i) items[i]->Release();
        CoTaskMemFree(items);
    }
};

struct Insertion {
    Ref<IMFTransform> transform;
    Ref<IMFActivate> activation;
    Ref<IMFMediaType> input, output;
    bool decoder{};

    HRESULT add(IMFTopology *topology, IMFTopologyNode **out) const {
        Ref<IMFTopologyNode> node;
        HRESULT hr = MFCreateTopologyNode(MF_TOPOLOGY_TRANSFORM_NODE, node.put());
        if (SUCCEEDED(hr)) hr = node->SetObject(transform.get());
        if (SUCCEEDED(hr)) hr = node->SetInputPrefType(0, input.get());
        if (SUCCEEDED(hr)) hr = node->SetOutputPrefType(0, output.get());
        if (SUCCEEDED(hr) && decoder) hr = node->SetUINT32(MF_TOPONODE_DECODER, TRUE);
        if (SUCCEEDED(hr)) {
            GUID clsid{};
            if (SUCCEEDED(activation->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &clsid)))
                hr = node->SetGUID(MF_TOPONODE_TRANSFORM_OBJECTID, clsid);
        }
        WCHAR *url = nullptr;
        if (SUCCEEDED(hr) && SUCCEEDED(activation->GetAllocatedString(MFT_ENUM_HARDWARE_URL_Attribute, &url, nullptr))) {
            hr = node->SetString(MFT_ENUM_HARDWARE_URL_Attribute, url);
            CoTaskMemFree(url);
        }
        if (SUCCEEDED(hr)) hr = topology->AddNode(node.get());
        if (SUCCEEDED(hr)) {
            *out = node.get();
            (*out)->AddRef();
        }
        return hr;
    }
};

struct Connection {
    Ref<IMFMediaType> source, target;
    Insertion inserts[2];
    unsigned count{};
};

HRESULT accepts(const Port& target, IMFMediaType *type) {
    Ref<IMFMediaType> current;
    if (SUCCEEDED(target.current(current.put())) && equal_types(current.get(), type)) return S_OK;
    return target.test(type);
}

constexpr DWORD software = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT |
    MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER;

class Negotiation {
    TypeChanges types_;
    bool hardware_{}, enumerate_{};

    HRESULT intermediate(IMFMediaType *from, const Port& to, bool decoder, Connection& candidate) const {
        MFT_REGISTER_TYPE_INFO input{};
        HRESULT hr = from->GetMajorType(&input.guidMajorType);
        if (SUCCEEDED(hr)) hr = from->GetGUID(MF_MT_SUBTYPE, &input.guidSubtype);
        if (FAILED(hr)) return hr;
        const bool video = input.guidMajorType == MFMediaType_Video;
        if (!video && input.guidMajorType != MFMediaType_Audio) return MF_E_INVALIDMEDIATYPE;
        const GUID& category = decoder ? (video ? MFT_CATEGORY_VIDEO_DECODER : MFT_CATEGORY_AUDIO_DECODER) :
            (video ? MFT_CATEGORY_VIDEO_PROCESSOR : MFT_CATEGORY_AUDIO_EFFECT);
        const DWORD variants[]{MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, software};
        for (DWORD phase = hardware_ ? 0 : 1; phase < 2; ++phase) {
            ActivatedTransforms choices;
            hr = MFTEnumEx(category, variants[phase], &input, nullptr, &choices.items, &choices.count);
            if (FAILED(hr)) return hr;
            for (UINT32 i = 0; i < choices.count; ++i) {
                auto *activation = choices.items[i];
                Ref<IMFTransform> transform;
                hr = activation->ActivateObject(__uuidof(IMFTransform), reinterpret_cast<void **>(transform.put()));
                if (FAILED(hr)) continue;
                Ref<IMFAttributes> attrs;
                UINT32 asynchronous = FALSE;
                if (SUCCEEDED(transform->GetAttributes(attrs.put())) &&
                    SUCCEEDED(attrs->GetUINT32(MF_TRANSFORM_ASYNC, &asynchronous)) && asynchronous) {
                    if (FAILED(attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE))) continue;
                }
                DWORD in = 0, out = 0;
                if (FAILED(transform_id(transform.get(), 0, false, in)) ||
                    FAILED(transform_id(transform.get(), 0, true, out)) ||
                    FAILED(transform->SetInputType(in, from, 0))) continue;
                for (DWORD index = 0; index < 256; ++index) {
                    Ref<IMFMediaType> output;
                    hr = transform->GetOutputAvailableType(out, index, output.put());
                    if (FAILED(hr)) break;
                    Connection converter;
                    const bool direct = accepts(to, output.get()) == S_OK;
                    if (!direct && (!decoder || intermediate(output.get(), to, false, converter) != S_OK)) continue;
                    hr = transform->SetOutputType(out, output.get(), 0);
                    if (FAILED(hr)) continue;
                    candidate.inserts[0].transform.reset(transform.get());
                    candidate.inserts[0].activation.reset(activation);
                    candidate.inserts[0].input.reset(from);
                    candidate.inserts[0].output.reset(output.get());
                    candidate.inserts[0].decoder = decoder;
                    candidate.count = 1;
                    if (direct) {
                        candidate.target.reset(output.get());
                    } else {
                        auto& second = candidate.inserts[1];
                        const auto& converted = converter.inserts[0];
                        second.transform.reset(converted.transform.get());
                        second.activation.reset(converted.activation.get());
                        second.input.reset(converted.input.get());
                        second.output.reset(converted.output.get());
                        candidate.target.reset(converter.target.get());
                        candidate.count = 2;
                    }
                    return S_OK;
                }
            }
        }
        return MF_E_TOPO_CODEC_NOT_FOUND;
    }

    HRESULT choose(const Port& from, const Port& to, DWORD policy, Connection& selected) const {
        const bool source = from.kind == MF_TOPOLOGY_SOURCESTREAM_NODE;
        Ref<IMFMediaType> current, preferred;
        const HRESULT current_status = from.current(current.put());
        const bool enumerate = from.transform || (source && enumerate_);
        if (!enumerate && FAILED(current_status)) return current_status;
        if (from.transform) from.node->GetOutputPrefType(from.index, preferred.put());

        const DWORD limit = (policy & 3) == MF_CONNECT_ALLOW_DECODER ? 3 : (policy & 1) ? 2 : 1;
        const auto match = [&](IMFMediaType *type, DWORD pass) -> HRESULT {
            if (from.transform && !equal_types(current.get(), type)) {
                const HRESULT supported = from.test(type);
                if (supported != S_OK) return supported;
            }
            HRESULT hr = pass == 0 ? accepts(to, type) : intermediate(type, to, pass == 2, selected);
            if (hr != S_OK) return hr;
            selected.source.reset(type);
            if (pass == 0) selected.target.reset(type);
            return S_OK;
        };
        const auto get = [&](DWORD candidate, Ref<IMFMediaType>& out) -> HRESULT {
            if (candidate == 0) { out.reset(current.get()); return S_OK; }
            if (candidate == 1) { out.reset(preferred.get()); return S_OK; }
            return enumerate ? from.available(candidate - 2, out.put()) : MF_E_NO_MORE_TYPES;
        };

        HRESULT status = MF_E_TOPO_CANNOT_CONNECT;
        const bool independent = source && (policy & MF_CONNECT_RESOLVE_INDEPENDENT_OUTPUTTYPES);
        const DWORD outer = independent ? 258 : limit;
        const DWORD inner = independent ? limit : 258;
        for (DWORD i = 0; i < outer; ++i) {
            for (DWORD j = 0; j < inner; ++j) {
                Ref<IMFMediaType> type;
                const HRESULT available = get(independent ? i : j, type);
                if (FAILED(available)) {
                    if (independent) return status;
                    break;
                }
                if (!type) continue;
                status = match(type.get(), independent ? j : i);
                if (status == S_OK || status == E_OUTOFMEMORY) return status;
            }
        }
        if (limit > 1 && status == MF_E_TOPO_CODEC_NOT_FOUND) return status;
        return MF_E_TOPO_CANNOT_CONNECT;
    }

public:
    HRESULT resolve(IMFTopology *partial, IMFTopology *current, IMFTopology **out) {
        {
            Graph original;
            const HRESULT verified = original.initialize(partial);
            if (FAILED(verified)) return verified;
        }
        Ref<IMFTopology> topology;
        HRESULT hr = MFCreateTopology(topology.put());
        if (SUCCEEDED(hr)) hr = topology->CloneFrom(partial);
        if (FAILED(hr)) return hr;
        UINT32 mode = MFTOPOLOGY_HWMODE_SOFTWARE_ONLY, enumerate = FALSE;
        topology->GetUINT32(topology_hardware_mode, &mode);
        topology->GetUINT32(enumerate_source_types, &enumerate);
        hardware_ = mode == MFTOPOLOGY_HWMODE_USE_HARDWARE;
        enumerate_ = enumerate != FALSE;
        hr = types_.protect(current);
        if (FAILED(hr)) return hr;

        Graph graph;
        hr = graph.initialize(topology.get());
        if (FAILED(hr)) return hr;
        bool sink_connected = false;
        for (WORD i = 0; i < graph.count(); ++i) {
            const auto index = graph.ordered(i);
            auto& node = graph.node(index);
            for (DWORD output = 0; output < node.connections; ++output) {
                const auto& link = graph.link(index, output);
                if (!link.connected) continue;
                const auto& peer = graph.node(link.target);
                Port from, to;
                hr = from.initialize(node.object.get(), node.kind, output, true);
                if (SUCCEEDED(hr)) hr = to.initialize(peer.object.get(), peer.kind, link.input, false);
                if (FAILED(hr)) return hr;
                UINT32 from_policy = MF_CONNECT_ALLOW_DECODER, to_policy = MF_CONNECT_ALLOW_DECODER;
                node.object->GetUINT32(MF_TOPONODE_CONNECT_METHOD, &from_policy);
                peer.object->GetUINT32(MF_TOPONODE_CONNECT_METHOD, &to_policy);
                Connection chosen;
                hr = choose(from, to, (from_policy & to_policy & 3) | (from_policy & ~3U), chosen);
                if (FAILED(hr)) return hr;
                hr = types_.select(from, chosen.source.get());
                if (SUCCEEDED(hr)) hr = types_.select(to, chosen.target.get());
                if (FAILED(hr)) return hr;

                Ref<IMFTopologyNode> upstream(node.object.get());
                DWORD slot = output;
                for (unsigned step = 0; step < chosen.count; ++step) {
                    Ref<IMFTopologyNode> inserted;
                    hr = chosen.inserts[step].add(topology.get(), inserted.put());
                    if (SUCCEEDED(hr)) hr = upstream->ConnectOutput(slot, inserted.get(), 0);
                    if (FAILED(hr)) return hr;
                    upstream.reset(inserted.get());
                    slot = 0;
                }
                if (chosen.count) {
                    hr = upstream->ConnectOutput(slot, peer.object.get(), link.input);
                    if (FAILED(hr)) return hr;
                }
                sink_connected |= peer.kind == MF_TOPOLOGY_OUTPUT_NODE;
            }
        }
        if (!sink_connected) return MF_E_TOPO_UNSUPPORTED;
        hr = topology->SetUINT32(MF_TOPOLOGY_RESOLUTION_STATUS, MF_TOPOLOGY_RESOLUTION_SUCCEEDED);
        if (SUCCEEDED(hr)) hr = types_.commit();
        if (FAILED(hr)) return hr;
        *out = topology.get();
        (*out)->AddRef();
        return S_OK;
    }
};

class Loader final : public IMFTopoLoader {
    Lifetime life_;
    LONG loading_{};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IMFTopoLoader)) return E_NOINTERFACE;
        *out = static_cast<IMFTopoLoader *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return life_.add(); }
    ULONG STDMETHODCALLTYPE Release() override { return life_.release(this); }
    HRESULT STDMETHODCALLTYPE Load(IMFTopology *partial, IMFTopology **out, IMFTopology *current) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (!partial) return E_POINTER;
        if (InterlockedCompareExchange(&loading_, 1, 0)) return MF_E_INVALIDREQUEST;
        HRESULT status;
        {
            Negotiation negotiation;
            status = negotiation.resolve(partial, current, out);
        }
        InterlockedExchange(&loading_, 0);
        return status;
    }
};
}

extern "C" HRESULT WINAPI MFCreateTopoLoader(IMFTopoLoader **out) {
    if (!out) return E_POINTER;
    *out = make<Loader>();
    return *out ? S_OK : E_OUTOFMEMORY;
}

extern "C" HRESULT WINAPI MFGetTopoNodeCurrentType(IMFTopologyNode *node, DWORD stream, BOOL output, IMFMediaType **out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!node) return E_POINTER;
    MF_TOPOLOGY_TYPE kind;
    const HRESULT hr = node->GetNodeType(&kind);
    if (FAILED(hr)) return hr;
    if (kind == MF_TOPOLOGY_TEE_NODE) return tee_type(node, out);
    Port port;
    const HRESULT initialized = port.initialize(node, kind, stream, output != FALSE);
    return FAILED(initialized) ? initialized : port.current(out);
}

#include "guest_mf_presentation_wire.inc"
#include "guest_mf_memory_stream.inc"
#include "guest_mf_variant_helpers.inc"
#include "guest_mf_network_address.inc"
#include "guest_mf_host_lookup.inc"
#include "guest_mf_configuration.inc"
#include "guest_mf_socket_transport.inc"
#include "guest_mf_session_parts.inc"
#include "guest_mf_session_engine.inc"
#include "guest_mf_sequencer_source.inc"
