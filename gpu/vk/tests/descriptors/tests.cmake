# The descriptors' checks (tests/README.md): the counts kept with a program, a uniform's range, the indexed arrays' census.
ls_test(descriptors_desc_counts SOURCES desc_counts.cpp NEEDS vulkan_headers WARN)
ls_test(descriptors_cbuf_table_extent SOURCES cbuf_table_extent.cpp CUTS sim_turf_storage uniform_used uniform_rounded FLAGS -O2)
ls_test(descriptors_array_census SOURCES descriptor_array_census.cpp WARN)
ls_test(handle_tables SOURCES handle_tables.cpp NO_DOCTEST CUTS handle_op handle_shader_info handle_texture_pass handle_stage
        FLAGS -Wno-unused-function WARN)
# (batch 17-18: the pushed descriptors' words, RX_VK_PUSH_WORDS_BULK)
ls_test(push_words OPTIMIZE SOURCES push_words.cpp CUTS push_words_key push_words_key_broken push_words_pushed push_words_draw NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers -Wno-unused-function WARN)
# (batch 23-24: the texture/image handle readers over synthetic banks)
ls_test(handle_banks SOURCES handle_banks.cpp CUTS hb_readers hb_handle_of hb_descriptor_handles
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" WARN)
# (left-2: the samplers' caches with authored failures, their policies and a low sampler limit, a process per case)
ls_test(sampler_admission SOURCES sampler_admission.cpp NO_DOCTEST CUTS sampler_book sampler_params sampler_pushed sampler_bind
        NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" WARN FLAGS -Wno-missing-field-initializers TIMEOUT 300)
ls_test(tex_desc_memo SOURCES tex_desc_memo.cpp CUTS tdm_bank hb_handle_of tdm_memo INCLUDES "${CMAKE_CURRENT_LIST_DIR}/tdm_stubs"
        FLAGS -O2 -Wno-missing-field-initializers WARN)
ls_test(descriptors_bank_range SOURCES bank_range.cpp CUTS bank_cache bank_cache_range bank_texture_fill WARN)
# (a storage buffer's binding from the banks: a simulated-turf descriptor at its original offset)
ls_test(descriptors_storage_binding SOURCES storage_binding.cpp CUTS sim_turf_storage storage_binding resolver_skips WARN)
