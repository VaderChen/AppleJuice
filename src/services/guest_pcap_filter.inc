/* WPCAP 的 classic BPF 使用 32 位元暫存器，封包則使用網路位元組序。 */
typedef struct {
    uint16_t code;
    uint8_t jt, jf;
    uint32_t k;
} PcapInsn;

typedef struct {
    uint32_t count;
    PcapInsn *instructions;
} PcapProgram;

typedef struct {
    int32_t seconds, microseconds;
    uint32_t captured, original;
} PcapPacketHeader;

_Static_assert(sizeof(PcapInsn) == 8 && sizeof(PcapPacketHeader) == 16, "WPCAP ABI");
_Static_assert(sizeof(PcapProgram) == 2 * sizeof(void *), "bpf_program ABI");

enum FilterAction {
    BPF_UNKNOWN, BPF_LOAD, BPF_STORE, BPF_ADD, BPF_SUB, BPF_MUL, BPF_DIVIDE, BPF_OR_BITS, BPF_AND_BITS, BPF_LEFT_SHIFT, BPF_RIGHT_SHIFT,
    BPF_NEGATE, BPF_MODULO, BPF_XOR_BITS, BPF_JUMP, BPF_EQUAL, BPF_GREATER, BPF_AT_LEAST, BPF_BITS_SET, BPF_RETURN_VALUE, BPF_TAX, BPF_TXA
};
enum FilterOperand {
    BPF_ARG_NONE, BPF_ARG_DECIMAL, BPF_ARG_HEX, BPF_ARG_INDEX_REGISTER, BPF_ARG_ABSOLUTE, BPF_ARG_INDIRECT, BPF_ARG_MEMORY_WORD, BPF_ARG_WIRE_LENGTH,
    BPF_ARG_HEADER_NIBBLE, BPF_ARG_TARGET
};
typedef struct {
    uint8_t action, operand;
    const char *mnemonic;
} FilterOpcode;

/* 同一份解碼表也決定文字表示及哪些編碼合法。K 與 X 只差來源位元。 */
#define FILTER_PAIR(code, action, format, name) \
    [code] = {action, format, name}, [code | 8] = {action, BPF_ARG_INDEX_REGISTER, name}
