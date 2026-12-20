CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wno-unused-parameter
LDLIBS  += -lm
SRC      = $(wildcard src/*.c)

ember: $(SRC) src/ember.h
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

asan:
	$(MAKE) -B ember CFLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"

test: ember
	python3 tests/run.py ./ember
	EMBER_GC_STRESS=1 python3 tests/run.py ./ember

clean:
	rm -f ember

.PHONY: asan test clean
