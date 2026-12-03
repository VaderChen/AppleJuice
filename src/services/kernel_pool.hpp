#pragma once
#include "x64arm/memory.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <string_view>

namespace x64arm {

struct KernelPoolRequest {
    bool valid{}, paged{}, executable{}, session{}, cache_aligned{}, quota{}, modern{}, zero{}, raise{};
    static KernelPoolRequest decode(std::string_view name, std::uint64_t flags,
                                    std::uint32_t tag, std::uint32_t priority, bool x86) {
        KernelPoolRequest r;
        const auto required = static_cast<std::uint32_t>(flags);
        if (name == "ExAllocatePool2") {
            const auto type = required & 0x1c0U;
            r.valid = tag && !(required & ~0x1efU) && std::has_single_bit(type);
            r.modern = true;
            r.zero = !(required & 2);
            r.session = required & 4;
            r.cache_aligned = required & 8;
            r.raise = required & 32;
            r.quota = required & 1;
            r.paged = type == 256;
            r.executable = type == 128 || (r.paged && x86);
        } else {
            const auto type = required & ~(8U | 16U | 32U | 256U);
            const auto importance = priority & ~0x0fU;
            const auto special = priority & 0x0fU;
            r.valid = (type <= 6 && type != 3) || type == 512 || type == 516;
            r.valid &= (importance == 0 || importance == 16 || importance == 32)
                       && (special == 0 || special == 8 || special == 9);
            r.quota = name.find("Quota") != name.npos;
            r.raise = name.starts_with("FsRtl") || (required & 16) || (r.quota && !(required & 8));
            r.paged = type & 1;
            r.executable = type < 512 && (!r.paged || x86);
            r.session = required & 32;
            r.cache_aligned = type & 4;
        }
        return r;
    }
};

class KernelPool {
    static constexpr std::uint64_t page_size = GuestMemory::guest_page_size;
    static_assert(page_size == 4096);
    struct Block { std::uint32_t tag; bool charged; };
    struct Page {
        std::uint64_t span;
        unsigned stride, header;
        bool paged, executable, session;
        std::map<unsigned, Block> slots; // 使用中的區塊與其配額狀態，以頁內起點為鍵。
    };
    std::map<std::uint64_t, Page> pages_;
    std::array<std::uint64_t, 4> quota_{}; // 分頁峰值、目前用量，接著為非分頁的兩項。
public:
    const auto& quota() const noexcept { return quota_; }

    bool overlaps(std::uint64_t address, std::uint64_t length) const {
        const auto next = pages_.upper_bound(address);
        if (next != pages_.end() && next->first - address < length) return true;
        if (next == pages_.begin()) return false;
        const auto& [base, page] = *std::prev(next);
        return address - base < page.span;
    }

    template<class FindRange>
    std::uint64_t allocate(GuestMemory& memory, const KernelPoolRequest& r, std::uint64_t bytes,
                           std::uint32_t tag, bool x86, FindRange find_range, std::uint64_t& cursor) {
        if (bytes > memory.limit() || bytes > UINT64_MAX - page_size) return 0;
        const unsigned align = r.cache_aligned ? 64 : x86 ? 8 : 16;
        const bool small = bytes <= page_size - align;
        const unsigned header = small ? align : 0;
        const unsigned stride = small ? (static_cast<unsigned>(bytes) + header + align - 1) & ~(align - 1) : 0;
        const auto span = small ? page_size : (bytes + page_size - 1) & ~(page_size - 1);
        auto entry = pages_.end();
        if (small) entry = std::find_if(pages_.begin(), pages_.end(), [&](const auto& item) {
            const auto& p = item.second;
            return p.stride == stride && p.header == header && p.paged == r.paged &&
                   p.executable == r.executable && p.session == r.session && p.slots.size() < page_size / stride;
        });
        const bool fresh = entry == pages_.end();
        if (fresh) {
            if (span > memory.remaining_capacity()) return 0;
            const auto base = find_range(span);
            if (!base) return 0;
            entry = pages_.emplace(base, Page{span, stride, header, r.paged, r.executable, r.session, {}}).first;
        }
        auto& [base, page] = *entry;
        unsigned offset = 0;
        while (small && page.slots.contains(offset)) offset += stride;
        const bool charged = r.quota && (small || r.modern);
        const auto pointer = base + offset + header;
        bool mapped = false;
        try {
            page.slots.emplace(offset, Block{tag, charged});
            if (fresh) {
                memory.map(GuestAddress{base}, span, read_write | (r.executable ? permission(Access::Execute) : 0));
                mapped = true;
            } else if (r.zero) {
                memory.fill(GuestAddress{pointer}, 0, bytes);
            }
            if (small) {
                memory.store(GuestAddress{pointer - 8}, 32, tag);
                memory.store(GuestAddress{pointer - 4}, 32, (stride - header) | (charged ? 0x80000000U : 0U));
            }
        } catch (...) {
            if (mapped) memory.discard(GuestAddress{base}, span);
            page.slots.erase(offset);
            if (fresh) pages_.erase(entry);
            throw;
        }
        if (charged) {
            const auto i = r.paged ? 0U : 2U;
            quota_[i+1] += small ? stride : span;
            quota_[i] = std::max(quota_[i], quota_[i+1]);
        }
        if (fresh) cursor = base + span;
        return pointer;
    }

    bool release(GuestMemory& memory, std::uint64_t address, std::uint32_t tag) {
        const auto base = address & ~(page_size - 1);
        const auto entry = pages_.find(base);
        if (entry == pages_.end()) return false;
        auto& page = entry->second;
        if (address - base < page.header) return false;
        const auto offset = static_cast<unsigned>(address - base) - page.header;
        const auto slot = page.slots.find(offset);
        if (slot == page.slots.end() || (tag && tag != slot->second.tag)) return false;
        const bool last = page.slots.size() == 1;
        if (last) memory.discard(GuestAddress{base}, page.span);
        else memory.store(GuestAddress{address - 4}, 32, 0);
        if (slot->second.charged) quota_[page.paged ? 1 : 3] -= page.stride ? page.stride : page.span;
        if (last) pages_.erase(entry);
        else page.slots.erase(slot);
        return true;
    }
};
}
