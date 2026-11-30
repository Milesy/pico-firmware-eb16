# Laptop tests: the hardware-free firmware code and the laptop tools. Neither
# hardware nor pyserial is needed. pico_session.py, which does need a Pico, is
# run by hand.
CC ?= cc
CFLAGS = -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
BUILD = ../build/tests
SRC = ../firmware/src
TESTS = $(patsubst %.c,$(BUILD)/%,$(wildcard test_*.c))

test: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done
	@for t in test_*.py; do python3 -B $$t || exit 1; done

$(BUILD)/%: %.c $(wildcard *.h) $(wildcard $(SRC)/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD):
	mkdir -p $(BUILD)

# Checks that the pulse decoder tests notice each broken rule.
mutate:
	python3 -I mutate.py

clean:
	rm -rf $(BUILD)

.PHONY: test mutate clean
