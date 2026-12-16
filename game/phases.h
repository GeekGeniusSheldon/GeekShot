/* Frame phases: points in the game's frame where host code runs on one known thread.
   Today there is one: GAME_PHASE_ACQUIRE, on the game's main thread (sead::MainThread), at nvnWindowAcquireTexture
   (host/nn_vi.c hos_vi_native_acquire), once per game frame in every state (play, menus, pause, loading, movies).
   Whether the job workers have joined there is not yet proven; background threads (actor create/delete, loading,
   placement) run through it.

   What runs there is the game side's (game/crates/game-sites phase.rs: the hook tables' reclaim, the mod runtime's
   step), in its order. */
#ifndef LONGSHOT_GAME_PHASES_H
#define LONGSHOT_GAME_PHASES_H
#include <stdint.h>

typedef enum { GAME_PHASE_ACQUIRE = 0, GAME_PHASE_COUNT } GamePhase;

/* Called by the host at the phase's point, on the phase's thread; frame: the game frame counter at this phase. With
   nothing added, it costs one relaxed atomic load. */
void game_phase_run(GamePhase phase, uint64_t frame);

#endif
