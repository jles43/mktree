# Open Watcom 1.9, DOS or 32-bit OS/2
# Use wmake VERBOSE=1 to show commands.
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
CFLAGS = -bt=dos -mc -zq
LINK_SYSTEM = dos
STACK = option stack=49152
!else ifeqi TARGET OS2
OUTDIR = build$(SEP)os2
CC = wcc386
CFLAGS = -bt=os2 -zq
LINK_SYSTEM = os2v2
STACK =
!else
!error Invalid TARGET. Use TARGET=DOS or TARGET=OS2.
!endif

OUT = $(OUTDIR)$(SEP)
OBJDIR = $(OUT)obj
OBJ = $(OBJDIR)$(SEP)

UNITY_DIR = tests$(SEP)unity
UNITY = $(UNITY_DIR)$(SEP)src$(SEP)
UNITY_HEADERS = $(UNITY)unity.h $(UNITY)unity_internals.h
UNITY_FLAGS = -dUNITY_EXCLUDE_FLOAT
MEMORY = $(UNITY_DIR)$(SEP)extras$(SEP)memory$(SEP)src$(SEP)
TEST_FLAGS = $(UNITY_FLAGS) -i=src -i=$(UNITY) -i=$(MEMORY)

.c : src
.h : src
.obj : $(OBJDIR)
.exe : $(OUTDIR)

all : .SYMBOLIC mktree

mktree : .SYMBOLIC dirs MKTREE.EXE

dirs : .SYMBOLIC
	$(Q)if not exist build mkdir build
	$(Q)if not exist $(OUTDIR) mkdir $(OUTDIR)
	$(Q)if not exist $(OBJDIR) mkdir $(OBJDIR)

unity : .SYMBOLIC dirs unity.obj

$(UNITY)unity.c :
	$(Q)if not exist $^@ git submodule update --init -- $(UNITY_DIR)

unity.obj : $(UNITY)unity.c $(UNITY_HEADERS) makefile
	$(Q)$(CC) $(CFLAGS) $(UNITY_FLAGS) -fo=$(OBJ)$^&.obj $[@

unitymem.obj : $(MEMORY)unity_memory.c $(MEMORY)unity_memory.h &
               $(UNITY_HEADERS) makefile
	$(Q)$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

parstest.obj : tests$(SEP)parstest.c parser.c internal.h mktree.h &
               $(UNITY_HEADERS) $(MEMORY)unity_memory.h makefile
	$(Q)$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

errtest.obj : tests$(SEP)errtest.c errors.c internal.h mktree.h &
              $(UNITY_HEADERS) $(MEMORY)unity_memory.h makefile
	$(Q)$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

treetest.obj : tests$(SEP)treetest.c mktree.c fs.c crc32.c &
               internal.h mktree.h &
               $(UNITY_HEADERS) makefile
	$(Q)$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

veritest.obj : tests$(SEP)veritest.c verify.c fs.c internal.h mktree.h &
               $(UNITY_HEADERS) makefile
	$(Q)$(CC) $(CFLAGS) $(TEST_FLAGS) -fo=$(OBJ)$^&.obj $[@

VERITEST.EXE : unity.obj veritest.obj mktree.obj parser.obj errors.obj &
               crc32.obj
TREETEST.EXE : unity.obj treetest.obj parser.obj errors.obj
ERRTEST.EXE : unity.obj unitymem.obj errtest.obj
PARSTEST.EXE : unity.obj unitymem.obj parstest.obj errors.obj

unittest : .SYMBOLIC dirs PARSTEST.EXE ERRTEST.EXE TREETEST.EXE VERITEST.EXE
!ifdef __UNIX__
	$(Q)echo Run PARSTEST, ERRTEST, TREETEST and VERITEST on $(TARGET).
!else
	$(Q)$(OUT)PARSTEST.EXE
	$(Q)$(OUT)ERRTEST.EXE
	$(Q)$(OUT)TREETEST.EXE
	$(Q)$(OUT)VERITEST.EXE
!endif

verify.obj : verify.c internal.h mktree.h makefile
fs.obj : fs.c internal.h mktree.h makefile
crc32.obj : crc32.c internal.h mktree.h makefile
main.obj : main.c internal.h mktree.h makefile
mktree.obj : mktree.c internal.h mktree.h makefile
parser.obj : parser.c internal.h mktree.h makefile
errors.obj : errors.c internal.h mktree.h makefile

MKTREE.EXE : main.obj mktree.obj parser.obj errors.obj fs.obj crc32.obj &
             verify.obj

functest.obj : tests$(SEP)functest.c makefile
	$(Q)$(CC) $(CFLAGS) -fo=$(OBJ)$^&.obj $[@

FUNCTEST.EXE : functest.obj

functest : .SYMBOLIC dirs MKTREE.EXE FUNCTEST.EXE

test : .SYMBOLIC functest
!ifdef __UNIX__
	$(Q)echo Run $(OUT)FUNCTEST.EXE from the project root on $(TARGET).
!else
	$(Q)$(OUT)FUNCTEST.EXE
!endif

MKTREE.EXE FUNCTEST.EXE PARSTEST.EXE ERRTEST.EXE TREETEST.EXE &
VERITEST.EXE :
	$(Q)$(LINKER) @<<
option quiet
system $(LINK_SYSTEM)
$(STACK)
name $(OUT)$^.
file { $< }
<<

.c.obj :
	$(Q)$(CC) $(CFLAGS) -fo=$(OBJ)$^&.obj $[@

clean : .SYMBOLIC
!ifdef __UNIX__
	$(Q)rm -f $(OBJ)*.obj $(OUT)MKTREE.EXE $(OUT)FUNCTEST.EXE
	$(Q)rm -f $(OUT)PARSTEST.EXE $(OUT)ERRTEST.EXE $(OUT)TREETEST.EXE
	$(Q)rm -f $(OUT)VERITEST.EXE
!else
	$(Q)if exist $(OBJ)*.obj del $(OBJ)*.obj
	$(Q)if exist $(OUT)MKTREE.EXE del $(OUT)MKTREE.EXE
	$(Q)if exist $(OUT)FUNCTEST.EXE del $(OUT)FUNCTEST.EXE
	$(Q)if exist $(OUT)PARSTEST.EXE del $(OUT)PARSTEST.EXE
	$(Q)if exist $(OUT)ERRTEST.EXE del $(OUT)ERRTEST.EXE
	$(Q)if exist $(OUT)TREETEST.EXE del $(OUT)TREETEST.EXE
	$(Q)if exist $(OUT)VERITEST.EXE del $(OUT)VERITEST.EXE
!endif
