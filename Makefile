# LastBronxTweaks: build with the i686 MinGW-w64 toolchain (Arch/CachyOS: pacman -S mingw-w64-gcc)
CC      = i686-w64-mingw32-gcc
# the game calls in with a 4-byte aligned stack
CFLAGS  = -O2 -Wall -Wextra -mincoming-stack-boundary=2
LDFLAGS = -shared -s -static-libgcc
LIBS    = -lwinmm -lgdi32
# the optimized code as GCC sees it, overwritten by each build (ignored by git)
DUMP    = build/lastbronxtweaks.optimized

all: LastBronxTweaks.asi

.PHONY: all clean

# a failed check leaves no LastBronxTweaks.asi behind
.DELETE_ON_ERROR:

# The check: GCC must not have turned any path into __builtin_unreachable or __builtin_trap (it takes a call through
# a constant game address for undefined behaviour at times, and leaves the code out).
LastBronxTweaks.asi: src/lastbronxtweaks.c Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(LDFLAGS) -fdump-tree-optimized=$(DUMP) -o $@ src/lastbronxtweaks.c $(LIBS)
	@awk '/^;; Function / { f = $$3 } /__builtin_(unreachable|trap)/ { print "GCC left code out in " f ": " $$0; bad = 1 } \
	      END { if (!NR) { print "empty dump"; bad = 1 } exit bad }' $(DUMP)

clean:
	rm -f LastBronxTweaks.asi $(DUMP)
