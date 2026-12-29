# GCC development builds for Linux. Use VERBOSE=1 for helper commands.
TARGET ?= LINUX
ifneq ($(TARGET),LINUX)
$(error Use TARGET=LINUX with GNU make)
endif

ifneq ($(VERBOSE),1)
Q = @
endif

CC = gcc
GCOV = gcov
UNITY = tests/unity/src
MEMORY = tests/unity/extras/memory/src
CPPFLAGS += -D_POSIX_C_SOURCE=200809L
INCLUDES = -Isrc -I$(UNITY) -I$(MEMORY) -DUNITY_EXCLUDE_FLOAT
CFLAGS ?= -std=c99 -g -Wall -Wextra

MODE ?= gcc
ifeq ($(MODE),coverage)
FLAGS = --coverage -fprofile-abs-path -O0
else ifeq ($(MODE),sanitize)
FLAGS = -fsanitize=address,undefined -fno-sanitize-recover=all \
        -fno-omit-frame-pointer -O1
else ifneq ($(MODE),gcc)
$(error Unknown build mode)
endif

OUT = build/$(MODE)
LIB_OBJECTS = $(addprefix $(OUT)/,path.o errors.o crc32.o compat.o \
                parser.o fs.o mktree.o verify.o)
TESTS = $(addprefix $(OUT)/,pathtest parstest errtest crctest fslinux \
          treetest timetest veritest)

.PHONY: all lib mktree functest test example unittest coverage sanitize clean
all: lib mktree
lib: $(OUT)/libmktree.a
mktree: $(OUT)/mktree

functest: mktree $(OUT)/functest
test: functest
	$(Q)$(OUT)/functest

$(OUT)/functest: tests/functest.c src/compat.h GNUmakefile | $(OUT)
	$(CC) $(CPPFLAGS) -Isrc -DOUT='"$(OUT)/"' $(CFLAGS) $(FLAGS) \
	    $(LDFLAGS) -o $@ $< $(LDLIBS)

example: $(OUT)/example
	$(Q)$(OUT)/example

$(OUT)/example: example/linux/example.c src/mktree.h $(OUT)/libmktree.a GNUmakefile
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(FLAGS) $(LDFLAGS) -o $@ $< \
	    $(OUT)/libmktree.a $(LDLIBS)

$(OUT)/libmktree.a: $(LIB_OBJECTS)
	$(AR) rcs $@ $^

$(OUT)/mktree: $(OUT)/main.o $(OUT)/libmktree.a
	$(CC) $(LDFLAGS) $(FLAGS) -o $@ $^ $(LDLIBS)

unittest: $(TESTS)
	$(Q)$(OUT)/pathtest
	$(Q)$(OUT)/parstest
	$(Q)$(OUT)/errtest
	$(Q)$(OUT)/crctest
	$(Q)$(OUT)/fslinux
	$(Q)cd $(OUT) && ./treetest
	$(Q)$(OUT)/timetest
	$(Q)cd $(OUT) && ./veritest

# Count each module once, using the test object when it includes the source.
coverage:
	$(Q)rm -f build/coverage/*.gcda build/coverage/*.gcov
	$(Q)$(MAKE) MODE=coverage unittest
# Exercise relative paths at the root and both sides of _MAX_PATH.
	$(Q)cd / && "$(CURDIR)/build/coverage/pathtest"
	$(Q)set -e; dir=$$(mktemp -d /tmp/mktree.XXXXXXXX); \
	    trap 'rm -rf "$$dir"' EXIT; \
	    for len in 255 256; do \
	        sub=$$(printf '%0*d' "$$((len - $${#dir} - 1))" 0); \
	        mkdir "$$dir/$$sub"; \
	        (cd "$$dir/$$sub" && "$(CURDIR)/build/coverage/pathtest"); \
	        rmdir "$$dir/$$sub"; \
	    done
	$(Q)cd build/coverage && $(GCOV) -b -c -r -s "$(CURDIR)/src" \
	    path.gcno parstest.gcno errtest.gcno crc32.gcno fslinux.gcno \
	    treetest.gcno timetest.gcno veritest.gcno

sanitize:
	$(Q)$(MAKE) MODE=sanitize unittest

$(OUT)/pathtest: $(OUT)/pathtest.o $(OUT)/path.o
$(OUT)/parstest: $(OUT)/parstest.o $(OUT)/unity_memory.o \
                 $(OUT)/errors.o $(OUT)/path.o
$(OUT)/errtest: $(OUT)/errtest.o $(OUT)/unity_memory.o
$(OUT)/crctest: $(OUT)/crctest.o $(OUT)/crc32.o
$(OUT)/fslinux: $(OUT)/fslinux.o $(OUT)/errors.o

$(OUT)/timetest: $(OUT)/timetest.o
$(OUT)/veritest: $(OUT)/veritest.o $(OUT)/mktree.o
$(OUT)/treetest: $(OUT)/treetest.o
$(OUT)/treetest $(OUT)/veritest: $(OUT)/parser.o $(OUT)/errors.o \
                 $(OUT)/path.o $(OUT)/crc32.o $(OUT)/fs.o $(OUT)/compat.o

$(TESTS): $(OUT)/unity.o
	$(CC) $(LDFLAGS) $(FLAGS) -o $@ $^ $(LDLIBS)

$(OUT):
	$(Q)mkdir -p $@

$(UNITY)/unity.c:
	$(Q)git submodule update --init -- tests/unity

$(MEMORY)/unity_memory.c: | $(UNITY)/unity.c

MODULES = $(LIB_OBJECTS) $(OUT)/main.o
$(MODULES): $(OUT)/%.o: src/%.c
$(addsuffix .o,$(TESTS)): $(OUT)/%.o: tests/%.c
$(OUT)/unity.o: $(UNITY)/unity.c
$(OUT)/unity_memory.o: $(MEMORY)/unity_memory.c

OBJECTS = $(addsuffix .o,$(TESTS)) $(MODULES) \
          $(OUT)/unity.o $(OUT)/unity_memory.o
$(filter-out $(MODULES),$(OBJECTS)): | $(UNITY)/unity.c
$(OBJECTS): GNUmakefile | $(OUT)
	$(CC) $(CPPFLAGS) $(INCLUDES) $(CFLAGS) $(FLAGS) -MMD -MP -c \
	    $(firstword $(filter %.c,$^)) -o $@

-include $(wildcard $(OUT)/*.d)

clean:
	$(Q)rm -rf build/gcc build/coverage build/sanitize
