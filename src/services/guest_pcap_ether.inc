/* Ethernet 名稱資料庫的指標、FILE 與配置都屬於客體。 */
struct PcapEtherProtocol {
    const char *name;
    unsigned short type;
};

struct PcapEtherProtocol eproto_db[] = {
    {"aarp", 0x80f3}, {"arp", 0x0806}, {"atalk", 0x809b}, {"decnet", 0x6003},
    {"ip", 0x0800}, {"ip6", 0x86dd}, {"lat", 0x6004}, {"lldp", 0x88cc},
    {"loopback", 0x9000}, {"mopdl", 0x6001}, {"moprc", 0x6002}, {"rarp", 0x8035},
    {"sca", 0x6007}, {"slow", 0x8809}, {NULL, 0}
};

static int ether_hex(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + c - 'a';
    if (c >= 'A' && c <= 'F') return 10 + c - 'A';
    return -1;
}

static unsigned char *copy_ether_address(const unsigned char address[6]) {
    unsigned char *copy = malloc(6);
    if (copy) memcpy(copy, address, 6);
    return copy;
}

unsigned char *pcap_ether_aton(const char *text) {
    unsigned char address[6];
    if (!text) return NULL;
    for (unsigned i = 0; i < sizeof(address); ++i) {
        int value = ether_hex(*text++);
        if (value < 0) return NULL;
        int next = ether_hex(*text);
        if (next >= 0) {
            value = value * 16 + next;
            ++text;
        }
        address[i] = (unsigned char)value;
        if (i + 1 < sizeof(address) && (*text == ':' || *text == '-' || *text == '.')) ++text;
    }
    return *text ? NULL : copy_ether_address(address);
}

static int ether_space(int c) {
    return c == ' ' || c == '\t' || c == '\r';
}

static int skip_ether_space(FILE *input) {
    int c;
    do c = fgetc(input); while (ether_space(c));
    return c;
}

static void finish_ether_line(FILE *input, int c) {
    while (c != EOF && c != '\n') c = fgetc(input);
}

/* ethers 檔接受冒號分隔的一或兩位十六進位數，省略的尾端八位元組為零。 */
static int read_ether_entry(FILE *input, PcapEtherEntry *entry) {
    for (;;) {
        int c = skip_ether_space(input);
        if (c == EOF) return 0;
        if (ether_hex(c) < 0) {
            finish_ether_line(input, c);
            continue;
        }
        memset(entry, 0, sizeof(*entry));
        for (unsigned i = 0; i < sizeof(entry->address); ++i) {
            int value = ether_hex(c);
            if (value < 0) break;
            c = fgetc(input);
            if (ether_hex(c) >= 0) {
                value = value * 16 + ether_hex(c);
                c = fgetc(input);
            }
            entry->address[i] = (unsigned char)value;
            if (c != ':') break;
            c = fgetc(input);
        }
        if (!ether_space(c)) {
            finish_ether_line(input, c);
            continue;
        }
        c = skip_ether_space(input);
        if (c == EOF) return 0;
        if (c == '#' || c == '\n') {
            finish_ether_line(input, c);
            continue;
        }
        size_t used = 0;
        do {
            if (used + 1 < sizeof(entry->name)) entry->name[used++] = (char)c;
            c = fgetc(input);
        } while (c != EOF && c != '\n' && !ether_space(c) && used + 1 < sizeof(entry->name));
        if (c == EOF) return 0;
        entry->name[used] = '\0';
        finish_ether_line(input, c);
        return 1;
    }
}

PcapEtherEntry *pcap_next_etherent(FILE *input) {
    PcapThreadData *data = thread_data();
    if (!input || !data || !read_ether_entry(input, &data->ether_entry)) return NULL;
    return &data->ether_entry;
}

unsigned char *pcap_ether_hostton(const char *name) {
    PcapThreadData *data = thread_data();
    if (!name || !data) return NULL;
    if (!data->tried_ethers) {
        data->tried_ethers = TRUE;
        data->ethers = fopen("/etc/ethers", "r");
    } else if (data->ethers) {
        rewind(data->ethers);
    }
    if (data->ethers) {
        while (read_ether_entry(data->ethers, &data->ether_entry))
            if (!strcmp(name, data->ether_entry.name)) return copy_ether_address(data->ether_entry.address);
    }
    return NULL;
}
