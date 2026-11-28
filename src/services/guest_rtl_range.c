/* RTL_RANGE_LIST 的公開結構、節點與回呼都在客體位址空間；只有節點配置離開客體。 */
#include <stddef.h>
#include <stdint.h>

typedef struct Link { struct Link *next, *prev; } Link;
typedef struct { Link head; uint32_t flags, count, stamp; } RangeList;
typedef struct {
    uint64_t start, end;
    void *data, *owner;
    uint8_t attributes, flags;
} Range;
typedef struct {
    Range range;
    Link link, group_link, group_head;
    Link *group;
    uint32_t conflicts;
} Node;
typedef struct { Link *head, *merged; Node *current; uint32_t stamp; } Iterator;
typedef uint8_t (__stdcall *Callback)(void *, Range *);
typedef uint32_t Status;
#define API __declspec(dllexport) __stdcall
#define IMPORT __declspec(dllimport)
IMPORT void *__stdcall ExAllocatePoolWithTag(unsigned, size_t, unsigned);
IMPORT void __stdcall ExFreePoolWithTag(void *, unsigned);
enum { pool_tag = 0x676e6152, allow_conflict = 1, add_shared = 2,
       shared = 1, conflict = 2, shared_ok = 1, null_owner_ok = 2 };
enum { success = 0, unsuccessful = 0xc0000001u, invalid = 0xc000000du,
       no_memory = 0xc000009au, overlaps = 0xc0000282u,
       not_found = 0xc000028cu, exhausted = 0x8000001au };

static Node *node(Link *link) {
    return (Node *)((char *)link - offsetof(Node, link));
}
static int intersects(const Range *a, const Range *b) {
    return a->start <= b->end && b->start <= a->end;
}
static int collides(const Range *a, const Range *b) {
    return !(a->flags & b->flags & shared) && intersects(a, b);
}
/* 交疊的連續節點共用一個環狀串列。刪除橋接範圍時同一群可能分裂。 */
static void regroup(RangeList *list) {
    Link *p = list->head.next;
    while (p != &list->head) {
        Node *first = node(p);
        uint64_t end = first->range.end;
        Link *after = p->next;
        while (after != &list->head && node(after)->range.start <= end) {
            if (node(after)->range.end > end) end = node(after)->range.end;
            after = after->next;
        }
        if (p->next == after) {
            first->group = NULL;
        } else {
            Link *head = &first->group_head;
            Link *tail = head;
            do {
                Node *member = node(p);
                member->group = head;
                member->group_link.prev = tail;
                tail->next = &member->group_link;
                tail = &member->group_link;
                p = p->next;
            } while (p != after);
            tail->next = head;
            head->prev = tail;
        }
        p = after;
    }
}
void API RtlInitializeRangeList(RangeList *list) {
    list->head.next = list->head.prev = &list->head;
    list->flags = list->count = list->stamp = 0;
}
Status API RtlAddRange(RangeList *list, uint64_t start, uint64_t end, uint8_t attributes,
                       unsigned flags, void *data, void *owner) {
    if (start > end) return invalid;
    Range value = {start, end, data, owner, attributes, flags & add_shared ? shared : 0};
    Link *position = &list->head;
    unsigned collisions = 0;
    int grouped = 0;
    for (Link *p = list->head.next; p != &list->head; p = p->next) {
        Range *other = &node(p)->range;
        if (position == &list->head && other->start > start) position = p;
        if (other->start > end) break;
        if (intersects(&value, other)) grouped = 1;
        if (collides(&value, other)) {
            if (!(flags & allow_conflict)) return overlaps;
            ++collisions;
        }
    }
    Node *item = ExAllocatePoolWithTag(1, sizeof(*item), pool_tag);
    if (!item) return no_memory;
    item->range = value;
    item->conflicts = collisions;
    item->group = NULL;
    if (collisions) {
        item->range.flags |= conflict;
        for (Link *p = list->head.next; p != &list->head && node(p)->range.start <= end; p = p->next) {
            Node *other = node(p);
            if (collides(&value, &other->range)) {
                ++other->conflicts;
                other->range.flags |= conflict;
            }
        }
    }
    item->link.next = position;
    item->link.prev = position->prev;
    position->prev->next = &item->link;
    position->prev = &item->link;
    if (grouped) regroup(list);
    ++list->count;
    ++list->stamp;
    return success;
}
static void remove_node(RangeList *list, Node *item) {
    item->link.next->prev = item->link.prev;
    item->link.prev->next = item->link.next;
    if (item->conflicts) {
        for (Link *p = list->head.next; p != &list->head && node(p)->range.start <= item->range.end; p = p->next) {
            Node *other = node(p);
            if (collides(&item->range, &other->range) && --other->conflicts == 0)
                other->range.flags &= (uint8_t)~conflict;
        }
    }
    if (item->group) regroup(list);
    --list->count;
    ++list->stamp;
    ExFreePoolWithTag(item, pool_tag);
}
Status API RtlDeleteRange(RangeList *list, uint64_t start, uint64_t end, void *owner) {
    for (Link *p = list->head.next; p != &list->head; p = p->next) {
        Node *item = node(p);
        if (item->range.start > start) break;
        if (item->range.start == start && item->range.end == end && item->range.owner == owner) {
            remove_node(list, item);
            return success;
        }
    }
    return not_found;
}
Status API RtlDeleteOwnersRanges(RangeList *list, void *owner) {
    Link *p = list->head.next;
    while (p != &list->head) {
        Node *item = node(p);
        p = p->next;
        if (item->range.owner == owner) remove_node(list, item);
    }
    return success;
}
void API RtlFreeRangeList(RangeList *list) {
    Link *p = list->head.next;
    while (p != &list->head) {
        Node *item = node(p);
        p = p->next;
        ExFreePoolWithTag(item, pool_tag);
    }
    list->head.next = list->head.prev = &list->head;
    list->count = list->flags = 0;
}
static Status position_iterator(Iterator *it, Range **out, Link *link) {
    it->current = link == it->head ? NULL : node(link);
    it->merged = it->current ? it->current->group : NULL;
    *out = it->current ? &it->current->range : NULL;
    return *out ? success : exhausted;
}
static Status begin_iteration(RangeList *list, Iterator *it, Range **out, Link *first) {
    it->head = &list->head;
    it->stamp = list->stamp;
    return position_iterator(it, out, first);
}
Status API RtlGetFirstRange(RangeList *list, Iterator *it, Range **out) {
    return begin_iteration(list, it, out, list->head.next);
}
Status API RtlGetLastRange(RangeList *list, Iterator *it, Range **out) {
    return begin_iteration(list, it, out, list->head.prev);
}
Status API RtlGetNextRange(Iterator *it, Range **out, uint8_t forward) {
    RangeList *list = (RangeList *)it->head;
    if (it->stamp != list->stamp) return invalid;
    if (!it->current || !list->count) return position_iterator(it, out, it->head);
    return position_iterator(it, out, forward ? it->current->link.next : it->current->link.prev);
}

