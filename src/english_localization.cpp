#include "english_localization.h"

#include "english_localization_ranges.h"
#include "english_vcdiff.h"

#include "iso_reader.h"
#include "mod_packages.h"
#include "psx_path_utf8.h"
#include "psx_sha256.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#endif

namespace fs = std::filesystem;

namespace macross_english {
namespace {

using PSXRecompV4::ModPrepareContext;

constexpr const char* kPackageId = "macross.localization.english";
constexpr const char* kFeatureId = "english";
constexpr const char* kPreparerId = "macross.english";
constexpr const char* kResourceId = "sectors";
constexpr const char* kGameId = "SLPS-02237";

/* The official NXP1000 v1.0 release asset. */
constexpr const wchar_t* kPatchHost = L"github.com";
constexpr const wchar_t* kPatchPath =
    L"/NXP1000/Macross-VFX2-English/releases/download/v1.0/"
    L"Macross_VFX2_ENG.xdelta";
constexpr const char* kPatchUrl =
    "https://github.com/NXP1000/Macross-VFX2-English/releases/download/v1.0/"
    "Macross_VFX2_ENG.xdelta";
constexpr const char* kPatchName = "Macross_VFX2_ENG.xdelta";
constexpr uint64_t kPatchSize = 191636;
constexpr const char* kPatchSha256 =
    "e26291021c82e49a4c7e429c82fa729775ba6311df757e6355a28335c7caa66a";

/* Track 1 of Redump "Macross VF-X2 (Japan)" before and after the patch. */
constexpr uint32_t kTrackSectors = 183192;
constexpr uint64_t kTrackSize = uint64_t(kTrackSectors) * 2352;
constexpr const char* kPatchedTrackSha256 =
    "d280676a7a36c6cbb3ece7cc5a589433d64f8c1687f557fd54ee7691e1a2f801";

constexpr const char* kCacheFolder = "macross-vfx2-english";

std::string hex(const uint8_t digest[32]) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (int i = 0; i < 32; ++i) {
        out += digits[digest[i] >> 4];
        out += digits[digest[i] & 15];
    }
    return out;
}

std::string sha256_hex(const std::vector<uint8_t>& data) {
    uint8_t digest[32];
    psx_sha256_compute(data.data(), data.size(), digest);
    return hex(digest);
}

bool read_file(const fs::path& path, std::vector<uint8_t>& out,
               uint64_t max_size) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec || size > max_size) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.resize(size_t(size));
    in.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
    return in.gcount() == std::streamsize(out.size());
}

/* Write next to the destination, then move into place, so a crash or a
 * second process never sees a half-written file under the final name. */
bool write_file_atomic(const fs::path& path, const std::vector<uint8_t>& data,
                       std::string& reason) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    fs::path temp = path;
    temp += ".partial";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data.data()),
                  std::streamsize(data.size()));
        if (!out) {
            reason = "cannot write " + psx_path::utf8(temp);
            fs::remove(temp, ec);
            return false;
        }
    }
    fs::remove(path, ec);
    fs::rename(temp, path, ec);
    if (ec) {
        reason = "cannot write " + psx_path::utf8(path) + ": " + ec.message();
        fs::remove(temp, ec);
        return false;
    }
    return true;
}

fs::path cache_dir(const ModPrepareContext& context) {
    return context.cache_root / kCacheFolder;
}

fs::path sectors_path(const ModPrepareContext& context) {
    return cache_dir(context) /
           ("sectors-" + std::string(kSectorsSha256, 16) + ".bin");
}

bool valid_sectors(const fs::path& path) {
    std::vector<uint8_t> data;
    return read_file(path, data, kSectorsSize) && data.size() == kSectorsSize &&
           sha256_hex(data) == kSectorsSha256;
}

bool valid_patch(const std::vector<uint8_t>& data) {
    return data.size() == kPatchSize && sha256_hex(data) == kPatchSha256;
}

