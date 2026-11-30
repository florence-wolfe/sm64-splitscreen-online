/* The intro's subtitle reads "Online Multiplayer" in NET=1 builds (src/title.c). */
#pragma once

#include "hack.h"

/* From tools/subtitle.py (build/.../subtitle.c): where the subtitle texture is in the intro's segment 7,
 * a fingerprint of Kaze's (4 words at subtitle_fingerprint_at in it), and ours. */
extern const u32 subtitle_offset;
extern const u32 subtitle_fingerprint_at;
extern const u32 subtitle_fingerprint[4];
extern const u32 subtitle_texture[1024];

/* Call each pass before drawing: puts our subtitle in place of Kaze's whenever the intro's segment 7 is
 * loaded with it. */
void title_subtitle(void);
