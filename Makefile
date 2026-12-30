# SPDX-License-Identifier: Apache-2.0
CC           ?= gcc
PYTHON       ?= $(shell python3 -c "import numpy, PIL" >/dev/null 2>&1 && echo python3 || echo /usr/bin/python3)
FIT3_TOOLKIT ?= /tmp/fit3-toolkit

APP_NAME     := Barometro
SRC          := baro_probe.c
ICON         := icon.png
OUT_F3X      := barometro.f3x
TEST_BIN     := build/test_baro_math

HOST_CFLAGS  := -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined

.PHONY: all test f3x check clean

all: test f3x check

test: $(SRC) tests/test_baro_math.c tests/baro_host_stub.h
	@mkdir -p build
	$(CC) $(HOST_CFLAGS) -I./tests tests/test_baro_math.c -lm -o $(TEST_BIN)
	./$(TEST_BIN)

f3x: $(SRC) $(ICON)
	$(PYTHON) -I $(FIT3_TOOLKIT)/src/f3x/build_f3x.py $(SRC) $(OUT_F3X) --name "$(APP_NAME)" --icon $(ICON)

check: $(OUT_F3X)
	$(PYTHON) -I $(FIT3_TOOLKIT)/src/f3x/build_f3x.py --check $(OUT_F3X)

clean:
	rm -rf build $(OUT_F3X)
