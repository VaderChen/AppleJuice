#include "x64arm/windows_services.hpp"
#include "pcap_file_info.h"
#include <pcap/pcap.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <utility>

namespace x64arm {
namespace {
// Darwin 將不同的檔案 LINKTYPE 映射到相同的 DLT。旁讀首個鏈路型別，保留
// Windows 的編號。僅保留區塊表頭，stdin 與無法倒帶的串流也適用。
struct CaptureLink {
    std::array<std::uint8_t, 24> bytes{};
    std::size_t filled{}, wanted{12};
    std::uint32_t skip{};
    int value{-1};
    bool first{true}, little{}, classic{}, done{};

    std::uint32_t number(std::size_t offset, unsigned width) const {
        std::uint32_t result = 0;
        for (unsigned i = 0; i < width; ++i)
            result = (result << 8) | bytes[offset + (little ? width - i - 1 : i)];
        return result;
    }
    void feed(std::span<const std::uint8_t> input) {
        while (!done && !input.empty()) {
            const auto dropped = std::min<std::size_t>(skip, input.size());
            skip -= static_cast<std::uint32_t>(dropped);
            input = input.subspan(dropped);
            const auto copied = std::min(wanted - filled, input.size());
            std::copy_n(input.begin(), copied, bytes.begin() + filled);
            input = input.subspan(copied);
            filled += copied;
            if (filled < wanted) return;
            if (first) {
                first = false;
                classic = number(0, 4) != 0x0a0d0d0a;
                if (classic) {
                    // 所有 libpcap 支援的傳統 magic 在原始高位元組都是 0xa1。
                    little = bytes[3] == 0xa1;
                    wanted = 24;
                    continue;
                }
            }
            if (classic) {
                value = static_cast<int>(number(20, 4) & 0x03ffffffU);
                done = true;
                return;
            }
            if (number(0, 4) == 0x0a0d0d0a) little = bytes[8] == 0x4d;
            if (number(0, 4) == 1) {
                value = static_cast<int>(number(8, 2));
                done = true;
                return;
            }
            const auto size = number(4, 4);
            if (size < wanted) { done = true; return; }
            skip = size - static_cast<std::uint32_t>(wanted);
            filled = 0;
        }
    }
    int windows_dlt(int fallback) const {
        // libpcap 也會識別舊 AIX 檔案裡的介面編號，該轉換以解碼器結果為準。
        switch (value) {
        case 100: return 11;  // ATM_RFC1483
        case 101: return 12;  // RAW
        case 102: return 15;  // SLIP_BSDOS
        case 103: return 16;  // PPP_BSDOS
        case 106: return 19;  // ATM_CLIP
        case 149: case 246: case 258: return value; // USER2、PFSYNC、PKTAP
        default: return fallback;
        }
    }
};

using ReadStream = std::function<int(std::uint64_t, char*, std::size_t)>;
struct CaptureReader {
    std::uint64_t stream{};
    FILE* proxy{};
    pcap_t* decoder{};
    const ReadStream* read{};
    std::exception_ptr failure;
    CaptureLink link;
    pcap_pkthdr* packet_header{};
    const u_char* packet{};
    bool pending{};

