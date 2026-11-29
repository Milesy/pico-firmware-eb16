# Laptop tests of the hardware-free firmware code.
CC ?= cc
CFLAGS = -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
BUILD = ../build/tests
SRC = ../firmware/src
TESTS = $(patsubst %.c,$(BUILD)/%,$(wildcard test_*.c))

test: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

$(BUILD)/%: %.c test.h $(SRC)/ring.h $(SRC)/recognize.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -rf $(BUILD)

.PHONY: test clean
