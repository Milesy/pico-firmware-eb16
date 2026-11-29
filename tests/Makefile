# Laptop tests of the hardware-free firmware code.
CC ?= cc
CFLAGS = -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
BUILD = ../build/tests
SRC = ../firmware/src
TESTS = $(patsubst %.c,$(BUILD)/%,$(wildcard test_*.c))

test: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

$(BUILD)/%: %.c test.h $(wildcard $(SRC)/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD):
	mkdir -p $(BUILD)

# Checks that the pulse decoder tests notice each broken rule.
mutate:
	python3 -I mutate.py

clean:
	rm -rf $(BUILD)

.PHONY: test mutate clean
