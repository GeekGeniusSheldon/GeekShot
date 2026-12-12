# The renderer's colour corrections (tests/README.md).
ls_test(colour_vision SOURCES colour_vision.cpp)
ls_test(hdr_encode SOURCES hdr_encode.cpp "${REPO}/gpu/vk/fsr4_models.cpp" CUTS hdr_grade INCLUDES "${REPO}/gpu/vk" DEFINES FSR4_MODELS_TEST TIMEOUT 120)
