# Host build of the Claude CLI, for tests on a PC (test/run-tests.sh). The DSi build is packages/claude/build-modern.
CC ?= gcc
CFLAGS ?= -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-format-truncation
B = ../dsget/bearssl
BSRC = $(shell find $(B)/src -name '*.c')
OBJ = obj
all: claude
$(OBJ)/bearssl.a: $(BSRC)
	mkdir -p $(OBJ)/b
	cd $(OBJ)/b && for c in $(abspath $(BSRC)); do $(CC) -O2 -I$(abspath $(B))/inc -I$(abspath $(B))/src -c $$c || exit 1; done
	ar rcs $@ $(OBJ)/b/*.o
claude: claude.c json.c sandbox.c tools.c claude.h json.h ../dsget/https.c ../dsget/https.h $(OBJ)/bearssl.a
	$(CC) $(CFLAGS) -std=gnu99 -I../dsget -I$(B)/inc -o $@ claude.c json.c sandbox.c tools.c ../dsget/https.c $(OBJ)/bearssl.a
clean:
	rm -rf $(OBJ) claude
.PHONY: all clean
