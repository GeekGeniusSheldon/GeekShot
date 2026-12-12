# The sparse mirrors' and sparse textures' checks (tests/README.md): their blocks, spare buffers, binds and the queue's timeline.
ls_test(sparse_spare SOURCES sparse_spare.cpp WARN)
ls_test(sparse_mirror SOURCES sparse_mirror.cpp CUTS sparse_release INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(sparse_bind_ranges SOURCES sparse_bind_ranges.cpp CUTS sparse_bind_infos NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers WARN)
ls_test(sparse_bind_failure SOURCES sparse_bind_failure.cpp CUTS sparse_free_decl sparse_tex_binds NEEDS vulkan_headers
        FLAGS -O1 -Wno-missing-field-initializers -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable WARN)
ls_test(sparse_blocks_pool SOURCES sparse_blocks_pool.cpp NO_DOCTEST CUTS sparse_blocks_pool INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(sparse_bc_usage SOURCES sparse_bc_usage.cpp CUTS sparse_bc_create sparse_bc_view_gate FLAGS -Wno-unused-variable)
ls_test(sparse_staging_failure SOURCES sparse_staging_failure.cpp)
