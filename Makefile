CC      = gcc
CFLAGS  = -Wall -Wextra -std=c11 -Iinclude
LDFLAGS = -lm

PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin

TARGET   = wavtool
SRCS     = $(wildcard src/*.c)
LIB_SRCS = $(filter-out src/main.c src/cli.c src/tui.c, $(SRCS))

TEST_TARGET = test_all
TEST_SRC    = tests/test_all.c

.PHONY: all build test valgrind install uninstall clean

all: build

build: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET) $(LDFLAGS)

$(TEST_TARGET): $(TEST_SRC) $(LIB_SRCS)
	$(CC) $(CFLAGS) $(TEST_SRC) $(LIB_SRCS) -o $(TEST_TARGET) $(LDFLAGS)

test: $(TEST_TARGET)
	./$(TEST_TARGET)

valgrind: $(TEST_TARGET)
	valgrind --leak-check=full --error-exitcode=1 ./$(TEST_TARGET)

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 755 $(TARGET) "$(DESTDIR)$(BINDIR)/$(TARGET)"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/$(TARGET)"

clean:
	rm -f $(TARGET) $(TEST_TARGET)
