#include "english_vcdiff.h"

#include <algorithm>
#include <array>
#include <vector>

extern "C" {
#include "xz.h"
}

namespace macross_english {
namespace {

/* Generous bounds: the supported patch uses 8 MiB windows. */
constexpr uint64_t kMaxWindowSize = 64ull << 20;
constexpr uint64_t kMaxSourceSegment = 256ull << 20;

enum : uint8_t { kNoop = 0, kAdd = 1, kRun = 2, kCopy = 3 };

struct Half {
    uint8_t type = kNoop;
    uint8_t size = 0;
    uint8_t mode = 0;
};
struct Code {
    Half first;
    Half second;
};

/* RFC 3284 section 5.6, the default instruction code table. */
std::array<Code, 256> default_code_table() {
    std::array<Code, 256> t{};
    size_t i = 0;
    t[i++] = {{kRun, 0, 0}, {}};
    for (uint8_t size = 0; size <= 17; ++size) t[i++] = {{kAdd, size, 0}, {}};
    for (uint8_t mode = 0; mode <= 8; ++mode) {
        t[i++] = {{kCopy, 0, mode}, {}};
        for (uint8_t size = 4; size <= 18; ++size)
            t[i++] = {{kCopy, size, mode}, {}};
    }
    for (uint8_t mode = 0; mode <= 5; ++mode)
        for (uint8_t add = 1; add <= 4; ++add)
            for (uint8_t copy = 4; copy <= 6; ++copy)
                t[i++] = {{kAdd, add, 0}, {kCopy, copy, mode}};
    for (uint8_t mode = 6; mode <= 8; ++mode)
        for (uint8_t add = 1; add <= 4; ++add)
            t[i++] = {{kAdd, add, 0}, {kCopy, 4, mode}};
    for (uint8_t mode = 0; mode <= 8; ++mode)
        t[i++] = {{kCopy, 4, mode}, {kAdd, 1, 0}};
    return t;
}

struct Reader {
    const uint8_t* p;
    const uint8_t* end;

    size_t remaining() const { return size_t(end - p); }
    bool byte(uint8_t& out) {
        if (p >= end) return false;
        out = *p++;
        return true;
    }
    bool var(uint64_t& out) {
        uint64_t value = 0;
        for (int n = 0; n < 10; ++n) {
            uint8_t b;
            if (!byte(b)) return false;
            if (value >> 57) return false;  // would overflow 64 bits
            value = (value << 7) | (b & 0x7Fu);
            if (!(b & 0x80u)) {
                out = value;
                return true;
            }
        }
        return false;
    }
    bool take(uint64_t n, Reader& out) {
        if (n > remaining()) return false;
        out = {p, p + n};
        p += n;
        return true;
    }
};

/* xdelta3 LZMA secondary compression: each section type (data,
 * instructions, addresses) has one XZ stream that runs across the whole
 * patch. Every compressed section is the decompressed size followed by the
 * next sync-flushed piece of that stream, so only the first one carries the
 * stream header and none carries a footer. */
class SectionStream {
public:
    SectionStream() = default;
    SectionStream(const SectionStream&) = delete;
    SectionStream& operator=(const SectionStream&) = delete;
    ~SectionStream() {
        if (dec_) xz_dec_end(dec_);
    }

