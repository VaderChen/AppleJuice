/* 客體擁有 FILE、篩選器、回呼與封包緩衝。只有擷取檔解碼經宿主服務。 */
__declspec(dllimport) int __cdecl OpenCaptureFile(PcapCapture *, FILE *, unsigned, PcapFileInfo *, char *);
__declspec(dllimport) int __cdecl ReadCapturePacket(PcapCapture *, PcapPacketHeader *, uint8_t *, uint32_t, char *);
__declspec(dllimport) void __cdecl CloseCaptureFile(PcapCapture *);
typedef void (__cdecl *PcapHandler)(unsigned char *, const PcapPacketHeader *, const unsigned char *);

static void open_file_error(char *error, const char *operation) {
    if (error) {
        _snprintf(error, 256, "%s: %s", operation, strerror(errno));
        error[255] = 0;
    }
}

static PcapCapture *start_capture_input(FILE *stream, unsigned precision, char *error) {
    PcapCapture *capture = calloc(1, sizeof(*capture));
    if (capture) {
        _lock_file(stream);
        int status = OpenCaptureFile(capture, stream, precision, &capture->info, error);
        _unlock_file(stream);
        if (!status) {
            capture->input = stream;
            capture->precision = precision;
            return capture;
        }
        free(capture);
    } else open_file_error(error, "calloc");
    if (stream != stdin) fclose(stream);
    return NULL;
}

PcapCapture *pcap_open_offline_with_tstamp_precision(const char *name, unsigned precision, char *error) {
    if (!name) {
        if (error) strcpy(error, "A null pointer was supplied as the file name");
        return NULL;
    }
    FILE *stream;
    if (!strcmp(name, "-")) {
        stream = stdin;
        _setmode(_fileno(stream), _O_BINARY);
    } else {
        stream = fopen(name, "rb");
        if (!stream) { open_file_error(error, name); return NULL; }
    }
    return start_capture_input(stream, precision, error);
}

PcapCapture *pcap_open_offline(const char *name, char *error) {
    return pcap_open_offline_with_tstamp_precision(name, 0, error);
}

PcapCapture *pcap_hopen_offline_with_tstamp_precision(intptr_t handle, unsigned precision, char *error) {
    int fd = _open_osfhandle(handle, _O_RDONLY | _O_BINARY);
    if (fd < 0) { open_file_error(error, "_open_osfhandle"); return NULL; }
    FILE *stream = _fdopen(fd, "rb");
    if (!stream) { open_file_error(error, "_fdopen"); _close(fd); return NULL; }
    return start_capture_input(stream, precision, error);
}

PcapCapture *pcap_hopen_offline(intptr_t handle, char *error) {
    return pcap_hopen_offline_with_tstamp_precision(handle, 0, error);
}

void pcap_close(PcapCapture *capture) {
    if (!capture) return;
    if (capture->input) {
        CloseCaptureFile(capture);
        if (capture->input != stdin) fclose(capture->input);
    }
    pcap_freecode(&capture->filter);
    free(capture->packet);
    free(capture);
}

int pcap_is_swapped(PcapCapture *capture) { return capture->info.swapped; }
int pcap_major_version(PcapCapture *capture) { return capture->info.major; }
int pcap_minor_version(PcapCapture *capture) { return capture->info.minor; }
int pcap_datalink_ext(PcapCapture *capture) { return (int)capture->info.extension; }
FILE *pcap_file(PcapCapture *capture) { return capture->input; }

int pcap_setfilter(PcapCapture *capture, PcapProgram *program) {
    if (!capture->input) {
        capture_error(capture, "A filter cannot be set on a pcap_open_dead pcap_t");
        return -1;
    }
    if (!program || !bpf_validate(program->instructions, (int)program->count)) {
        capture_error(capture, "BPF program is not valid");
        return -1;
    }
    const size_t size = program->count * sizeof(PcapInsn);
    PcapInsn *copy = malloc(size);
    if (!copy) { capture_error(capture, "malloc: %s", strerror(errno)); return -1; }
    memcpy(copy, program->instructions, size);
    pcap_freecode(&capture->filter);
    capture->filter.instructions = copy;
    capture->filter.count = program->count;
    return 0;
}

void pcap_breakloop(PcapCapture *capture) {
    if (capture->input) __atomic_store_n(&capture->stop, 1, __ATOMIC_RELEASE);
}

static int read_capture_packet(PcapCapture *capture) {
    _lock_file(capture->input);
    int status = ReadCapturePacket(capture, &capture->packet_header, capture->packet,
                                   capture->capacity, capture->error);
    if (status == 2) {
        uint32_t size = capture->packet_header.captured;
        if (!size) size = 1;
        uint8_t *data = realloc(capture->packet, size);
        if (!data) {
            capture_error(capture, "realloc: %s", strerror(errno));
            status = -1;
        } else {
            capture->packet = data;
            capture->capacity = size;
            status = ReadCapturePacket(capture, &capture->packet_header, data, size, capture->error);
        }
    }
    _unlock_file(capture->input);
    return status;
}

int pcap_dispatch(PcapCapture *capture, int count, PcapHandler callback, unsigned char *user) {
    if (!capture->input) {
        capture_error(capture, "Packets aren't available from a pcap_open_dead pcap_t");
        return -1;
    }
    const int limit = count > 0 ? count : INT_MAX;
    int delivered = 0;
    while (delivered < limit) {
        if (__atomic_load_n(&capture->stop, __ATOMIC_ACQUIRE)) {
            if (delivered) break;
            __atomic_exchange_n(&capture->stop, 0, __ATOMIC_ACQ_REL);
            return -2;
        }
        const int status = read_capture_packet(capture);
        if (status == -2) break; /* 離線解碼到達檔尾。 */
        if (status != 1) return status;
        if (!capture->filter.instructions || pcap_offline_filter(&capture->filter, &capture->packet_header, capture->packet)) {
            callback(user, &capture->packet_header, capture->packet);
            ++delivered;
        }
    }
    return delivered;
}

int pcap_loop(PcapCapture *capture, int count, PcapHandler callback, unsigned char *user) {
    for (;;) {
        int delivered = pcap_dispatch(capture, count, callback, user);
        if (delivered <= 0) return delivered;
        if (count > 0 && (count -= delivered) == 0) return 0;
    }
}

typedef struct { PcapPacketHeader *header; const uint8_t *data; } PcapNext;
static void capture_one(unsigned char *user, const PcapPacketHeader *header, const unsigned char *data) {
    PcapNext *next = (PcapNext *)user;
    if (next->header) *next->header = *header;
    next->data = data;
}

const uint8_t *pcap_next(PcapCapture *capture, PcapPacketHeader *header) {
    PcapNext next = {header, NULL};
    return pcap_dispatch(capture, 1, capture_one, (unsigned char *)&next) == 1 ? next.data : NULL;
}

int pcap_next_ex(PcapCapture *capture, PcapPacketHeader **header, const uint8_t **data) {
    PcapNext next = {NULL, NULL};
    *header = &capture->packet_header;
    int status = pcap_dispatch(capture, 1, capture_one, (unsigned char *)&next);
    if (status == 1) *data = next.data;
    return !status && capture->input ? -2 : status;
}
