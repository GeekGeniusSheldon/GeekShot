# The game's compute programs' checks (tests/README.md): their compiles' gate and pin, the preparation's warm, the
# dispatch's pipeline and clock, local memory.
ls_test(compute_gate OPTIMIZE SOURCES compute_gate.cpp DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(compute_pin SOURCES compute_pin.cpp WARN)
ls_test(compute_warm_apart SOURCES compute_warm_apart.cpp CUTS warm_computes_apart WARN)
ls_test(compute_source OPTIMIZE SOURCES compute_source.cpp)
