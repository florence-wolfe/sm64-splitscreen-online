/* Per-tick hash of the game state, printed over IS-Viewer as
 *   sum <tick> rng=<seed> mario=<hash> obj=<hash> n=<active objects>
 * so two runs (or two builds) given the same input can be compared with tools/compare_sums.py. */
#pragma once

/* Call once per game-loop pass; prints when a logic tick has run since the previous call. */
void checksum_report(void);