    bool decompress(Reader section, std::vector<uint8_t>& out,
                    std::string& error) {
        uint64_t size = 0;
        if (!section.var(size) || size > kMaxWindowSize) {
            error = "patch has an invalid compressed section size";
            return false;
        }
        if (finished_) {
            error = "patch continues a finished LZMA section stream";
            return false;
        }
        if (!dec_) {
            xz_crc32_init();
            dec_ = xz_dec_init(XZ_DYNALLOC, 1u << 26);
            if (!dec_) {
                error = "out of memory starting the LZMA decoder";
                return false;
            }
        }
        out.assign(size_t(size), 0);
        xz_buf buf{};
        buf.in = section.p;
        buf.in_size = section.remaining();
        buf.out = out.data();
        buf.out_size = out.size();
        /* A second call lets the decoder take trailing control bytes once
         * the output is full. */
        xz_ret ret = XZ_OK;
        for (int pass = 0; pass < 2 && ret == XZ_OK; ++pass) {
            ret = xz_dec_run(dec_, &buf);
            if (buf.in_pos == buf.in_size) break;
        }
        if (ret == XZ_STREAM_END) finished_ = true;
        if ((ret != XZ_OK && ret != XZ_STREAM_END) ||
            buf.out_pos != buf.out_size || buf.in_pos != buf.in_size) {
            error = "patch has a corrupt LZMA section (xz error " +
                    std::to_string(int(ret)) + ")";
            return false;
        }
        return true;
    }

private:
    xz_dec* dec_ = nullptr;
    bool finished_ = false;
};

uint32_t adler32(const uint8_t* data, size_t size) {
    uint32_t a = 1, b = 0;
    while (size) {
        size_t n = size < 5552 ? size : 5552;
        size -= n;
        while (n--) {
            a += *data++;
            b += a;
        }
        a %= 65521u;
        b %= 65521u;
    }
    return (b << 16) | a;
}

struct AddressCache {
    std::array<uint64_t, 4> near{};
    std::array<uint64_t, 3 * 256> same{};
    size_t next = 0;

