# The mods' world layer in the renderer (tests/README.md; docs/modding/world.md).
ls_test(world_layer SOURCES world_list.cpp world_models.cpp world_layer.cpp WARN)
ls_test(world_wiring SOURCES world_wiring.cpp "${REPO}/gpu/vk/fsr4_models.cpp" INCLUDES "${REPO}/gpu/vk" DEFINES FSR4_MODELS_TEST)
# (batch 27-28)
ls_test(world_depth SOURCES world_depth.cpp FLAGS -O0 WARN)
