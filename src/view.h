/* Single-view builds (VIEW=1 or VIEW=2, defining LOCAL_PLAYER as 0 or 1) draw only the local player's
 * camera, full screen, instead of Kaze's split screen. tools/patch_rom.py makes render_game always take
 * its full-screen path; view_before_render chooses whose camera that path draws. */
#pragma once

/* Call right before and right after render_game. Do nothing in split-screen builds. */
void view_before_render(void);
void view_after_render(void);
