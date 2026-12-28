# Open Watcom 1.9, DOS, 32-bit OS/2 or Linux (portable unit tests only)
# Use wmake VERBOSE=1 to show auxiliary commands.
!ifeq VERBOSE 1
Q =
!else
Q = @
!endif

!ifndef TARGET
TARGET = DOS
!endif

!ifdef __UNIX__
SEP = /
!else
SEP = \
!endif

LINKER = wlink
!ifeqi TARGET DOS
OUTDIR = build$(SEP)dos
CC = wcc
!ifdef LIBMODEL
SUFFIX = $(LIBMODEL)
!else
SUFFIX = c
!endif
CFLAGS = -bt=dos -m$(SUFFIX) -zq
LINK_SYSTEM = dos
STACK = option stack=49152
!else ifeqi TARGET OS2
OUTDIR = build$(SEP)os2
CC = wcc386
CFLAGS = -bt=os2 -zq
LINK_SYSTEM = os2v2
STACK =
!else ifeqi TARGET LINUX
OUTDIR = build$(SEP)linux
CC = wcc386
CFLAGS = -bt=linux -zq -i=$(%WATCOM)$(SEP)lh
LINK_SYSTEM = linux
STACK =
!else
!error Invalid TARGET. Use TARGET=DOS, TARGET=OS2 or TARGET=LINUX.
!endif

OUT = $(OUTDIR)$(SEP)
LIBRARY = $(OUT)mktree$(SUFFIX).lib
OBJDIR = $(OUT)obj$(LIBMODEL)
OBJ = $(OBJDIR)$(SEP)

UNITY_DIR = tests$(SEP)unity
UNITY = $(UNITY_DIR)$(SEP)src$(SEP)
LIB_HEADERS = internal.h compat.h mktree.h
UNITY_HEADERS = $(UNITY)unity.h $(UNITY)unity_internals.h
UNITY_FLAGS = -dUNITY_EXCLUDE_FLOAT
MEMORY = $(UNITY_DIR)$(SEP)extras$(SEP)memory$(SEP)src$(SEP)
TEST_FLAGS = $(UNITY_FLAGS) -i=src -i=$(UNITY) -i=$(MEMORY)

.c : src
.h : src
.obj : $(OBJDIR)
.exe : $(OUTDIR)

!ifeqi TARGET LINUX
all lib archive mktree example functest test : .SYMBOLIC
	$(Q)echo Linux currently supports only unittest and clean.
	$(Q)%abort
!else
all : .SYMBOLIC lib mktree

mktree : .SYMBOLIC dirs MKTREE.EXE
!endif

dirs : .SYMBOLIC
	$(Q)if not exist build mkdir build
	$(Q)if not exist $(OUTDIR) mkdir $(OUTDIR)
	$(Q)if not exist $(OBJDIR) mkdir $(OBJDIR)

# Only an explicit DOS library build changes the model and object path.
!ifeqi TARGET DOS
!ifdef MODEL
!ifeqi MODEL s
DOSMODEL = s
!else ifeqi MODEL m
DOSMODEL = m
!else ifeqi MODEL c
# Compact uses the default objects and library.
!else ifeqi MODEL l
DOSMODEL = l
!else ifeqi MODEL h
DOSMODEL = h
!else
!error Invalid DOS MODEL. Use s, m, c, l or h.
!endif
!endif
!endif

!ifneqi TARGET LINUX
!ifdef DOSMODEL
lib : .SYMBOLIC
	$(Q)wmake -h $(__MAKEOPTS__) TARGET=DOS LIBMODEL=$(DOSMODEL) &
	    VERBOSE=$(VERBOSE) archive
!else
lib : .SYMBOLIC archive
!endif

archive : .SYMBOLIC dirs $(LIBRARY)

$(LIBRARY) : mktree.obj parser.obj errors.obj fs.obj &
              crc32.obj verify.obj path.obj compat.obj
	wlib -q -n -b $^@ @<<
$<
<<
!endif

unity : .SYMBOLIC dirs unity.obj

$(UNITY)unity.c :
	$(Q)if not exist $^@ git submodule update --init -- $(UNITY_DIR)

