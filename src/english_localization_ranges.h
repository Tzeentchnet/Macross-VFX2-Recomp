/* Generated from the NXP1000 v1.0 English patch footprint; keep in step with
 * mods/preloaded/packages/macross.localization.english/1.0.0/manifest.toml. */
#pragma once
#include <cstdint>

namespace macross_english {
struct SectorRange { uint32_t first_lba; uint32_t count; };
inline constexpr SectorRange kChangedRanges[] = {
    {625, 4},
    {631, 4},
    {636, 11},
    {649, 10},
    {660, 5},
    {666, 17},
    {803, 30},
    {942, 17},
    {960, 6},
    {1009, 8},
    {1019, 33},
    {1061, 8},
    {1071, 7},
    {1079, 6},
    {1112, 6},
    {1120, 7},
    {1129, 7},
    {1162, 6},
    {1170, 7},
    {1179, 6},
    {1253, 7},
    {1261, 7},
    {1270, 7},
    {1295, 7},
    {1304, 6},
    {1330, 6},
    {1339, 5},
    {1364, 6},
    {1390, 6},
    {1398, 6},
    {1430, 6},
    {1437, 1},
    {1439, 7},
    {1464, 7},
    {1473, 6},
    {20085, 15},
};
inline constexpr uint64_t kSectorsSize = 634880;
inline constexpr const char* kSectorsSha256 = "48295a223ddadb5895ad211f40f98c01542ecfd7165859323f5fd2ba347d564f";
}  // namespace macross_english
