# The host's network engine (tests/README.md; host/net_engine.c): the in-process engine's address rule.
ls_test(net_engine SOURCES net_engine.cpp "${REPO}/host/net_engine.c" DEFINES _GNU_SOURCE LIBS dl NEEDS linux)
ls_test(crypto_random SOURCES crypto_random.cpp CUTS net_guest_range net_crypto_random WARN)
