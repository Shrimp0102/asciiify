CC      ?= gcc
CFLAGS  ?= -O2 -std=c11 -Wall -Wextra -Werror
LDFLAGS ?=
PREFIX  ?= /usr/local

asciiify: asciiify.c stb_image.h stb_image_write.h
	$(CC) $(CFLAGS) -o $@ asciiify.c $(LDFLAGS) -lm

test: asciiify
	sh test/run.sh

install: asciiify
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 asciiify $(DESTDIR)$(PREFIX)/bin/asciiify

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/asciiify

clean:
	rm -f asciiify asciiify_san gmon.out
	rm -rf test/gen test/out test/bench/raw scripts/__pycache__ test/__pycache__

.PHONY: test install uninstall clean