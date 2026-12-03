/* 來源字串操作只存取客體記憶體。各輸出上限包含結尾 NUL。 */
enum { source_capacity = 1024, error_capacity = 256, file_source = 2, local_source = 3, remote_source = 4 };

static const char *end_of(const char *text) {
    while (*text) ++text;
    return text;
}

static const char *find_char(const char *begin, const char *end, char needle) {
    while (begin < end && *begin != needle) ++begin;
    return begin;
}

typedef struct {
    char *output;
    size_t space;
} TextOutput;

static void append_range(TextOutput *out, const char *begin, const char *end) {
    if (!out->output) return;
    while (begin != end && out->space > 1) {
        *out->output++ = *begin++;
        --out->space;
    }
    *out->output = 0;
}

static void append_string(TextOutput *out, const char *value) {
    if (value) append_range(out, value, end_of(value));
}

static int source_error(char *error, const char *message) {
    TextOutput target = {error, error_capacity};
    append_string(&target, message);
    return -1;
}

int pcap_createsrcstr(char *source, int type, const char *host, const char *port,
                      const char *name, char *error) {
    if (!source) return source_error(error, "Missing source buffer");
    TextOutput out = {source, source_capacity};
    if (type == file_source) {
        append_string(&out, "file://");
        if (!name || !*name) return source_error(error, "The file name cannot be NULL.");
    } else if (type == local_source || type == remote_source) {
        append_string(&out, "rpcap://");
        if (type == remote_source) {
            if (!host || !*host) return source_error(error, "The host name cannot be NULL.");
            const char *end = end_of(host);
            int bracket = find_char(host, end, ':') != end;
            if (bracket) append_string(&out, "[");
            append_range(&out, host, end);
            if (bracket) append_string(&out, "]");
            if (port && *port) {
                append_string(&out, ":");
                append_string(&out, port);
            }
            append_string(&out, "/");
        }
    } else {
        return source_error(error, "The interface type is not valid.");
    }
    append_string(&out, name);
    return 0;
}

static int scheme_is(const char *source, const char *end, const char *scheme, int ignore_case) {
    while (source != end && *scheme) {
        unsigned char c = (unsigned char)*source++;
        if ((ignore_case ? fold_ascii(c) : c) != (unsigned char)*scheme++) return 0;
    }
    return source == end && !*scheme;
}

int pcap_parsesrcstr(const char *source, int *type, char *host, char *port, char *name, char *error) {
    TextOutput host_out = {host, source_capacity}, port_out = {port, source_capacity}, name_out = {name, source_capacity};
    if (host) *host = 0;
    if (port) *port = 0;
    if (name) *name = 0;
    if (!source) return source_error(error, "Missing source string");

    const char *end = end_of(source);
    const char *colon = find_char(source, end, ':');
    const char *path = source;
    int kind = local_source;
    if (end - colon >= 3 && colon[1] == '/' && colon[2] == '/') {
        const char *authority = colon + 3;
        const char *slash = find_char(authority, end, '/');
        int rpc = scheme_is(source, colon, "rpcap", 1) || scheme_is(source, colon, "rpcaps", 1);
        if (scheme_is(source, colon, "file", 1)) {
            if (scheme_is(source, colon, "file", 0)) {
                kind = file_source;
                path = authority;
            }
        } else if (rpc && slash == end) {
            path = authority;
        } else {
            const char *at = find_char(authority, slash, '@');
            const char *first = at == slash ? authority : at + 1;
            const char *separator = find_char(first, slash, ':');
            const char *last = separator;
            if (first < slash && *first == '[') {
                last = find_char(++first, slash, ']');
                if (last == slash) return source_error(error, "IP-literal in URL doesn't end with ]");
                separator = last + 1;
                if (separator < slash && *separator != ':')
                    return source_error(error, "Extra text after IP-literal in URL");
            }
            if (scheme_is(source, colon, "rpcap", 0) || scheme_is(source, colon, "rpcaps", 0)) {
                kind = remote_source;
                path = slash == end ? end : slash + 1;
                if (at < slash && at + 1 < slash) append_range(&host_out, authority, at + 1);
                append_range(&host_out, first, last);
                if (separator < slash) append_range(&port_out, separator + 1, slash);
            }
        }
    }
    if (type) *type = kind;
    append_range(&name_out, path, end);
    return 0;
}