#if defined(_WIN32)
struct HttpHandle {
    HINTERNET handle = nullptr;
    explicit HttpHandle(HINTERNET h) : handle(h) {}
    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;
    ~HttpHandle() {
        if (handle) WinHttpCloseHandle(handle);
    }
    explicit operator bool() const { return handle != nullptr; }
};

/* WinHTTP ships with Windows, honours the system proxy, and follows GitHub's
 * redirect to its download host. */
bool download_patch(std::vector<uint8_t>& out, std::string& reason) {
#ifdef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
    const DWORD access = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
#else
    const DWORD access = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
#endif
    HttpHandle session(WinHttpOpen(L"MacrossVFX2Recomp", access,
                                   WINHTTP_NO_PROXY_NAME,
                                   WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        reason = "cannot start a download";
        return false;
    }
    WinHttpSetTimeouts(session.handle, 15000, 15000, 30000, 30000);
    HttpHandle connection(WinHttpConnect(session.handle, kPatchHost,
                                         INTERNET_DEFAULT_HTTPS_PORT, 0));
    HttpHandle request(connection
        ? WinHttpOpenRequest(connection.handle, L"GET", kPatchPath, nullptr,
                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                             WINHTTP_FLAG_SECURE)
        : nullptr);
    if (!request ||
        !WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) {
        reason = "cannot reach GitHub (Windows error " +
                 std::to_string(GetLastError()) + ")";
        return false;
    }
    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.handle,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                             WINHTTP_NO_HEADER_INDEX) ||
        status != 200) {
        reason = "GitHub answered the download with HTTP " +
                 std::to_string(status);
        return false;
    }
    out.clear();
    for (;;) {
        uint8_t chunk[16384];
        DWORD got = 0;
        if (!WinHttpReadData(request.handle, chunk, sizeof(chunk), &got)) {
            reason = "the download was interrupted";
            return false;
        }
        if (!got) break;
        if (out.size() + got > kPatchSize) {
            reason = "the downloaded patch is larger than the official v1.0 file";
            return false;
        }
        out.insert(out.end(), chunk, chunk + got);
    }
    return true;
}
#else
bool download_patch(std::vector<uint8_t>&, std::string& reason) {
    reason = "downloading is only built into the Windows release";
    return false;
}
#endif

/* The official patch: a verified copy in the cache or beside the game,
 * otherwise downloaded once into the cache. */
bool load_patch(const ModPrepareContext& context, std::vector<uint8_t>& patch,
                std::string& reason) {
    const fs::path cached = cache_dir(context) / kPatchName;
    for (const fs::path& candidate : {cached, context.application_dir / kPatchName})
        if (read_file(candidate, patch, kPatchSize) && valid_patch(patch))
            return true;

    std::string download_error;
    if (!download_patch(patch, download_error) || !valid_patch(patch)) {
        if (download_error.empty())
            download_error = "the downloaded file is not the official v1.0 patch";
        reason = "could not download the English patch: " + download_error +
                 ". Connect to the internet and launch again, or download " +
                 std::string(kPatchUrl) + " yourself and put it in " +
                 psx_path::utf8(cache_dir(context)) + " or beside the game.";
        return false;
    }
    std::string ignored;
    write_file_atomic(cached, patch, ignored);  // a failed cache only costs a re-download
    return true;
}

/* Reads byte ranges of Track 1 from a .cue/.bin or .chd through the same
 * reader the game mounts discs with. */
class TrackReader {
public:
    bool open(const fs::path& disc, std::string& reason) {
        std::string narrow;
        try {
            narrow = disc.string();
        } catch (const std::exception&) {
            reason = "the disc path cannot be opened; move the disc to a folder "
                     "with a plain name";
            return false;
        }
        if (!reader_.Open(narrow)) {
            reason = "cannot open the disc " + psx_path::utf8(disc);
            return false;
        }
        if (reader_.TrackCount() < 1 || reader_.TrackIsAudio(1) ||
            reader_.GetSectorCount() < kTrackSectors) {
            reason = "the disc does not have the expected data track";
            return false;
        }
        return true;
    }

