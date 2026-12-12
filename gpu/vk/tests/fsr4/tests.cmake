# AMD FSR 4's shader rewrites (tests/README.md).
ls_test(fsr4_tune SOURCES fsr4_tune.cpp NEEDS spirv_val TIMEOUT 300)
ls_test(fsr4_bind_dispatch SOURCES fsr4_bind_dispatch.cpp CUTS fsr4_bd_worker fsr4_bd_big fsr4_bd_set_layout_info fsr4_bd_layout_info
        fsr4_bd_layout_copy fsr4_bd_module fsr4_bd_plain fsr4_bd_tailpipe fsr4_bd_bound fsr4_bd_jobs fsr4_bd_jobs_fn fsr4_bd_consts
        fsr4_bd_begin_context fsr4_bd_hooks fsr4_bd_make_context INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers WARN)
ls_test(fsr4_models SOURCES fsr4_models.cpp ${REPO}/gpu/vk/fsr4_models.cpp DEFINES FSR4_MODELS_TEST INCLUDES "${REPO}/gpu/vk" FLAGS -O2)
ls_test(fsr4_own_cache SOURCES fsr4_own_cache.cpp WARN)
ls_test(fsr4_prepare_model SOURCES fsr4_prepare_model.cpp CUTS fsr4_make_context_sig fsr4_prepare_shaders FLAGS -Wno-unused-function WARN)