static int transparent(Range *range, unsigned flags, uint8_t mask, void *context, Callback callback) {
    return (range->attributes & mask) || ((flags & shared_ok) && (range->flags & shared)) ||
           ((flags & null_owner_ok) && !range->owner) || (callback && callback(context, range));
}
Status API RtlIsRangeAvailable(RangeList *list, uint64_t start, uint64_t end, unsigned flags,
                               uint8_t mask, void *context, Callback callback, uint8_t *available) {
    if (start > end) return invalid;
    for (Link *p = list->head.next; p != &list->head; p = p->next) {
        Range *r = &node(p)->range;
        if (r->start > end) break;
        if (r->end >= start && !transparent(r, flags, mask, context, callback)) {
            *available = 0;
            return success;
        }
    }
    *available = 1;
    return success;
}
Status API RtlFindRange(RangeList *list, uint64_t minimum, uint64_t maximum, unsigned length,
                        unsigned alignment, unsigned flags, uint8_t mask, void *context,
                        Callback callback, uint64_t *start) {
    if (!length || !alignment || minimum > maximum || maximum - minimum < length - 1u ||
        minimum > UINT64_MAX - alignment) return invalid;
    uint64_t candidate = maximum - (length - 1u);
    candidate -= candidate % alignment;
    if (candidate < minimum) return invalid;
    for (Link *p = list->head.prev; p != &list->head; p = p->prev) {
        Range *r = &node(p)->range;
        if (r->end < candidate || r->start > candidate + (length - 1u) ||
            transparent(r, flags, mask, context, callback)) continue;
        if (r->start < length) return unsuccessful;
        candidate = r->start - length;
        candidate -= candidate % alignment;
        if (candidate < minimum) return unsuccessful;
    }
    *start = candidate;
    return success;
}
static Status append_ranges(RangeList *dest, const RangeList *source, unsigned flags) {
    for (Link *p = source->head.next; p != &source->head; p = p->next) {
        const Range *r = &node(p)->range;
        unsigned options = flags | (r->flags & shared ? add_shared : 0) |
                           (r->flags & conflict ? allow_conflict : 0);
        Status status = RtlAddRange(dest, r->start, r->end, r->attributes, options, r->data, r->owner);
        if (status) return status;
    }
    return success;
}
Status API RtlCopyRangeList(RangeList *dest, const RangeList *source) {
    if (dest->count) return invalid;
    Status status = append_ranges(dest, source, allow_conflict);
    if (status) RtlFreeRangeList(dest);
    else dest->flags = source->flags;
    dest->stamp = source->stamp;
    return status;
}
Status API RtlMergeRangeLists(RangeList *dest, const RangeList *left, const RangeList *right, unsigned flags) {
    if (dest == left || dest == right) return invalid;
    Status status = RtlCopyRangeList(dest, left);
    if (status) return status;
    status = append_ranges(dest, right, flags & allow_conflict);
    if (status) RtlFreeRangeList(dest);
    return status;
}
Status API RtlInvertRangeListEx(RangeList *dest, const RangeList *source, uint8_t attributes,
                                void *data, void *owner) {
    if (dest == source || dest->count) return invalid;
    uint64_t next = 0;
    Status status = success;
    for (Link *p = source->head.next; p != &source->head; p = p->next) {
        const Range *r = &node(p)->range;
        if (r->start > next) {
            status = RtlAddRange(dest, next, r->start - 1, attributes, 0, data, owner);
            if (status) break;
        }
        if (r->end == UINT64_MAX) return success;
        if (next <= r->end) next = r->end + 1;
    }
    if (!status) status = RtlAddRange(dest, next, UINT64_MAX, attributes, 0, data, owner);
    if (status) RtlFreeRangeList(dest);
    return status;
}
Status API RtlInvertRangeList(RangeList *dest, const RangeList *source) {
    return RtlInvertRangeListEx(dest, source, 0, NULL, NULL);
}
