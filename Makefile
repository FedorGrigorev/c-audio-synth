CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -Iinclude
LDFLAGS = -lm

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

TARGET = wavtool
SRC = $(wildcard src/*.c)

.PHONY: all build clean install uninstall compiledb

all: build

build: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET) $(LDFLAGS)

clean:
	rm -f $(TARGET)

install: $(TARGET)
	install -d $(BINDIR)
	install -m 755 $(TARGET) $(BINDIR)

uninstall:
	rm -f $(BINDIR)/$(TARGET)

compiledb: compile_commands.json

compile_commands.json: $(SRC) $(wildcard include/*.h) Makefile
	@echo "[" > $@
	@n=0; total=$(words $(SRC)); \
	for f in $(SRC); do \
		n=$$((n+1)); \
		printf '  {"directory": "%s", "file": "%s", "command": "%s %s -c %s"}' \
			"$(CURDIR)" "$(CURDIR)/$$f" "$(CC)" "$(CFLAGS)" "$$f" >> $@; \
		if [ $$n -lt $$total ]; then echo "," >> $@; else echo "" >> $@; fi; \
	done
	@echo "]" >> $@