static const FilterOpcode filter_opcodes[] = {
    [0x00] = {BPF_LOAD, BPF_ARG_HEX, "ld"},             [0x01] = {BPF_LOAD, BPF_ARG_HEX, "ldx"},
    [0x02] = {BPF_STORE, BPF_ARG_MEMORY_WORD, "st"},    [0x03] = {BPF_STORE, BPF_ARG_MEMORY_WORD, "stx"},
    [0x20] = {BPF_LOAD, BPF_ARG_ABSOLUTE, "ld"},        [0x28] = {BPF_LOAD, BPF_ARG_ABSOLUTE, "ldh"},
    [0x30] = {BPF_LOAD, BPF_ARG_ABSOLUTE, "ldb"},       [0x40] = {BPF_LOAD, BPF_ARG_INDIRECT, "ld"},
    [0x48] = {BPF_LOAD, BPF_ARG_INDIRECT, "ldh"},       [0x50] = {BPF_LOAD, BPF_ARG_INDIRECT, "ldb"},
    [0x60] = {BPF_LOAD, BPF_ARG_MEMORY_WORD, "ld"},     [0x61] = {BPF_LOAD, BPF_ARG_MEMORY_WORD, "ldx"},
    [0x80] = {BPF_LOAD, BPF_ARG_WIRE_LENGTH, "ld"},     [0x81] = {BPF_LOAD, BPF_ARG_WIRE_LENGTH, "ldx"},
    [0xb1] = {BPF_LOAD, BPF_ARG_HEADER_NIBBLE, "ldxb"},
    FILTER_PAIR(0x04, BPF_ADD, BPF_ARG_DECIMAL, "add"),       FILTER_PAIR(0x14, BPF_SUB, BPF_ARG_DECIMAL, "sub"),
    FILTER_PAIR(0x24, BPF_MUL, BPF_ARG_DECIMAL, "mul"),       FILTER_PAIR(0x34, BPF_DIVIDE, BPF_ARG_DECIMAL, "div"),
    FILTER_PAIR(0x44, BPF_OR_BITS, BPF_ARG_HEX, "or"),        FILTER_PAIR(0x54, BPF_AND_BITS, BPF_ARG_HEX, "and"),
    FILTER_PAIR(0x64, BPF_LEFT_SHIFT, BPF_ARG_DECIMAL, "lsh"), FILTER_PAIR(0x74, BPF_RIGHT_SHIFT, BPF_ARG_DECIMAL, "rsh"),
    [0x84] = {BPF_NEGATE, BPF_ARG_NONE, "neg"},
    FILTER_PAIR(0x94, BPF_MODULO, BPF_ARG_DECIMAL, "mod"),    FILTER_PAIR(0xa4, BPF_XOR_BITS, BPF_ARG_HEX, "xor"),
    [0x05] = {BPF_JUMP, BPF_ARG_TARGET, "ja"},
    FILTER_PAIR(0x15, BPF_EQUAL, BPF_ARG_HEX, "jeq"),         FILTER_PAIR(0x25, BPF_GREATER, BPF_ARG_HEX, "jgt"),
    FILTER_PAIR(0x35, BPF_AT_LEAST, BPF_ARG_HEX, "jge"),      FILTER_PAIR(0x45, BPF_BITS_SET, BPF_ARG_HEX, "jset"),
    [0x06] = {BPF_RETURN_VALUE, BPF_ARG_DECIMAL, "ret"}, [0x16] = {BPF_RETURN_VALUE, BPF_ARG_NONE, "ret"},
    [0x07] = {BPF_TAX, BPF_ARG_NONE, "tax"},             [0x87] = {BPF_TXA, BPF_ARG_NONE, "txa"}
};
#undef FILTER_PAIR

enum { FILTER_MAX_INSTRUCTIONS = 3060000, FILTER_SCRATCH_WORDS = 16, FILTER_BACK_JUMPS = 64 };

static const FilterOpcode *filter_opcode(unsigned code) {
    static const FilterOpcode unknown = {BPF_UNKNOWN, BPF_ARG_NONE, "unimp"};
    return code < ARRAYSIZE(filter_opcodes) && filter_opcodes[code].action != BPF_UNKNOWN
           ? &filter_opcodes[code] : &unknown;
}

/* 先在整數域檢查位址，避免 Win32 的指令或封包指標繞回低位址。 */
static int filter_code_fits(const PcapInsn *code, uint32_t count) {
    return (uintptr_t)code <= UINTPTR_MAX - (size_t)count * sizeof(*code);
}

int bpf_validate(const PcapInsn *code, int count) {
    if (!code || count < 1 || count > FILTER_MAX_INSTRUCTIONS || !filter_code_fits(code, (uint32_t)count)) return 0;
    for (uint32_t i = 0; i < (uint32_t)count; ++i) {
        const PcapInsn *insn = &code[i];
        const FilterOpcode *op = filter_opcode(insn->code);
        if (op->action == BPF_UNKNOWN ||
            (op->operand == BPF_ARG_MEMORY_WORD && insn->k >= FILTER_SCRATCH_WORDS)) return 0;
        if (op->operand == BPF_ARG_DECIMAL) {
            if ((op->action == BPF_DIVIDE || op->action == BPF_MODULO) && !insn->k) return 0;
            if ((op->action == BPF_LEFT_SHIFT || op->action == BPF_RIGHT_SHIFT) && insn->k >= 32) return 0;
        }
        if (op->action == BPF_JUMP) {
            /* 相對位移為有號 32 位元，允許返回合法指令（例如追蹤 IPv6 延伸表頭）。 */
            if (insn->k == UINT32_MAX || i + 1u + insn->k >= (uint32_t)count) return 0;
        } else if (op->action >= BPF_EQUAL && op->action <= BPF_BITS_SET) {
            if (i + 1u + insn->jt >= (uint32_t)count || i + 1u + insn->jf >= (uint32_t)count) return 0;
        }
    }
    return filter_opcode(code[count - 1].code)->action == BPF_RETURN_VALUE;
}

