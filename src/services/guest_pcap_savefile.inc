/* 擷取控制代碼和 FILE 都在 Windows 客體。兩種客體 ABI 的傳統擷取檔都是小端序。 */
#include "pcap_file_info.h"
typedef struct {
    PcapFileInfo info;
    uint32_t precision;
    char error[256];
    FILE *input;
    PcapPacketHeader packet_header;
    uint8_t *packet;
    uint32_t capacity;
    PcapProgram filter;
    LONG stop;
} PcapCapture;

typedef struct {
    uint32_t magic;
    uint16_t major, minor;
    int32_t timezone;
    uint32_t accuracy, snapshot, network;
} PcapFileHeader;

_Static_assert(sizeof(PcapFileHeader) == 24, "pcap file header");

#define PCAP_MICRO_MAGIC UINT32_C(0xa1b2c3d4)
#define PCAP_NANO_MAGIC  UINT32_C(0xa1b23c4d)

static void capture_error(PcapCapture *capture, const char *format, ...) {
    va_list args;
    va_start(args, format);
    _vsnprintf(capture->error, sizeof(capture->error), format, args);
    va_end(args);
    capture->error[sizeof(capture->error) - 1] = 0;
}

PcapCapture *pcap_open_dead_with_tstamp_precision(int datalink, int snapshot, unsigned precision) {
    PcapCapture *capture = calloc(1, sizeof(*capture));
    if (capture) {
        capture->info.datalink = datalink;
        capture->info.snapshot = snapshot;
        capture->precision = precision == 1 ? 1u : 0u;
    }
    return capture;
}

PcapCapture *pcap_open_dead(int datalink, int snapshot) {
    return pcap_open_dead_with_tstamp_precision(datalink, snapshot, 0);
}

int pcap_datalink(PcapCapture *capture) { return capture->info.datalink; }
int pcap_snapshot(PcapCapture *capture) { return capture->info.snapshot; }
int pcap_get_tstamp_precision(PcapCapture *capture) { return (int)capture->precision; }
char *pcap_geterr(PcapCapture *capture) { return capture->error; }

void pcap_perror(PcapCapture *capture, const char *prefix) {
    fprintf(stderr, "%s: %s\n", prefix, capture->error);
}

int pcap_list_datalinks(PcapCapture *capture, int **links) {
    int *list = malloc(sizeof(*list));
    if (!list) {
        capture_error(capture, "malloc: %s", strerror(errno));
        return -1;
    }
    *list = capture->info.datalink;
    *links = list;
    return 1;
}

void pcap_free_datalinks(int *links) { free(links); }

int pcap_set_datalink(PcapCapture *capture, int datalink) {
    if (datalink >= 0 && capture->info.datalink == datalink) return 0;
    const char *name = pcap_datalink_val_to_name(datalink);
    if (name) capture_error(capture, "%s is not one of the DLTs supported by this device", name);
    else capture_error(capture, "DLT %d is not one of the DLTs supported by this device", datalink);
    return -1;
}

/* Windows DLT 與擷取檔 LINKTYPE 的歷史差異。104 至 305 已採共用編號。 */
static int capture_linktype(int datalink) {
    if ((datalink >= 0 && datalink <= 10) || (datalink >= 104 && datalink <= 305))
        return datalink;
    switch (datalink) {
    case 11: return 100; /* ATM_RFC1483 */
    case 12: return 101; /* RAW */
    case 15: return 102; /* SLIP_BSDOS */
    case 16: return 103; /* PPP_BSDOS */
    case 19: return 106; /* ATM_CLIP */
    case 32: case 50: case 51: case 99: return datalink;
    default: return -1;
    }
}

static int make_capture_header(PcapCapture *capture, const char *name, PcapFileHeader *header) {
    int network = capture_linktype(capture->info.datalink);
    if (network < 0) {
        capture_error(capture, "%s: link-layer type %d isn't supported in savefiles", name, capture->info.datalink);
        return 0;
    }
    *header = (PcapFileHeader){capture->precision ? PCAP_NANO_MAGIC : PCAP_MICRO_MAGIC,
                               2, 4, 0, 0, (uint32_t)capture->info.snapshot, (uint32_t)network | capture->info.extension};
    return 1;
}