    bool read(uint64_t offset, uint8_t* out, size_t size) {
        if (offset > kTrackSize || size > kTrackSize - offset) return false;
        while (size) {
            const uint32_t lba = uint32_t(offset / 2352);
            const size_t within = size_t(offset % 2352);
            if (lba != cached_lba_) {
                if (!reader_.ReadRawSector(lba, sector_)) return false;
                cached_lba_ = lba;
            }
            const size_t n = std::min(size, size_t(2352) - within);
            std::memcpy(out, sector_ + within, n);
            out += n;
            offset += n;
            size -= n;
        }
        return true;
    }

private:
    PS1::ISOReader reader_;
    uint8_t sector_[2352] = {};
    uint32_t cached_lba_ = UINT32_MAX;
};

bool report(const ModPrepareContext& context, float fraction,
            const std::string& text) {
    return !context.progress || context.progress(fraction, text);
}

bool prepare(const ModPrepareContext& context,
             std::map<std::string, fs::path>& outputs, std::string& reason) {
    if (context.feature_id != kFeatureId) {
        reason = "unknown feature " + context.feature_id;
        return false;
    }
    const fs::path destination = sectors_path(context);
    if (valid_sectors(destination)) {
        outputs[kResourceId] = destination;
        return true;
    }

    if (!report(context, 0.02f, "Getting the English patch")) {
        reason = "Preparation canceled.";
        return false;
    }
    std::vector<uint8_t> patch;
    if (!load_patch(context, patch, reason)) return false;

    TrackReader track;
    if (!track.open(context.disc_path, reason)) return false;

    std::vector<uint8_t> sectors(static_cast<size_t>(kSectorsSize));
    psx_sha256_ctx patched;
    psx_sha256_init(&patched);
    bool canceled = false;
    const auto sink = [&](uint64_t offset, const uint8_t* data, size_t size) {
        psx_sha256_update(&patched, data, size);
        uint64_t out = 0;
        for (const SectorRange& range : kChangedRanges) {
            for (uint32_t k = 0; k < range.count; ++k, out += 2048) {
                const uint64_t begin = uint64_t(range.first_lba + k) * 2352 + 24;
                const uint64_t lo = std::max(begin, offset);
                const uint64_t hi = std::min(begin + 2048, offset + size);
                if (lo < hi)
                    std::copy(data + (lo - offset), data + (hi - offset),
                              sectors.data() + out + (lo - begin));
            }
        }
        canceled = !report(context,
                           0.05f + 0.9f * float(offset + size) / float(kTrackSize),
                           "Applying the English patch to your disc");
        return !canceled;
    };
    const auto source = [&](uint64_t offset, uint8_t* out, size_t size) {
        return track.read(offset, out, size);
    };
    std::string decode_error;
    if (!vcdiff_decode(patch.data(), patch.size(), kTrackSize, source, sink,
                       decode_error)) {
        reason = canceled ? "Preparation canceled."
                          : "the English patch could not be applied: " + decode_error;
        return false;
    }
    uint8_t digest[32];
    psx_sha256_final(&patched, digest);
    if (hex(digest) != kPatchedTrackSha256) {
        reason = "the English patch does not fit this disc. It needs the Redump "
                 "dump of Macross VF-X2 (Japan), SLPS-02237, unmodified.";
        return false;
    }
    if (sha256_hex(sectors) != kSectorsSha256) {
        reason = "the translated sectors failed verification";
        return false;
    }
    if (!report(context, 0.97f, "Saving the English localization") ||
        !write_file_atomic(destination, sectors, reason))
        return false;
    outputs[kResourceId] = destination;
    return true;
}

bool probe(const ModPrepareContext& context,
           std::map<std::string, fs::path>& outputs, std::string& reason) {
    const fs::path destination = sectors_path(context);
    if (context.feature_id == kFeatureId && valid_sectors(destination)) {
        outputs[kResourceId] = destination;
        return true;
    }
    reason = "the English localization has not been prepared yet";
    return false;
}

