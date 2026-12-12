# HOS_CHAIN's recorder (tests/README.md): its buffer's size, its file, its stop.
ls_test(chain_records SOURCES chain_records.cpp chain_child.c CUTS chain_source NO_DOCTEST DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS -O1 -Wno-unused-function TIMEOUT 300)
