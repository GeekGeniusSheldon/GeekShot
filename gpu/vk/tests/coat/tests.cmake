# (a mod's coat over what faces the sky, vk_coat.h)
ls_test(coat_spirv SOURCES coat_spirv.cpp NEEDS spirv_val WARN INCLUDES "${REPO}/gpu/vk")
ls_test(coat_view SOURCES coat_view.cpp WARN INCLUDES "${REPO}/gpu/vk")
ls_test(lit_choice SOURCES lit_choice.cpp CUTS lit_choice WARN INCLUDES "${REPO}/gpu/vk")