static int compatible_capture_file(PcapCapture *capture, const char *name,
                                   const PcapFileHeader *old, const PcapFileHeader *wanted) {
    const char *reason;
    if (old->magic == PCAP_MICRO_MAGIC || old->magic == PCAP_NANO_MAGIC) {
        if (old->magic != wanted->magic) reason = "different time stamp precision";
        else if (old->major != wanted->major || old->minor != wanted->minor) {
            capture_error(capture, "%s: version is %u.%u, cannot append to file", name,
                          (unsigned)old->major, (unsigned)old->minor);
            return 0;
        } else if (old->network != wanted->network) reason = "different linktype";
        else if (old->snapshot != wanted->snapshot) reason = "different snaplen";
        else return 1;
    } else if (old->magic == UINT32_C(0xd4c3b2a1) || old->magic == UINT32_C(0x4d3cb2a1)) {
        reason = "different byte order";
    } else {
        capture_error(capture, "%s: not a pcap file to which we can append", name);
        return 0;
    }
    capture_error(capture, "%s: %s, cannot append to file", name, reason);
    return 0;
}

static FILE *start_capture_output(PcapCapture *capture, FILE *stream, const char *name,
                                  const PcapFileHeader *header, int append) {
    if (stream == stdout) _setmode(_fileno(stream), _O_BINARY);
    else setvbuf(stream, NULL, _IONBF, 0);
    if (append && stream != stdout) {
        PcapFileHeader existing;
        if (_fseeki64(stream, 0, SEEK_SET)) goto io_error;
        size_t n = fread(&existing, 1, sizeof(existing), stream);
        if (ferror(stream)) goto io_error;
        if (n) {
            if (n != sizeof(existing)) {
                capture_error(capture, "%s: truncated file header", name);
                goto fail;
            }
            if (!compatible_capture_file(capture, name, &existing, header)) goto fail;
            if (_fseeki64(stream, 0, SEEK_END)) goto io_error;
            return stream;
        }
        /* 更新模式從讀取轉為寫入，讓 CRT 清除 EOF 狀態並同步檔案位置。 */
        if (_fseeki64(stream, 0, SEEK_SET)) goto io_error;
    }
    if (fwrite(header, sizeof(*header), 1, stream) == 1) return stream;
io_error:
    capture_error(capture, "%s: %s", name, strerror(errno));
fail:
    if (stream != stdout) fclose(stream);
    return NULL;
}

static FILE *open_capture_output(PcapCapture *capture, const char *name, int append) {
    if (!name) {
        capture_error(capture, "A null pointer was supplied as the file name");
        return NULL;
    }
    PcapFileHeader header;
    if (!make_capture_header(capture, name, &header)) return NULL;
    if (!strcmp(name, "-"))
        return start_capture_output(capture, stdout, "standard output", &header, 0);
    FILE *stream = fopen(name, append ? "ab+" : "wb");
    if (!stream) {
        capture_error(capture, "%s: %s", name, strerror(errno));
        return NULL;
    }
    return start_capture_output(capture, stream, name, &header, append);
}

FILE *pcap_dump_open(PcapCapture *capture, const char *name) {
    return open_capture_output(capture, name, 0);
}

FILE *pcap_dump_open_append(PcapCapture *capture, const char *name) {
    return open_capture_output(capture, name, 1);
}

FILE *pcap_dump_hopen(PcapCapture *capture, intptr_t handle) {
    PcapFileHeader header;
    if (!make_capture_header(capture, "stream", &header)) return NULL;
    int fd = _open_osfhandle(handle, _O_WRONLY | _O_BINARY | _O_APPEND);
    if (fd < 0) {
        capture_error(capture, "_open_osfhandle: %s", strerror(errno));
        return NULL;
    }
    FILE *stream = _fdopen(fd, "wb");
    if (!stream) {
        capture_error(capture, "_fdopen: %s", strerror(errno));
        _close(fd);
        return NULL;
    }
    return start_capture_output(capture, stream, "stream", &header, 0);
}

void pcap_dump(unsigned char *dumper, const PcapPacketHeader *header, const unsigned char *packet) {
    FILE *stream = (FILE *)dumper;
    _lock_file(stream);
    if (!ferror(stream) && _fwrite_nolock(header, sizeof(*header), 1, stream) == 1 && header->captured)
        _fwrite_nolock(packet, 1, header->captured, stream);
    _unlock_file(stream);
}

FILE *pcap_dump_file(FILE *stream) { return stream; }
long pcap_dump_ftell(FILE *stream) { return ftell(stream); }
long long pcap_dump_ftell64(FILE *stream) { return _ftelli64(stream); }
int pcap_dump_flush(FILE *stream) { return fflush(stream); }
void pcap_dump_close(FILE *stream) {
    if (stream == stdout) fflush(stream);
    else fclose(stream);
}
