# Graphics guide image: recaptured at e4801d6a (#1585, #152, #2772)

Recapture `settings-graphics.png` at main `e4801d6a` (after #2772, Simulated turf). The last review was at `01d6878b`
(#2793). Since then #1585 (a 45 FPS game frame rate cap), #152 (the shared Keyboard Auto/On/Off policy) and #2772
changed 13 recorded UI-source inputs and removed one.

#2772 made the maintained UI-only helper stop linking on main. The Simulated turf module now asks the renderer
whether the GPU has push descriptors for its pools (`sim_turf_pools_available`, `vk_shader.cpp`), and the Simulated turf
page asks how much of the workgroup limit the turf uses (`turf_stats`, `vk_draw.cpp`). `scripts/screenshots/menu.cpp`
now provides both, as a device without push descriptors (push descriptors are an optional extension, `vk_main.cpp`),
like the fixture's other hardware capabilities. That hides the Graphics tab's Simulated turf row.

Graphics, Audio and Controls were rendered with the helper from `01d6878b` (that revision's own helper) and from
`e4801d6a` (this helper), on Ubuntu 24.04 under WSL 2 with clang 18.1.3, SDL 2.30.0 and libpng 1.6.43:

| View | `01d6878b` against `e4801d6a` |
|---|---|
| Graphics | The version text's box, and the scroll bar's thumb (x 39-42, y 283-289, 26 pixels). The thumb is longer because the hidden Simulated turf row shortens the list. |
| Audio | The version text's box alone. |
| Controls | #152's Keyboard row (On) under Controller in background, and the rows below it move down. |

The published image differs from the `01d6878b` render in the version text's box alone. The pictured rows, labels and
values (Game frame rate cap still 60 (the console's)), the Quality preset help, the tab strip and the footer are
unchanged. So the image's only visible change is the scroll thumb. The new PNG is copied unchanged from the
`e4801d6a` helper output, and the manifest records that capture's 147 compiler-discovered inputs (now with
`gpu/vk/sim_turf_population.h`, without `gpu/vk/menu/sim_turf_settings.h`).

| Source | Change | On the pictured page |
|---|---|---|
| `gpu/vk/menu/framegen.cpp`, `gpu/vk/menu_i18n.h` | #1585: the cap's 45 choice, its help and its translations; Game speed's help | The default stays 60 (the console's); the help shown is Quality preset's |
| `gpu/vk/menu/gameplay.cpp` | #1585: Game speed's help | Gameplay tab |
| `gpu/vk/vk_menu.cpp`, `gpu/vk/vk_menu.h` | #1585: the cap's cycling order; #152: the keyboard policy for the menu's keys; #2772: the Simulated turf page's workgroup usage | None |
| `gpu/vk/menu/controller.cpp` | #152: the Controls tab's Keyboard row | Controls tab |
| `gpu/vk/menu/sim_turf.cpp`, `gpu/vk/menu/sim_turf.h`, removed `gpu/vk/menu/sim_turf_settings.h` | #2772: the Simulated turf row and page, shown only with push descriptors | The row is below the pictured rows; only the scroll thumb shows it is gone |
| `gpu/vk/vk_api.h`, `gpu/vk/vk_draw.h`, `gpu/vk/vk_internal.h`, `game/game.h`, `gpu/vk/fps_stats.h` | API version, the keyboard callback, turf statistics and Link's position; the 45 FPS rate | None |

No game run, live GPU check or official-binary capture is claimed.

## Retained at 6f5f99fc

Rebased onto main `6f5f99fc` (#2794, #2796, #2797, #2799). #2794 changed six recorded inputs (`gpu/vk/menu/language.cpp`,
`gpu/vk/menu_i18n.h`, `gpu/vk/vk_menu.cpp`, `gpu/vk/vk_menu.h`, `gpu/vk/vk_menu_i18n.cpp`, `gpu/vk/vk_menu_i18n.h`): the
Gameplay tab's Game language row, now kept with the settings, and the Menu language row's Auto hint and its
translations. Graphics, Audio and Controls rendered with the same helper from `e4801d6a` and from `6f5f99fc` differ only in
the version text's box (x 1095-1260, y 20-30), and the dependency set is the same 147 files. The image recaptured at
`e4801d6a` is retained; `reviewed_source` names `6f5f99fc`.
