CC ?= cc
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra
GTK_CFLAGS := $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS := $(shell pkg-config --libs gtk+-3.0)

CORE := src/json.c src/table.c src/physics.c src/shot.c
HEADERS := $(wildcard src/*.h)

all: build/pinball-lab

build/pinball-lab: src/main.c $(CORE) $(HEADERS)
	@mkdir -p build
	$(CC) $(CFLAGS) $(GTK_CFLAGS) src/main.c $(CORE) -o $@ $(GTK_LIBS) -lm

build/test_core: tests/test_core.c $(CORE) $(HEADERS)
	@mkdir -p build
	$(CC) $(CFLAGS) -Isrc tests/test_core.c $(CORE) -o $@ -lm

run: build/pinball-lab
	./build/pinball-lab

# Table loading, placement rules and physics; needs no display.
test: build/test_core
	./build/test_core fixtures/table.json

# Drives the real window with the mouse and keyboard on a private Xvfb display.
gui-test: build/pinball-lab
	python3 tests/gui_test.py

check: test gui-test

clean:
	rm -rf build

.PHONY: all run test gui-test check clean
