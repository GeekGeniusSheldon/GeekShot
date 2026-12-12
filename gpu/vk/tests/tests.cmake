# The renderer's checks (tests/README.md): ls_test(<name> SOURCES ...), one executable each.
ls_test(caps_name SOURCES caps_name.cpp NO_DOCTEST WARN)
ls_test(present_rect SOURCES present_rect.cpp NO_DOCTEST WARN)
ls_test(rt_emit_spirv SOURCES rt_emit_spirv.cpp NO_DOCTEST WARN INCLUDES "${REPO}/gpu/vk")
ls_test(rt_gi_spirv SOURCES rt_gi_spirv.cpp NO_DOCTEST WARN INCLUDES "${REPO}/gpu/vk")
ls_test(rt_refl_spirv SOURCES rt_refl_spirv.cpp NO_DOCTEST INCLUDES "${REPO}/gpu/vk" "${REPO}/gen")