unity.obj : $(UNITY)unity.c $(UNITY_HEADERS) makefile
	$(CC) $(CFLAGS) $(UNITY_FLAGS) -fo=$(OBJ)$^&.obj $[@

unitymem.obj : $(MEMORY)unity_memory.c $(MEMORY)unity_memory.h &
               $(UNITY_HEADERS) makefile
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

pathtest.obj : tests$(SEP)pathtest.c $(LIB_HEADERS) &
               $(UNITY_HEADERS) makefile
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

parstest.obj : tests$(SEP)parstest.c parser.c $(LIB_HEADERS) &
               $(UNITY_HEADERS) $(MEMORY)unity_memory.h makefile
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

errtest.obj : tests$(SEP)errtest.c errors.c $(LIB_HEADERS) &
              $(UNITY_HEADERS) $(MEMORY)unity_memory.h makefile
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

crctest.obj : tests$(SEP)crctest.c $(LIB_HEADERS) $(UNITY_HEADERS) makefile
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

!ifeqi TARGET LINUX
timetest.obj : tests$(SEP)timetest.c compat.c $(LIB_HEADERS) &
               $(UNITY_HEADERS) makefile
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

TIMETEST.EXE : unity.obj timetest.obj
fstest.obj : tests$(SEP)fslinux.c fs.c $(LIB_HEADERS) $(UNITY_HEADERS) makefile
!else
fstest.obj : tests$(SEP)fstest.c fs.c $(LIB_HEADERS) $(UNITY_HEADERS) makefile
!endif
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

treetest.obj : tests$(SEP)treetest.c mktree.c $(LIB_HEADERS) &
               $(UNITY_HEADERS) makefile
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

veritest.obj : tests$(SEP)veritest.c verify.c $(LIB_HEADERS) &
               $(UNITY_HEADERS) makefile
	$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

CRCTEST.EXE : unity.obj crctest.obj crc32.obj
!ifeqi TARGET LINUX
FSTEST.EXE : unity.obj fstest.obj errors.obj
!else
FSTEST.EXE : unity.obj fstest.obj mktree.obj parser.obj errors.obj &
             crc32.obj path.obj compat.obj
!endif
PATHTEST.EXE : unity.obj pathtest.obj path.obj
VERITEST.EXE : unity.obj veritest.obj mktree.obj parser.obj errors.obj &
               crc32.obj path.obj fs.obj compat.obj
TREETEST.EXE : unity.obj treetest.obj parser.obj errors.obj path.obj &
               crc32.obj fs.obj compat.obj
ERRTEST.EXE : unity.obj unitymem.obj errtest.obj
PARSTEST.EXE : unity.obj unitymem.obj parstest.obj errors.obj path.obj

PORTABLE_TESTS = PATHTEST.EXE PARSTEST.EXE ERRTEST.EXE CRCTEST.EXE FSTEST.EXE &
                 TREETEST.EXE
!ifeqi TARGET LINUX
UNIT_TESTS = $(PORTABLE_TESTS) TIMETEST.EXE
!ifdef __UNIX__
RUN_TESTS = 1
!endif
!else
UNIT_TESTS = $(PORTABLE_TESTS) VERITEST.EXE
!ifndef __UNIX__
RUN_TESTS = 1
!endif
!endif

unittest : .SYMBOLIC dirs $(UNIT_TESTS)
!ifdef RUN_TESTS
	$(Q)$(OUT)PATHTEST.EXE
	$(Q)$(OUT)PARSTEST.EXE
	$(Q)$(OUT)ERRTEST.EXE
	$(Q)$(OUT)CRCTEST.EXE
	$(Q)$(OUT)FSTEST.EXE
	$(Q)$(OUT)TREETEST.EXE
!ifeqi TARGET LINUX
	$(Q)$(OUT)TIMETEST.EXE
!else
	$(Q)$(OUT)VERITEST.EXE
!endif
!else
	$(Q)echo Run $(UNIT_TESTS) on $(TARGET).
!endif

compat.obj : compat.c $(LIB_HEADERS) makefile
path.obj : path.c $(LIB_HEADERS) makefile
verify.obj : verify.c $(LIB_HEADERS) makefile
fs.obj : fs.c $(LIB_HEADERS) makefile
crc32.obj : crc32.c $(LIB_HEADERS) makefile
main.obj : main.c mktree.h makefile
mktree.obj : mktree.c $(LIB_HEADERS) makefile
parser.obj : parser.c $(LIB_HEADERS) makefile
errors.obj : errors.c $(LIB_HEADERS) makefile

!ifneqi TARGET LINUX
example : .SYMBOLIC dirs EXAMPLE.EXE
!ifdef __UNIX__
	$(Q)echo Run $(OUT)EXAMPLE.EXE on $(TARGET).
!else
	$(Q)$(OUT)EXAMPLE.EXE
!endif

example.obj : example$(SEP)example.c mktree.h makefile
	$(CC) $(CFLAGS) -i=src -fo=$(OBJ)$^&.obj $[@

EXAMPLE.EXE : example.obj $(LIBRARY)
MKTREE.EXE : main.obj $(LIBRARY)

MKTREE.EXE EXAMPLE.EXE :
	$(LINKER) @<<
option quiet
system $(LINK_SYSTEM)
$(STACK)
name $(OUT)$^.
file $[@
library $(LIBRARY)
<<

functest.obj : tests$(SEP)functest.c makefile
	$(CC) $(CFLAGS) -fo=$(OBJ)$^&.obj $[@

FUNCTEST.EXE : functest.obj

functest : .SYMBOLIC dirs MKTREE.EXE FUNCTEST.EXE

test : .SYMBOLIC functest
!ifdef __UNIX__
	$(Q)echo Run $(OUT)FUNCTEST.EXE from the project root on $(TARGET).
!else
	$(Q)$(OUT)FUNCTEST.EXE
!endif
!endif

FUNCTEST.EXE PARSTEST.EXE ERRTEST.EXE TREETEST.EXE &
VERITEST.EXE PATHTEST.EXE CRCTEST.EXE FSTEST.EXE TIMETEST.EXE :
	$(LINKER) @<<
option quiet
system $(LINK_SYSTEM)
$(STACK)
name $(OUT)$^.
file { $< }
<<

.c.obj :
	$(CC) $(CFLAGS) -fo=$(OBJ)$^&.obj $[@

clean : .SYMBOLIC
!ifdef __UNIX__
	$(Q)rm -f $(OUT)mktree.lib
!ifeqi TARGET DOS
	$(Q)rm -f $(OUT)mktree[smclh].lib $(OUT)obj[smclh]/*.obj
!endif
	$(Q)rm -f $(OBJ)*.obj $(OUT)MKTREE.EXE $(OUT)FUNCTEST.EXE
	$(Q)rm -f $(OUT)CRCTEST.EXE $(OUT)FSTEST.EXE $(OUT)TIMETEST.EXE
	$(Q)rm -f $(OUT)PARSTEST.EXE $(OUT)ERRTEST.EXE $(OUT)TREETEST.EXE
	$(Q)rm -f $(OUT)PATHTEST.EXE $(OUT)VERITEST.EXE $(OUT)EXAMPLE.EXE
!else
	$(Q)if exist $(OUT)mktree.lib del $(OUT)mktree.lib
!ifeqi TARGET DOS
	$(Q)for %m in (s m c l h) do if exist $(OUT)mktree%m.lib &
	    del $(OUT)mktree%m.lib
	$(Q)for %m in (s m c l h) do if exist $(OUT)obj%m$(SEP)*.obj &
	    del $(OUT)obj%m$(SEP)*.obj
!endif
	$(Q)if exist $(OBJ)*.obj del $(OBJ)*.obj
	$(Q)if exist $(OUT)MKTREE.EXE del $(OUT)MKTREE.EXE
	$(Q)if exist $(OUT)FUNCTEST.EXE del $(OUT)FUNCTEST.EXE
	$(Q)if exist $(OUT)CRCTEST.EXE del $(OUT)CRCTEST.EXE
	$(Q)if exist $(OUT)FSTEST.EXE del $(OUT)FSTEST.EXE
	$(Q)if exist $(OUT)PATHTEST.EXE del $(OUT)PATHTEST.EXE
	$(Q)if exist $(OUT)PARSTEST.EXE del $(OUT)PARSTEST.EXE
	$(Q)if exist $(OUT)ERRTEST.EXE del $(OUT)ERRTEST.EXE
	$(Q)if exist $(OUT)TIMETEST.EXE del $(OUT)TIMETEST.EXE
	$(Q)if exist $(OUT)TREETEST.EXE del $(OUT)TREETEST.EXE
	$(Q)if exist $(OUT)EXAMPLE.EXE del $(OUT)EXAMPLE.EXE
	$(Q)if exist $(OUT)VERITEST.EXE del $(OUT)VERITEST.EXE
!endif
