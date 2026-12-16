# The ray tracing's checks (tests/README.md): the traced reflections' lookup linked into the game's lit modules
# (rt_refl_spirv.h), compiled with glslang and checked with spirv-val.
ls_test(rt_refl_lamps SOURCES rt_refl_lamps.cpp NEEDS glslang spirv_val)
ls_test(rt_refl_lookup_main SOURCES rt_refl_lookup_main.cpp NEEDS glslang spirv_val)
ls_test(rt_refl_quad_live SOURCES rt_refl_quad_live.cpp NEEDS glslang spirv_val FLAGS -Wall -Wextra
        MUTANTS "no ballot extension" "no live gate (h)" "no live gate (d)" "a wrong lane" "the linker without the ballot"
                "the linker without shared built-ins" "no device check")
# (batch 21: kept bottom levels, the RGBA16F scene, the review fixes and the rupees' sheen held by their text)
ls_test(rt_kept SOURCES rt_kept.cpp CUTS rt_statics_orphaned WARN)
ls_test(rt_scene_format SOURCES rt_scene_format.cpp WARN)
ls_test(rt_budget SOURCES rt_budget.cpp WARN)
ls_test(rt_di SOURCES rt_di.cpp WARN)
ls_test(rt_emitters SOURCES rt_emitters.cpp WARN)
ls_test(rt_lights SOURCES rt_lights.cpp WARN)
ls_test(rt_lamp_match SOURCES rt_lamp_match.cpp WARN)
ls_test(rt_hit SOURCES rt_hit.cpp FLAGS -O1 WARN)
ls_test(rt_light_grid SOURCES rt_light_grid.cpp FLAGS -O2 WARN)
ls_test(rt_light_grid_timing SOURCES rt_light_grid.cpp DEFINES RT_GRID_TIMING FLAGS -O2 WARN LABELS alone)
ls_test(rt_panes SOURCES rt_panes.cpp FLAGS -O1 WARN)
ls_test(rt_scene_rules SOURCES rt_scene_rules.cpp CUTS rt_channels rt_mesh_slots rt_omm_helpers WARN)
ls_test(rt_checkpoints SOURCES rt_checkpoints.cpp CUTS rcp_ring rcp_kind rcp_mark rcp_report FLAGS -O1 -Wno-unused-function)
ls_test(rt_wiring OPTIMIZE SOURCES rt_wiring.cpp TIMEOUT 120)
ls_test(rt_view_probe SOURCES rt_view_probe.cpp CUTS view_floor view_struct view_targets view_mask_state view_inverse view_note
        FLAGS -Wno-unused-function -Wno-unused-parameter WARN)
# (left-2: where the render thread may run on Windows, RX_VK_RT_HOME: as on Windows, without the guard's clock, elsewhere)
ls_test(rt_pin SOURCES rt_pin.cpp CUTS rt_pin_h rt_pin_guard rt_pin_bh rt_pin_queue DEFINES RT_FIXTURE_WIN32 RT_HOME_CLOCK
        INCLUDES "${REPO}/gpu/vk/compat" "${REPO}/gpu/vk" TIMEOUT 300)
ls_test(rt_pin_noclock SOURCES rt_pin.cpp CUTS rt_pin_h_plain rt_pin_guard_plain rt_pin_bh_plain rt_pin_queue_plain
        DEFINES RT_PIN_PLAIN RT_FIXTURE_WIN32 RT_FIXTURE_NO_CLOCK INCLUDES "${REPO}/gpu/vk/compat" "${REPO}/gpu/vk" TIMEOUT 300)
ls_test(rt_pin_other SOURCES rt_pin.cpp CUTS rt_pin_h_plain rt_pin_guard_plain rt_pin_bh_plain rt_pin_queue_plain
        DEFINES RT_PIN_PLAIN INCLUDES "${REPO}/gpu/vk/compat" "${REPO}/gpu/vk" TIMEOUT 300)
ls_test(rt_pin_wait SOURCES rt_pin_wait.cpp CUTS fps_rt_wait_decl fps_rt_wait)
ls_test(rt_fetch_rule SOURCES rt_fetch_rule.cpp NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" FLAGS -O1 WARN)
