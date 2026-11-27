CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
PKGS     = gtk4 pangocairo gio-2.0 libsoup-3.0
SRC      = security.c donnees.c rendu.c txt.c util.c json.c

all: security

security: $(SRC) security.h json.h
	$(CC) $(CFLAGS) -o $@ $(SRC) $$(pkg-config --cflags --libs $(PKGS)) -lm -lpthread

install: security
	./build.sh

clean:
	rm -f security *.o

.PHONY: all install clean
