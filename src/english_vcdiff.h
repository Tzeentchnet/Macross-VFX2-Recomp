/* VCDIFF (RFC 3284) decoder for xdelta3 patches.
 *
 * Supports what xdelta3 writes: the default code table, VCD_SOURCE windows,
 * xdelta3's per-window Adler-32 extension, an application header, and LZMA
 * secondary compression (secondary id 2, one XZ stream per section type). Windows
 * that copy from earlier output (VCD_TARGET) and custom code tables are
 * rejected rather than guessed at. */
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace macross_english {

/* Reads `size` bytes of the source file at `offset` into `out`. */
using VcdiffSourceReader =
    std::function<bool(uint64_t offset, uint8_t* out, size_t size)>;
/* Receives each decoded target window in order; `offset` is its position in
 * the output. Return false to stop decoding. */
using VcdiffTargetSink =
    std::function<bool(uint64_t offset, const uint8_t* data, size_t size)>;
/* Called once per window with (windows done, bytes of patch consumed,
 * patch size). Return false to cancel. */
using VcdiffProgress = std::function<bool(size_t, size_t, size_t)>;

bool vcdiff_decode(const uint8_t* patch, size_t patch_size,
                   uint64_t source_size, const VcdiffSourceReader& source,
                   const VcdiffTargetSink& sink, std::string& error,
                   const VcdiffProgress& progress = {});

}  // namespace macross_english
