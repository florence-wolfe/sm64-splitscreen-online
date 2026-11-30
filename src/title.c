/* The intro's subtitle: the intro level loads its segment 7 from ROM (decompressing it) each time, with
 * Kaze's "Splitscreen Multiplayer" texture inside. When that texture is there (its fingerprint
 * matches), it is overwritten with ours, through the uncached address so the RDP sees it. A texture is
 * only drawn, never read by game logic, so this can't make the consoles differ. */
#ifdef NET
#include "title.h"

#define SEGMENT_INTRO 7
#define UNCACHED(address) (((u32)(address) & 0x1FFFFFFF) | 0xA0000000)

extern u32 gSegmentTable[32];

void title_subtitle(void) {
    u32 base = gSegmentTable[SEGMENT_INTRO];
    if (base == 0) {
        return;
    }
    volatile u32 *texture = (volatile u32 *)UNCACHED(base + subtitle_offset);
    volatile u32 *fingerprint = (volatile u32 *)UNCACHED(base + subtitle_offset + subtitle_fingerprint_at);
    for (u32 i = 0; i < 4; i++) {
        if (fingerprint[i] != subtitle_fingerprint[i]) {
            return;
        }
    }
    for (u32 i = 0; i < sizeof(subtitle_texture) / sizeof(subtitle_texture[0]); i++) {
        texture[i] = subtitle_texture[i];
    }
}
#endif
