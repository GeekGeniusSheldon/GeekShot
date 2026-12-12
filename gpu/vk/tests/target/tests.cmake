# The render targets' checks (tests/README.md): the dead transient targets, which ones the eviction lets go, the target
# pool (its bound, the take by size, size classes, the dynamic hold) and the images' way into it.
ls_test(target_overlap SOURCES target_overlap.cpp CUTS tex_drawn_over_shifted WARN)
ls_test(target_retention SOURCES target_retention.cpp CUTS tex_finalized_obsolete tex_evict_choice FLAGS -O1 -w)
ls_test(target_pool_rules SOURCES target_pool_rules.cpp WARN)
ls_test(target_pool_take SOURCES target_pool_take.cpp CUTS target_image_need target_pooled_struct target_dead_struct target_pool_fns
        NEEDS vulkan_headers FLAGS -O1 -DVK_NO_PROTOTYPES)
ls_test(target_image_reuse SOURCES target_image_reuse.cpp CUTS target_dead_struct target_destroy_later target_dead_loop
        FLAGS -O1 -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers WARN)
ls_test(depth_layouts SOURCES depth_layouts.cpp CUTS depth_create_init depth_transition depth_pending_struct depth_pass depth_xfer NEEDS vulkan_headers
        FLAGS -O1 -Wno-missing-field-initializers -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable
        -Wno-unused-but-set-variable WARN)
