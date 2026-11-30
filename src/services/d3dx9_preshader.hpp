#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace x64arm::d3dx9 {
class Preshader {
  public:
    using Registers = std::array<std::vector<double>, 8>;

  private:
    struct Register {
        unsigned bank{}, offset{};
    };
    struct Operand {
        Register value, index;
    };
    struct Instruction {
        unsigned opcode{}, width{}, count{};
        bool scalar{};
        std::array<Operand, 8> src{};
        Register dest{};
    };
    Registers initial;
    std::vector<Instruction> ops;

    static void check(bool valid) {
        if (!valid)
            throw std::invalid_argument("Invalid D3DX preshader");
    }
    static unsigned take(std::span<const std::uint8_t> &bytes) {
        check(bytes.size() >= 4);
        unsigned n;
        std::memcpy(&n, bytes.data(), 4);
        bytes = bytes.subspan(4);
        return n;
    }
    Register reg(std::span<const std::uint8_t> &code, unsigned width, bool normalize_bool) {
        Register r{take(code), take(code)};
        check(r.bank && r.bank < initial.size());
        if (normalize_bool && r.bank == 5)
            r.offset /= 4;
        check(r.offset <= 65536 - width);
        const unsigned extent = r.bank == 5 ? r.offset + width : (r.offset + width + 3) & ~3u;
        if (initial[r.bank].size() < extent)
            initial[r.bank].resize(extent);
        return r;
    }
    void decode(std::span<const std::uint8_t> code) {
        unsigned count = take(code);
        check(count <= code.size() / 8);
        while (count--) {
            Instruction ins;
            const unsigned token = take(code);
            ins.count = take(code);
            ins.width = token & 65535;
            ins.opcode = (token >> 20) & 0x7ff;
            ins.scalar = token >> 31;
            const auto op = ins.opcode;
            check(ins.width >= 1 && ins.width <= 4);
            check((op == 0 && !ins.count) ||
                  ((op == 0x100 || op == 0x101 || (op >= 0x103 && op <= 0x10c)) && ins.count == 1) ||
                  (((op >= 0x200 && op <= 0x206) || op == 0x208 || op == 0x500) && ins.count == 2) ||
                  (op == 0x300 && ins.count == 3) ||
                  (op == 0x70e && (ins.count == 6 || ins.count == 8) && ins.width == 1));
            for (unsigned j = 0; j < ins.count; ++j) {
                const auto relative = take(code);
                check(relative <= 1);
                if (relative)
                    ins.src[j].index = reg(code, 1, false);
                ins.src[j].value = reg(code, ins.scalar && !j ? 1 : ins.width, true);
            }
            check(take(code) == 0);
            ins.dest = reg(code, (op == 0x500 || op == 0x70e) ? 1 : ins.width, true);
            check(ins.dest.bank >= 4);
            ops.push_back(ins);
        }
        while (!code.empty()) {
            const auto pad = take(code);
            check(pad == 0xf0f0f0f0 || pad == 0x0f0f0f0f);
        }
    }
    static double calc(unsigned op, double x, double y, double z) {
        switch (op) {
        case 0x100:
            return x;
        case 0x101:
            return -x;
        case 0x103:
            return 1 / x;
        case 0x104:
            return x - std::floor(x);
        case 0x105:
            return std::exp2(x);
        case 0x106:
            return x != 0 ? std::log2(std::abs(x)) : 0;
        case 0x107:
            return 1 / std::sqrt(std::abs(x));
        case 0x108:
            return std::sin(x);
        case 0x109:
            return std::cos(x);
        case 0x10a:
            return std::asin(x);
        case 0x10b:
            return std::acos(x);
        case 0x10c:
            return std::atan(x);
        case 0x200:
            return std::fmin(x, y);
        case 0x201:
            return std::fmax(x, y);
        case 0x202:
            return x < y;
        case 0x203:
            return x >= y;
        case 0x204:
            return x + y;
        case 0x205:
            return x * y;
        case 0x206:
            return std::atan2(x, y);
        case 0x208:
            return 0;
        case 0x300:
            return x >= 0 ? y : z;
        default:
            throw std::invalid_argument("Invalid FXLC opcode");
        }
    }

