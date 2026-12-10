# pushd/popd and ${VAR^^} need bash (also used by $(shell ...))
SHELL       = /bin/bash

ifeq (,$(LIBCMINI_DIR))
 LIBCMINI_DIR = /usr/local/lib/libcmini
endif

PREFIX      = m68k-atari-mint-

CSTD        = -std=c99

CFLAGS_2    = -x c -Werror -fno-builtin
LDFLAGS_2   = -Wl,--relax -Wl,--no-whole-archive
STARTUP     =

OPTFLAGS   = -Os

# Uncomment to use GEMDOS functions instead of standard C functions
CFLAGS_2 += -DGEMDOS_ONLY

ifneq (,$(LIBCMINI_DIR))
 CFLAGS_2  += -nostdlib -nodefaultlibs -DUSE_LIBCMINI -I$(LIBCMINI_DIR)/include
 LDFLAGS_2 += -nostdlib -nodefaultlibs -L$(LIBCMINI_DIR)/lib -lgcc -lcmini -lgcc
 STARTUP    = $(LIBCMINI_DIR)/lib/crt0.o
endif

CC	    = $(PREFIX)gcc.exe
AR	    = $(PREFIX)ar.exe
RANLIB	    = $(PREFIX)ranlib.exe
MAKE	    = make --no-print-directory
CP          = cp -a
MV          = mv
RM          = rm -f
MKDIR       = mkdir -p
ECHO		= echo
ECHON		= echo -n	# no linefeed
ZIP         = zip -rq
DEPEND      = .depend
CFLAGS      = -Wall -pedantic -fomit-frame-pointer $(CFLAGS_2) $(CSTD)
LDFLAGS	    = -s $(LDFLAGS_2)

LDLIBS_PRG	 =

PRG		 = autodst.prg
PRGU	 = $(shell PRG="$(PRG)"; echo "$${PRG^^}")
INI		 = autodst.ini
INIU	 = $(shell INI="$(INI)"; echo "$${INI^^}")
SRC	     = $(wildcard *.c)
OBJ	 = $(SRC:%.c=%.o)

VERSION		= $(file < VERSION)
RELEASEDIR	= release
RELEASEFILE	= autodst-$(VERSION).zip
RELEASEFILEU	= $(shell RELEASEFILE="$(RELEASEFILE)"; echo "$${RELEASEFILE^^}")
CHANGES		= $(RELEASEDIR)/changes-$(VERSION).txt
CHANGESU	= CHANGES.TXT

ifeq (,$(VERSION))
 VERSION = 0
endif

CFLAGS += -DVERSION="\"$(VERSION)\"" -DINI_FILE="\"$(INIU)\""


.NOTPARALLEL:	$(PRG)
.PHONY:	all clean depend dep release


all:	$(PRG)

clean:
	$(RM) $(OBJ) $(PRG)

depend dep:
	$(CC) $(CFLAGS) -MM $(SRC) >$(DEPEND)

release:	all
	@$(ECHON) "Creating ZIP for release v$(VERSION) "; \
	$(MKDIR) $(RELEASEDIR) && \
	$(CP) $(PRG) $(RELEASEDIR)/$(PRGU) && \
	$(CP) $(INI) $(RELEASEDIR)/$(INIU) && \
	$(CP) $(CHANGES) $(RELEASEDIR)/$(CHANGESU) && \
	pushd $(RELEASEDIR) >/dev/null && \
	$(RM) $(RELEASEFILEU) && \
	$(ZIP) $(RELEASEFILEU) $(PRGU) $(INIU) $(CHANGESU) && \
	$(RM) $(PRGU) $(INIU) $(CHANGESU) && \
	popd >/dev/null && \
	$(ECHO) "-> $(RELEASEDIR)/$(RELEASEFILEU)" || \
	$(ECHO) "failed!"

$(PRG): $(OBJ)
	$(CC) $(STARTUP) -o $(PRG) $(OBJ) $(LDLIBS_PRG) $(LDFLAGS)

%.o:	%.c VERSION
	$(CC) $(CFLAGS) $(OPTFLAGS) -c $< -o $@

-include $(DEPEND)
