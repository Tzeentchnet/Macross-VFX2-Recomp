# XZ Embedded (vendored)

Upstream: https://github.com/tukaani-project/xz-embedded
Commit: 52f2742ffcc8e19ad8fed94c03b8b16337b28bd0
License: 0BSD (see COPYING)

Only the single-call/multi-call XZ stream decoder with LZMA2 and CRC32 is
kept (no BCJ filters, CRC64 or SHA-256 checks). It decodes the LZMA secondary
compression inside xdelta3 VCDIFF patches; see `src/english_localization.cpp`.
Files are unmodified copies of `linux/include/linux/xz.h`,
`userspace/xz_config.h` and `linux/lib/xz/` sources.
