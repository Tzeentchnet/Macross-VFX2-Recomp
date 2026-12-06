/* English localization, prepared on the player's PC.
 *
 * The release carries no translated data. The macross.localization.english
 * package names the preparer "macross.english", which this file registers:
 * it takes the official NXP1000 v1.0 xdelta (downloaded once, or placed by
 * hand), applies it to Track 1 of the player's own disc, keeps only the
 * translated sectors in the media cache, and hands them to the mod framework
 * as the package's hidden "sectors" resource. */
#ifndef MACROSS_ENGLISH_LOCALIZATION_H
#define MACROSS_ENGLISH_LOCALIZATION_H

#ifdef __cplusplus
extern "C" {
#endif

/* Setup command for RecompLauncher's prepare step:
 *   Macross_VF_X2_Recompiled.exe --prepare-english <disc.cue|disc.chd>
 * Prepares English, turns it on unless the player already chose, and exits.
 * Returns without doing anything when argv has no --prepare-english. */
void macross_english_setup_main(int argc, char** argv);

#ifdef __cplusplus
}
#endif

#endif
