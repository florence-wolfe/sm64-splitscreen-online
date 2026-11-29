/* Keeps drawing from changing game state (see render_state.c). Call around render_game. */
#pragma once

void render_state_save(void);
void render_state_restore(void);