static int load_packet_word(const uint8_t *packet, uint32_t captured, uint32_t offset,
                            unsigned width, uint32_t *value) {
    if (!packet || offset > captured || width > captured - offset) return 0;
    if ((uintptr_t)packet > UINTPTR_MAX - (offset + width - 1u)) return 0;
    uint32_t word = packet[offset];
    for (unsigned i = 1; i < width; ++i) word = (word << 8) | packet[offset + i];
    *value = word;
    return 1;
}

static uint32_t run_packet_filter(const PcapInsn *code, uint32_t count, const uint8_t *packet,
                                  uint32_t wire_length, uint32_t captured) {
    uint32_t a = 0, x = 0, scratch[FILTER_SCRATCH_WORDS] = {0};
    unsigned back_jumps = 0;
    if (!count || count > FILTER_MAX_INSTRUCTIONS || !filter_code_fits(code, count + UINT8_MAX)) return 0;
    for (uint32_t ip = 0; ip < count;) {
        const PcapInsn *insn = &code[ip++];
        const FilterOpcode *op = filter_opcode(insn->code);
        uint32_t k = insn->k;
        uint32_t value = op->operand == BPF_ARG_INDEX_REGISTER ? x : k;
        switch (op->action) {
        case BPF_LOAD:
            switch (op->operand) {
            case BPF_ARG_ABSOLUTE: case BPF_ARG_INDIRECT: {
                if (op->operand == BPF_ARG_INDIRECT) {
                    if (k > UINT32_MAX - x) return 0;
                    k += x;
                }
                unsigned width = 4u >> ((insn->code >> 3) & 3u);
                if (!load_packet_word(packet, captured, k, width, &value)) return 0;
                break;
            }
            case BPF_ARG_HEADER_NIBBLE:
                if (!load_packet_word(packet, captured, k, 1, &value)) return 0;
                value = (value & 15u) * 4u;
                break;
            case BPF_ARG_MEMORY_WORD:
                if (k >= FILTER_SCRATCH_WORDS) return 0;
                value = scratch[k];
                break;
            case BPF_ARG_WIRE_LENGTH: value = wire_length; break;
            }
            if (insn->code & 1) x = value;
            else a = value;
            break;
        case BPF_STORE:
            if (k >= FILTER_SCRATCH_WORDS) return 0;
            scratch[k] = (insn->code & 1) ? x : a;
            break;
        case BPF_ADD: a += value; break;
        case BPF_SUB: a -= value; break;
        case BPF_MUL: a *= value; break;
        case BPF_DIVIDE: if (!value) return 0; a /= value; break;
        case BPF_MODULO: if (!value) return 0; a %= value; break;
        case BPF_AND_BITS: a &= value; break;
        case BPF_OR_BITS: a |= value; break;
        case BPF_XOR_BITS: a ^= value; break;
        case BPF_LEFT_SHIFT: a = value < 32 ? a << value : 0; break;
        case BPF_RIGHT_SHIFT: a = value < 32 ? a >> value : 0; break;
        case BPF_NEGATE: a = 0u - a; break;
        case BPF_TAX: x = a; break;
        case BPF_TXA: a = x; break;
        case BPF_JUMP:
            if ((int32_t)k < 0 && (k == UINT32_MAX || ++back_jumps > FILTER_BACK_JUMPS)) return 0;
            ip += k;
            break;
        case BPF_EQUAL:   ip += (a == value) ? insn->jt : insn->jf; break;
        case BPF_GREATER: ip += (a > value) ? insn->jt : insn->jf; break;
        case BPF_AT_LEAST: ip += (a >= value) ? insn->jt : insn->jf; break;
        case BPF_BITS_SET: ip += (a & value) ? insn->jt : insn->jf; break;
        case BPF_RETURN_VALUE: return op->operand == BPF_ARG_NONE ? a : value;
        default: return 0;
        }
    }
    return 0;
}