    ~CaptureReader() {
        if (decoder) pcap_close(decoder);
        if (proxy) std::fclose(proxy);
    }
    static int read_bytes(void* cookie, char* destination, int size) noexcept {
        auto& reader = *static_cast<CaptureReader*>(cookie);
        try {
            if (reader.read && size >= 0) {
                const int count = (*reader.read)(reader.stream, destination, static_cast<std::size_t>(size));
                if (count > 0 && !reader.link.done)
                    reader.link.feed({reinterpret_cast<const std::uint8_t*>(destination), static_cast<std::size_t>(count)});
                return count;
            }
        } catch (const std::bad_alloc&) {
            errno = ENOMEM;
            return -1;
        } catch (...) {
            // 保存客體記憶體故障，離開 C 解析器後由引擎照常處理。
            reader.failure = std::current_exception();
        }
        errno = EIO;
        return -1;
    }
    static int close_proxy(void* cookie) noexcept {
        static_cast<CaptureReader*>(cookie)->proxy = nullptr;
        return 0;
    }
    FILE* open_proxy() {
#if defined(__GLIBC__)
        cookie_io_functions_t io{};
        io.read = [](void* cookie, char* data, std::size_t size) -> ssize_t {
            return read_bytes(cookie, data, static_cast<int>(std::min<std::size_t>(size, INT_MAX)));
        };
        io.close = close_proxy;
        proxy = fopencookie(this, "r", io);
#else
        proxy = funopen(this, read_bytes, nullptr, nullptr, close_proxy);
#endif
        if (proxy) std::setvbuf(proxy, nullptr, _IONBF, 0);
        return proxy;
    }
};

struct Reading {
    CaptureReader& reader;
    Reading(CaptureReader& reader, const ReadStream& read) : reader(reader) { reader.read = &read; }
    ~Reading() { reader.read = nullptr; }
    void check() {
        if (auto failure = std::exchange(reader.failure, {})) std::rethrow_exception(failure);
    }
};

void write_error(GuestMemory& memory, std::uint64_t address, const char* message) {
    if (!address) return;
    const auto size = std::min<std::size_t>(std::strlen(message), PCAP_ERRBUF_SIZE - 1);
    memory.write(GuestAddress{address}, {reinterpret_cast<const std::uint8_t*>(message), size});
    memory.store(GuestAddress{address + size}, 8, 0);
}
}

struct PcapFileServices {
    std::map<std::uint64_t, std::unique_ptr<CaptureReader>> readers;
};

static_assert(sizeof(PcapFileInfo) == 24);

std::optional<std::uint32_t> WindowsServices::invoke_pcap_file(
        GuestState& state, GuestMemory& memory, const WindowsServiceDescriptor& service) {
    const WindowsCall call(state, memory, service);
    const auto key = call(0);
    auto finish = [&](int result) {
        call.return_to(state, static_cast<std::uint32_t>(result));
        return std::optional<std::uint32_t>{};
    };
    if (!pcap_files_) pcap_files_ = std::make_shared<PcapFileServices>();
    auto& readers = pcap_files_->readers;
    if (service.symbol == "CloseCaptureFile") {
        readers.erase(key);
        return finish(0);
    }
    const ReadStream read = [&](std::uint64_t stream, char* destination, std::size_t size) {
        auto* file = crt_file(stream);
        if (!file) { errno = EBADF; return -1; }
        auto bytes = read_crt_file(memory, *file, size, true);
        crt_buffer_fields(memory, *file);
        if (bytes.empty() && file->error) { errno = EIO; return -1; }
        if (!bytes.empty()) std::memcpy(destination, bytes.data(), bytes.size());
        return static_cast<int>(bytes.size());
    };
    const auto error = [&](const char* message) {
        write_error(memory, call(4), message);
        return finish(-1);
    };
    if (service.symbol == "OpenCaptureFile") {
        if (!key || readers.contains(key)) return error("Invalid capture handle");
        auto reader = std::make_unique<CaptureReader>();
        reader->stream = call(1);
        const auto dest = GuestAddress{call(3)};
        memory.check(dest, sizeof(PcapFileInfo), Access::Write);
        if (!reader->open_proxy()) return error(std::strerror(errno));
        char message[PCAP_ERRBUF_SIZE]{};
        {
            Reading active(*reader, read);
            reader->decoder = pcap_fopen_offline_with_tstamp_precision(reader->proxy, static_cast<unsigned>(call(2)), message);
            active.check();
        }
        if (!reader->decoder) return error(message);
        auto* decoder = reader->decoder;
        const PcapFileInfo info{reader->link.windows_dlt(pcap_datalink(decoder)), pcap_snapshot(decoder),
                                static_cast<std::uint32_t>(pcap_datalink_ext(decoder)), pcap_is_swapped(decoder),
                                pcap_major_version(decoder), pcap_minor_version(decoder)};
        memory.write(dest, {reinterpret_cast<const std::uint8_t*>(&info), sizeof(info)});
        readers.emplace(key, std::move(reader));
        return finish(0);
    }
    const auto found = readers.find(key);
    if (found == readers.end()) return error("Invalid capture handle");
    auto& reader = *found->second;
    if (!reader.pending) {
        Reading active(reader, read);
        const int status = pcap_next_ex(reader.decoder, &reader.packet_header, &reader.packet);
        active.check();
        if (status == PCAP_ERROR) return error(pcap_geterr(reader.decoder));
        if (status != 1) return finish(status);
        reader.pending = true;
    }
    const auto& packet = *reader.packet_header;
    const std::array<std::uint32_t, 4> header{static_cast<std::uint32_t>(packet.ts.tv_sec),
        static_cast<std::uint32_t>(packet.ts.tv_usec), packet.caplen, packet.len};
    memory.write(GuestAddress{call(1)}, {reinterpret_cast<const std::uint8_t*>(header.data()), sizeof(header)});
    // 擴充客體緩衝時保留目前封包；再次呼叫才能複製並消耗它。
    if (!call(2) || call(3) < packet.caplen) return finish(2);
    if (packet.caplen) memory.write(GuestAddress{call(2)}, {reader.packet, packet.caplen});
    reader.pending = false;
    return finish(1);
}
}
