# The host's NFC (tests/README.md; host/nn_nfp.c): GetModelInfo's fields, the folder's first 256 tags by name, Tap tag
# while the game reads a tag.
ls_test(nfc_model_info SOURCES model_info.c NO_DOCTEST CUTS nfc_model_info FLAGS -std=c11 WARN)
ls_test(nfc_list_cap SOURCES list_cap.c NO_DOCTEST CUTS nfc_add_file FLAGS -std=gnu11 -Wno-unused-function WARN)
ls_test(nfc_tap_while_read SOURCES tap_while_read.c NO_DOCTEST CUTS nfc_tap nfc_detection FLAGS -std=c11 WARN)
