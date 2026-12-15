# The headset's checks (tests/README.md): its rules and its thread's lifetime (vk_headset.cpp).
ls_test(headset_rules SOURCES headset_rules.cpp CUTS headset_rules FLAGS -Wall -Wextra)
ls_test(headset_close_gpu SOURCES headset_close_gpu.cpp CUTS headset_close_gpu FLAGS -Wall -Wextra -Wno-unused-parameter
        -Wno-missing-field-initializers)
ls_test(headset_start_close SOURCES headset_start_close.cpp NO_DOCTEST CUTS headset_life headset_start_close NEEDS unix
        FLAGS -Wall -Wextra -Wno-unused-parameter)
ls_test(headset_controls SOURCES headset_controls.cpp CUTS headset_controls FLAGS -Wall -Wextra)
ls_test(headset_queue SOURCES headset_queue.cpp CUTS headset_queue_mutex headset_queue_hold headset_held FLAGS -Wall -Wextra
        -Wno-unused-parameter)
