/* 匯入與回傳的指標皆屬於客體，純查表可全程留在 resident AOT。 */
#define _WIN32_WINNT 0x0601
#define __USE_MINGW_ANSI_STDIO 0
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int value;
    const char *name;
    const char *description;
} CatalogEntry;

static const CatalogEntry link_types[] = {
#define PCAP_LINK(value, name, description) {value, name, description},
#include "pcap_link_types.inc"
#undef PCAP_LINK
};

static const CatalogEntry timestamp_types[] = {
    {0, "host", "Host"},
    {1, "host_lowprec", "Host, low precision"},
    {2, "host_hiprec", "Host, high precision"},
    {3, "adapter", "Adapter"},
    {4, "adapter_unsynced", "Adapter, not synced with system time"},
    {5, "host_hiprec_unsynced", "Host, high precision, not synced with system time"},
};

/* 依 Windows 狀態碼 -13 到 3 排列，狀態 0 沒有固定訊息。 */
static const char *const status_messages[] = {
    "Packet capture is not supported on that device",
    "That device doesn't support that time stamp precision",
    "You don't have permission to capture in promiscuous mode on that device",
    "That device doesn't support setting the time stamp type",
    "That device is not up",
    "You don't have permission to perform this capture on that device",
    "That operation is supported only in monitor mode",
    "That device doesn't support monitor mode",
    "No such device exists",
    "The setting can't be changed after the pcap_t is activated",
    "The pcap_t has not been activated",
    "Loop terminated by pcap_breakloop",
    "Generic error",
    NULL,
    "Generic warning",
    "That device doesn't support promiscuous mode",
    "That type of time stamp is not supported by that device",
};

static unsigned char fold_ascii(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int value_by_name(const CatalogEntry *entries, size_t count, const char *name) {
    if (!name) return -1;
    for (size_t i = 0; i < count; ++i) {
        const char *left = entries[i].name;
        const char *right = name;
        while (fold_ascii(*left) == fold_ascii(*right)) {
            if (!*left) return entries[i].value;
            ++left;
            ++right;
        }
    }
    return -1;
}

static const CatalogEntry *link_by_value(int value) {
    size_t lo = 0, hi = ARRAYSIZE(link_types);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (link_types[mid].value < value) lo = mid + 1;
        else hi = mid;
    }
    return lo < ARRAYSIZE(link_types) && link_types[lo].value == value ? &link_types[lo] : NULL;
}

int pcap_datalink_name_to_val(const char *name) {
    return value_by_name(link_types, ARRAYSIZE(link_types), name);
}

const char *pcap_datalink_val_to_name(int value) {
    const CatalogEntry *entry = link_by_value(value);
    return entry ? entry->name : NULL;
}

const char *pcap_datalink_val_to_description(int value) {
    const CatalogEntry *entry = link_by_value(value);
    return entry ? entry->description : NULL;
}

int pcap_tstamp_type_name_to_val(const char *name) {
    return value_by_name(timestamp_types, ARRAYSIZE(timestamp_types), name);
}

const char *pcap_tstamp_type_val_to_name(int value) {
    return (unsigned)value < ARRAYSIZE(timestamp_types) ? timestamp_types[value].name : NULL;
}

const char *pcap_tstamp_type_val_to_description(int value) {
    return (unsigned)value < ARRAYSIZE(timestamp_types) ? timestamp_types[value].description : NULL;
}

typedef struct {
    unsigned char address[6];
    char name[122];
} PcapEtherEntry;

typedef struct {
    char link[24];
    char status[32];
    char filter_image[256];
    PcapEtherEntry ether_entry;
    FILE *ethers;
    BOOL tried_ethers;
} PcapThreadData;

static DWORD thread_slot = FLS_OUT_OF_INDEXES;

static void WINAPI dispose_thread_data(void *value) {
    PcapThreadData *data = value;
    if (data) {
        if (data->ethers) fclose(data->ethers);
        HeapFree(GetProcessHeap(), 0, data);
    }
}

BOOL WINAPI PcapCatalogEntry(HINSTANCE instance, DWORD reason, void *reserved) {
    (void)instance;
    if (reason == DLL_PROCESS_ATTACH) {
        thread_slot = FlsAlloc(dispose_thread_data);
        return thread_slot != FLS_OUT_OF_INDEXES;
    }
    if (reason == DLL_PROCESS_DETACH && !reserved && thread_slot != FLS_OUT_OF_INDEXES)
        FlsFree(thread_slot);
    return TRUE;
}

static PcapThreadData *thread_data(void) {
    PcapThreadData *data = FlsGetValue(thread_slot);
    if (!data) {
        data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*data));
        if (data && !FlsSetValue(thread_slot, data)) {
            dispose_thread_data(data);
            return NULL;
        }
    }
    return data;
}

/* 從無號絕對值取十進位數字，INT_MIN 也可完整表示。 */
static const char *write_number(char *buffer, const char *prefix, int value) {
    char digits[10];
    unsigned magnitude = value < 0 ? 0u - (unsigned)value : (unsigned)value;
    char *cursor = buffer;
    while (*prefix) *cursor++ = *prefix++;
    if (value < 0) *cursor++ = '-';
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    while (count) *cursor++ = digits[--count];
    *cursor = 0;
    return buffer;
}

const char *pcap_datalink_val_to_description_or_dlt(int value) {
    const char *known = pcap_datalink_val_to_description(value);
    if (known) return known;
    PcapThreadData *messages = thread_data();
    return messages ? write_number(messages->link, "DLT ", value) : NULL;
}

const char *pcap_statustostr(int value) {
    if (value >= -13 && value <= 3 && value) return status_messages[value + 13];
    PcapThreadData *messages = thread_data();
    return messages ? write_number(messages->status, "Unknown error: ", value) : NULL;
}

#include "guest_pcap_source.inc"
#include "guest_pcap_ether.inc"
#include "guest_pcap_filter.inc"
#include "guest_pcap_savefile.inc"
#include "guest_pcap_offline.inc"
