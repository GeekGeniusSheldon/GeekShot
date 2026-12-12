# The game's channel to its builder (tests/README.md): host/builder_channel.c over real sockets or pipes.
ls_test(builder_channel SOURCES builder_channel.c "${REPO}/host/builder_channel.c" NO_DOCTEST INCLUDES "${REPO}/host" FLAGS -std=gnu11 WARN)
