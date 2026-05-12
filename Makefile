PREFIX  ?= /usr/local
CC      ?= cc

CFLAGS  ?= -O2 -g
CFLAGS  += -std=c11 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE
LDFLAGS ?=

VTERM_CFLAGS := $(shell pkg-config --cflags vterm 2>/dev/null)
VTERM_LIBS   := $(shell pkg-config --libs   vterm 2>/dev/null)

ifeq ($(VTERM_LIBS),)
$(error libvterm not found via pkg-config. Install it (Arch: pacman -S libvterm; Debian/Ubuntu: apt install libvterm-dev))
endif

CFLAGS  += $(VTERM_CFLAGS) -I.
LDLIBS  := $(VTERM_LIBS) -lutil

SRC := main.c util.c pty.c vt.c layout.c draw.c input.c status.c
OBJ := $(SRC:.c=.o)

BIN := dbterm

all: $(BIN)

$(BIN): config.h $(OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

config.h:
	cp config.def.h config.h

%.o: %.c dbterm.h config.h
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJ) $(BIN)

distclean: clean
	rm -f config.h

install: $(BIN)
	install -Dm755 $(BIN) $(DESTDIR)$(PREFIX)/bin/$(BIN)

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(BIN)

.PHONY: all clean distclean install uninstall