  public:
    explicit Preshader(std::span<const std::uint8_t> code) {
        const auto version = take(code);
        check(version == 0x54580100 || version == 0x46580200);
        if (version == 0x54580100) {
            initial[3].resize(8);
            initial[4].resize(4);
        }
        bool decoded = false;
        while (!code.empty()) {
            const auto token = take(code);
            if (token == 0xffff) {
                check(code.empty());
                break;
            }
            const auto bytes = size_t((token >> 16) & 0x7fff) * 4;
            check((token & 65535) == 65534 && bytes && bytes <= code.size());
            auto section = code.first(bytes);
            code = code.subspan(bytes);
            const auto tag = take(section);
            if (tag == 0x434c5846) {
                check(!decoded);
                decode(section);
                decoded = true;
            }
            if (tag == 0x54494c43) {
                unsigned n = take(section);
                check(n <= 65536 && n <= section.size() / 8);
                if (initial[1].size() < n)
                    initial[1].resize(n);
                for (unsigned i = 0; i < n; ++i) {
                    const uint64_t lo = take(section);
                    initial[1][i] = std::bit_cast<double>(lo | (uint64_t(take(section)) << 32));
                }
            }
        }
        check(decoded);
    }
    Registers registers() const { return initial; }
    void run(Registers &r) const {
        for (const auto &ins : ops) {
            if (!ins.opcode)
                continue;
            std::array<double, 4> out{};
            for (unsigned k = 0; k < ins.width; ++k) {
                std::array<double, 8> args{};
                for (unsigned j = 0; j < ins.count; ++j) {
                    const auto &s = ins.src[j];
                    const auto &bank = r[s.value.bank];
                    unsigned at = s.value.offset + (ins.scalar && !j ? 0 : k);
                    if (s.index.bank) {
                        const double n = std::nearbyint(r[s.index.bank][s.index.offset]);
                        check(std::isfinite(n) && n >= INT32_MIN && n <= INT32_MAX);
                        at += static_cast<unsigned>(static_cast<int32_t>(n)) * (s.value.bank == 5 ? 1u : 4u);
                        unsigned extent = static_cast<unsigned>(bank.size());
                        at %= s.value.bank == 2 ? std::bit_ceil(extent) : extent;
                    }
                    args[j] = at < bank.size() ? bank[at] : 0;
                }
                if (ins.opcode == 0x500)
                    out[0] += args[0] * args[1];
                else if (ins.opcode == 0x70e) {
                    for (unsigned j = 0; j < ins.count / 2; ++j)
                        out[0] += args[j] * args[j + ins.count / 2];
                } else
                    out[k] = calc(ins.opcode, args[0], args[1], args[2]);
            }
            const unsigned n = ins.opcode == 0x500 || ins.opcode == 0x70e ? 1 : ins.width;
            for (unsigned k = 0; k < n; ++k) {
                const auto bank = ins.dest.bank;
                r[bank][ins.dest.offset + k] = bank == 5   ? double(out[k] != 0)
                                               : bank == 6 ? std::nearbyint(out[k])
                                                           : double(float(out[k]));
            }
        }
    }
    std::array<float, 4> texel(Registers &r, const std::array<float, 4> &position,
                               const std::array<float, 4> &size) const {
        std::copy(position.begin(), position.end(), r[3].begin());
        std::copy(size.begin(), size.end(), r[3].begin() + 4);
        for (unsigned bank = 4; bank <= 7; ++bank)
            std::fill(r[bank].begin(), r[bank].end(), 0);
        run(r);
        return {float(r[4][0]), float(r[4][1]), float(r[4][2]), float(r[4][3])};
    }
};
} // namespace x64arm::d3dx9