const bool kRegistered =
    PSXRecompV4::mod_register_media_preparer(kPreparerId, prepare, probe);

/* Same root the runtime gives preparers (mod_runtime.cpp media_cache_root). */
fs::path media_cache_root() {
    fs::path root;
#if defined(_WIN32)
    if (const wchar_t* local = _wgetenv(L"LOCALAPPDATA")) root = local;
#else
    if (const char* cache = std::getenv("XDG_CACHE_HOME")) root = cache;
    else if (const char* home = std::getenv("HOME")) root = fs::path(home) / ".cache";
#endif
    if (root.empty()) root = fs::temp_directory_path();
    return root / "psxrecomp/imports";
}

fs::path exe_dir(const char* argv0) {
#if defined(_WIN32)
    std::wstring buffer(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
    if (n && n < buffer.size()) return fs::path(buffer.substr(0, n)).parent_path();
#endif
    std::error_code ec;
    return fs::absolute(fs::u8path(argv0 ? argv0 : ""), ec).parent_path();
}

#if defined(_WIN32)
fs::path wide_arg(int index, const char* fallback) {
    int count = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
    fs::path out;
    if (wide && index < count) out = wide[index];
    if (wide) LocalFree(wide);
    return out.empty() ? fs::u8path(fallback) : out;
}
#else
fs::path wide_arg(int, const char* fallback) { return fallback; }
#endif

/* RecompLauncher reads "<fraction> <text>" lines while the step runs. */
void say(float fraction, const std::string& text) {
    std::printf("%.3f %s\n", double(fraction), text.c_str());
    std::fflush(stdout);
}

[[noreturn]] void finish(int code) {
    std::fflush(stdout);
    std::exit(code);
}

}  // namespace
}  // namespace macross_english

extern "C" void macross_english_setup_main(int argc, char** argv) {
    using namespace macross_english;
    (void)kRegistered;
    int flag = -1;
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--prepare-english") == 0) flag = i;
    if (flag < 0) return;
    if (flag + 1 >= argc) {
        std::fprintf(stderr, "usage: %s --prepare-english <disc.cue|disc.chd>\n",
                     argv[0]);
        finish(2);
    }
    const fs::path disc = wide_arg(flag + 1, argv[flag + 1]);

    /* Never block the install: on any failure English simply stays off and
     * the game offers it again in Mods. */
    PSXRecompV4::ModPackageManager mods(exe_dir(argv[0]) / "mods");
    std::string error;
    if (!mods.scan(&error) || !mods.load_state(&error)) {
        say(1.0f, "English localization skipped: " + error);
        finish(0);
    }
    const auto& selections = mods.selections();
    const auto package = selections.find(kPackageId);
    if (package != selections.end()) {
        const auto feature = package->second.features.find(kFeatureId);
        if (feature != package->second.features.end() &&
            feature->second.has_enabled && !feature->second.enabled) {
            say(1.0f, "English localization is turned off in Mods; skipped");
            finish(0);
        }
    }
    if (!mods.set_feature_enabled(kPackageId, kFeatureId, true, &error)) {
        say(1.0f, "English localization skipped: " + error);
        finish(0);
    }
    float last = 0.0f;
    const PSXRecompV4::ModPrepareProgress progress =
        [&](float fraction, const std::string& text) {
            if (fraction >= 0.0f) last = fraction;
            say(last, text);
            return true;
        };
    if (!mods.prepare_resources(kGameId, disc, media_cache_root(), &error,
                                false, progress)) {
        say(1.0f, "English localization was not prepared (" + error +
                      "). The game stays in Japanese; turn English on in Mods "
                      "to try again.");
        finish(0);
    }
    if (!mods.save_state(&error)) {
        say(1.0f, "English localization is prepared but could not be turned on: " +
                      error);
        finish(0);
    }
    say(1.0f, "English localization is ready");
    finish(0);
}