    void reset() {
        near.fill(0);
        same.fill(0);
        next = 0;
    }
    bool decode(Reader& addr, uint64_t here, uint8_t mode, uint64_t& out) {
        uint64_t value = 0;
        if (mode == 0) {
            if (!addr.var(value)) return false;
            out = value;
        } else if (mode == 1) {
            if (!addr.var(value) || value > here) return false;
            out = here - value;
        } else if (mode <= 5) {
            if (!addr.var(value)) return false;
            out = near[mode - 2] + value;
        } else if (mode <= 8) {
            uint8_t b;
            if (!addr.byte(b)) return false;
            out = same[size_t(mode - 6) * 256 + b];
        } else {
            return false;
        }
        if (out >= here) return false;
        near[next] = out;
        next = (next + 1) % near.size();
        same[out % same.size()] = out;
        return true;
    }
};

}  // namespace

bool vcdiff_decode(const uint8_t* patch, size_t patch_size,
                   uint64_t source_size, const VcdiffSourceReader& source,
                   const VcdiffTargetSink& sink, std::string& error,
                   const VcdiffProgress& progress) {
    static const std::array<Code, 256> table = default_code_table();
    Reader in{patch, patch + patch_size};

    uint8_t magic[4];
    for (uint8_t& b : magic)
        if (!in.byte(b)) {
            error = "patch is truncated";
            return false;
        }
    if (magic[0] != 0xD6 || magic[1] != 0xC3 || magic[2] != 0xC4 ||
        magic[3] != 0x00) {
        error = "patch is not a VCDIFF file";
        return false;
    }
    uint8_t header = 0;
    if (!in.byte(header) || (header & ~0x07u)) {
        error = "patch has an unsupported VCDIFF header";
        return false;
    }
    uint8_t secondary = 0;
    if ((header & 0x01) && !in.byte(secondary)) {
        error = "patch is truncated";
        return false;
    }
    if (header & 0x01 && secondary != 2) {
        error = "patch uses an unsupported secondary compressor (" +
                std::to_string(int(secondary)) + ")";
        return false;
    }
    if (header & 0x02) {
        error = "patch uses a custom code table, which is not supported";
        return false;
    }
    if (header & 0x04) {
        uint64_t length = 0;
        Reader skipped;
        if (!in.var(length) || !in.take(length, skipped)) {
            error = "patch has a truncated application header";
            return false;
        }
    }

    std::vector<uint8_t> segment;
    std::vector<uint8_t> target;
    std::vector<uint8_t> sections[3];
    SectionStream streams[3];
    AddressCache cache;
    uint64_t output = 0;
    size_t windows = 0;

    while (in.remaining()) {
        uint8_t indicator = 0;
        in.byte(indicator);
        if (indicator & ~0x07u) {
            error = "patch has an unsupported window indicator";
            return false;
        }
        if (indicator & 0x02) {
            error = "patch copies from earlier output (VCD_TARGET), which is not supported";
            return false;
        }
        uint64_t segment_size = 0, segment_pos = 0;
        if (indicator & 0x01) {
            if (!in.var(segment_size) || !in.var(segment_pos) ||
                segment_size > kMaxSourceSegment ||
                segment_pos > source_size ||
                segment_size > source_size - segment_pos) {
                error = "patch window reads outside the source track";
                return false;
            }
            segment.resize(size_t(segment_size));
            if (segment_size && !source(segment_pos, segment.data(), segment.size())) {
                error = "cannot read the source track";
                return false;
            }
        } else {
            segment.clear();
        }

        uint64_t delta_size = 0, target_size = 0;
        Reader delta;
        uint8_t compressed = 0;
        uint64_t lengths[3] = {};
        if (!in.var(delta_size) || !in.take(delta_size, delta) ||
            !delta.var(target_size) || target_size > kMaxWindowSize ||
            !delta.byte(compressed) || (compressed & ~0x07u) ||
            !delta.var(lengths[0]) || !delta.var(lengths[1]) ||
            !delta.var(lengths[2])) {
            error = "patch has a malformed window";
            return false;
        }
        if (compressed && !(header & 0x01)) {
            error = "patch window is compressed but declares no compressor";
            return false;
        }
        uint32_t expected_adler = 0;
        if (indicator & 0x04) {
            uint8_t b[4];
            for (uint8_t& x : b)
                if (!delta.byte(x)) {
                    error = "patch window is truncated";
                    return false;
                }
            expected_adler = (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) |
                             (uint32_t(b[2]) << 8) | uint32_t(b[3]);
        }
        Reader parts[3];
        for (int s = 0; s < 3; ++s) {
            Reader raw;
            if (!delta.take(lengths[s], raw)) {
                error = "patch window sections are truncated";
                return false;
            }
            if (compressed & (1u << s)) {
                if (!streams[s].decompress(raw, sections[s], error)) return false;
                parts[s] = {sections[s].data(),
                            sections[s].data() + sections[s].size()};
            } else {
                parts[s] = raw;
            }
        }
        if (delta.remaining()) {
            error = "patch window has trailing bytes";
            return false;
        }
        Reader& data = parts[0];
        Reader& inst = parts[1];
        Reader& addr = parts[2];

        target.resize(size_t(target_size));
        uint64_t pos = 0;
        cache.reset();
        while (inst.remaining()) {
            uint8_t opcode = 0;
            inst.byte(opcode);
            const Code& code = table[opcode];
            for (const Half* half : {&code.first, &code.second}) {
                if (half->type == kNoop) continue;
                uint64_t size = half->size;
                if (size == 0 && !inst.var(size)) {
                    error = "patch has a truncated instruction";
                    return false;
                }
                if (size > target_size - pos) {
                    error = "patch instruction overruns its window";
                    return false;
                }
                uint8_t* dst = target.data() + pos;
                if (half->type == kAdd) {
                    Reader bytes;
                    if (!data.take(size, bytes)) {
                        error = "patch data section is truncated";
                        return false;
                    }
                    std::copy(bytes.p, bytes.end, dst);
                } else if (half->type == kRun) {
                    uint8_t b;
                    if (!data.byte(b)) {
                        error = "patch data section is truncated";
                        return false;
                    }
                    std::fill(dst, dst + size, b);
                } else {
                    const uint64_t here = segment_size + pos;
                    uint64_t from = 0;
                    if (!cache.decode(addr, here, half->mode, from)) {
                        error = "patch has an invalid copy address";
                        return false;
                    }
                    for (uint64_t k = 0; k < size; ++k) {
                        const uint64_t at = from + k;
                        dst[k] = at < segment_size
                                     ? segment[size_t(at)]
                                     : target[size_t(at - segment_size)];
                    }
                }
                pos += size;
            }
        }
        if (pos != target_size || data.remaining() || addr.remaining()) {
            error = "patch window does not decode to its declared size";
            return false;
        }
        if ((indicator & 0x04) &&
            adler32(target.data(), target.size()) != expected_adler) {
            error = "patch window checksum failed";
            return false;
        }
        if (!sink(output, target.data(), target.size())) {
            if (error.empty()) error = "decoding was stopped";
            return false;
        }
        output += target_size;
        ++windows;
        if (progress &&
            !progress(windows, size_t(in.p - patch), patch_size)) {
            error = "Preparation canceled.";
            return false;
        }
    }
    if (!windows) {
        error = "patch contains no windows";
        return false;
    }
    return true;
}

}  // namespace macross_english