uint32_t bpf_filter(const PcapInsn *code, const uint8_t *packet, uint32_t wire_length, uint32_t captured) {
    return code ? run_packet_filter(code, FILTER_MAX_INSTRUCTIONS, packet, wire_length, captured) : UINT32_MAX;
}

int pcap_offline_filter(const PcapProgram *program, const PcapPacketHeader *header, const uint8_t *packet) {
    if (!program || !program->instructions || !header) return 0;
    return (int)run_packet_filter(program->instructions, program->count, packet, header->original, header->captured);
}

void pcap_freecode(PcapProgram *program) {
    if (!program) return;
    free(program->instructions);
    program->instructions = NULL;
    program->count = 0;
}

char *bpf_image(const PcapInsn *insn, int number) {
    PcapThreadData *data = thread_data();
    if (!insn || !data) return NULL;
    const FilterOpcode *op = filter_opcode(insn->code);
    char operand[64];
    const char *text = operand;
    int k = (int)insn->k;
    uint32_t next = (uint32_t)number + 1u;
    switch (op->operand) {
    case BPF_ARG_DECIMAL: _snprintf(operand, sizeof operand, "#%d", k); break;
    case BPF_ARG_HEX: _snprintf(operand, sizeof operand, "#0x%x", insn->k); break;
    case BPF_ARG_ABSOLUTE: _snprintf(operand, sizeof operand, "[%d]", k); break;
    case BPF_ARG_INDIRECT: _snprintf(operand, sizeof operand, "[x + %d]", k); break;
    case BPF_ARG_MEMORY_WORD: _snprintf(operand, sizeof operand, "M[%d]", k); break;
    case BPF_ARG_HEADER_NIBBLE: _snprintf(operand, sizeof operand, "4*([%d]&0xf)", k); break;
    case BPF_ARG_TARGET: _snprintf(operand, sizeof operand, "%d", (int)(next + insn->k)); break;
    case BPF_ARG_WIRE_LENGTH: text = "#pktlen"; break;
    case BPF_ARG_INDEX_REGISTER: text = "x"; break;
    default:
        if (op->action == BPF_UNKNOWN) _snprintf(operand, sizeof operand, "0x%x", (unsigned)insn->code);
        else text = "";
    }
    char *image = data->filter_image;
    if ((insn->code & 7) == 5 && (insn->code & 0xf0)) {
        _snprintf(image, sizeof(data->filter_image), "(%03d) %-8s %-16s jt %d\tjf %d",
                  number, op->mnemonic, text, (int)(next + insn->jt), (int)(next + insn->jf));
    } else if (*text) {
        _snprintf(image, sizeof(data->filter_image), "(%03d) %-8s %s", number, op->mnemonic, text);
    } else {
        _snprintf(image, sizeof(data->filter_image), "(%03d) %s", number, op->mnemonic);
    }
    return image;
}

void bpf_dump(const PcapProgram *program, int option) {
    if (!program) return;
    int count = (int)program->count;
    if (option > 2) printf("%d\n", count);
    for (int i = 0; i < count; ++i) {
        const PcapInsn *insn = &program->instructions[i];
        if (option > 2) {
            printf("%u %u %u %u\n", (unsigned)insn->code, (unsigned)insn->jt, (unsigned)insn->jf, insn->k);
        } else if (option == 2) {
            printf("{ 0x%x, %d, %d, 0x%08x },\n", (unsigned)insn->code, insn->jt, insn->jf, insn->k);
        } else {
            char *line = bpf_image(insn, i);
            if (line) puts(line);
        }
    }
}
