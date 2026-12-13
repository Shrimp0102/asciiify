CC      ?= gcc
CFLAGS  ?= -O2 -std=c11 -Wall -Wextra -Werror
LDFLAGS ?=
PREFIX  ?= /usr/local

asciiify: asciiify.c stb_image.h
	$(CC) $(CFLAGS) -o $@ asciiify.c $(LDFLAGS) -lm

test: asciiify
	sh test/run.sh

install: asciiify
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 asciiify $(DESTDIR)$(PREFIX)/bin/asciiify

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/asciiify

clean:
	rm -f asciiify

.PHONY: test install uninstall clean