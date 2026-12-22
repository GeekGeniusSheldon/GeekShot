# The mesh draws' checks (tests/README.md): RX_VK_MESH_CONV's slots and batches, the dynamic state, the log counters, the
# launch switch and the statistics pool.
ls_test(mesh_conv SOURCES mesh_conv.cpp CUTS mesh_pass_ops INCLUDES "${REPO}/gpu/render" FLAGS -O2 -Wno-missing-field-initializers
        WARN MUTANTS "slots at 16 bytes" "a draw that stores to memory does not drop the batch" "the scan steps over buffer clears"
        "a slot the ring came round onto used" "the draws after a scan's stop converted before the op is recorded"
        "each op answered as the op after it" "an op past the table answered Pass"
        "a report's type taken for its address" "a part's end's uniform updates not told to the batch"
        "what a buffer copy reads taken for what it writes")
ls_test(mesh_conv_real SOURCES mesh_conv_real.cpp CUTS mesh_conv_real mesh_conv_needed mesh_conv_at_draw FLAGS -Wno-missing-field-initializers WARN)
ls_test(mesh_dynamic_state SOURCES mesh_dynamic_state.cpp CUTS u8_restart mesh_dyn_macro mesh_dyn_state mesh_dyn_commands mesh_dyn_snapshot FLAGS -O2)
ls_test(mesh_log_counters SOURCES mesh_log_counters.cpp CUTS mesh_log_stages mesh_log_args
        FLAGS -Wno-unused-function -Wno-unused-parameter WARN)
ls_test(mesh_mode SOURCES mesh_mode.cpp INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(mesh_source SOURCES mesh_source.cpp)
# (batch 17-18: AMD Windows RDNA 2's mesh-only fallback, each side; RADV's optimizer)
ls_test(rdna2_mesh_only SOURCES rdna2_mesh_only.cpp CUTS mesh_uses_fallback mesh_rdna2_setup mesh_stamp DEFINES TEST_WINDOWS=1
        INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(rdna2_mesh_only_linux SOURCES rdna2_mesh_only.cpp CUTS mesh_uses_fallback mesh_rdna2_setup mesh_stamp DEFINES TEST_WINDOWS=0
        INCLUDES "${REPO}/gpu/vk" WARN)
# (batch 22: actor turf's private lists: made larger by the IR pass, kept at the game's size, within the group limits)
ls_test(sim_turf_pools SOURCES sim_turf_pools.cpp NO_DOCTEST CUTS sim_turf_pools LIBS ls_recompiler_ir
        INCLUDES "${REPO}/gpu/vk/compat" "${REPO}/gpu/compat" "${REPO}/gpu/vk/eden"
        DEFINES MKWVK_INCLUDES=2 _CRT_SECURE_NO_WARNINGS NEEDS spirv_headers)
ls_test(sim_turf_floor SOURCES sim_turf_floor.cpp CUTS turf_private_types turf_growth INCLUDES "${REPO}/gpu/vk")
ls_test(sim_turf_group_limit SOURCES sim_turf_group_limit.cpp CUTS turf_group_limit turf_mesh_query INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wall -Wextra)
ls_test(task_mesh_fallback_devices SOURCES task_mesh_fallback_devices.cpp INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(turf_budget SOURCES turf_budget.cpp CUTS turf_constants turf_shader_fns turf_actor_struct turf_job turf_submit turf_writer INCLUDES "${REPO}/gpu/vk" FLAGS -O2)
# (actor turf keeps the one of a patch's two layouts the game's flag picks: Lake Hylia's flashing grass)
ls_test(turf_layouts SOURCES turf_layouts.cpp CUTS turf_record_loop turf_layout_read FLAGS -Wall -Wextra)
# (the Longshot grass round Link near the camera, round the camera away from him, both between: #4375)
ls_test(turf_centre SOURCES turf_centre.cpp CUTS turf_centre turf_centre_controls turf_centre_write turf_centre_rule FLAGS -Wall -Wextra)
# (and its grass round Link at any Distance, in front of a camera away from him: #4375)
ls_test(turf_reach SOURCES turf_reach.cpp CUTS turf_constants turf_push_struct turf_push_block turf_shader_fns turf_reach_limits turf_populate_patch turf_centre INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wall -Wextra)
# (batch 40: simulated turf's adaptive capacity)
ls_test(sim_turf_capacity SOURCES sim_turf_capacity.cpp)
# (a mesh stage's per-primitive outputs, named in its own area: the Phantom Ganon paintings' strokes, drawn black)
ls_test(mesh_primitive_header SOURCES mesh_primitive_header.cpp CUTS mesh_primitive_header_parse mesh_primitive_header_given
        FLAGS -Wall -Wextra)
