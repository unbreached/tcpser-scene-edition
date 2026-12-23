.DEFAULT_GOAL := all
SRC=src
SRCS = $(SRC)/bridge.c $(SRC)/debug.c $(SRC)/getcmd.c $(SRC)/ip.c $(SRC)/init.c $(SRC)/modem_core.c $(SRC)/nvt.c $(SRC)/serial.c $(SRC)/ip232.c $(SRC)/util.c $(SRC)/phone_book.c $(SRC)/tcpser.c $(SRC)/line.c $(SRC)/dce.c $(SRC)/analyzer.c $(SRC)/dashboard.c $(SRC)/activity.c $(SRC)/petscii.c $(SRC)/connlog.c $(SRC)/webhook.c $(SRC)/webserver.c $(SRC)/secure_script.c $(SRC)/secure_paths.c $(SRC)/secure_http.c $(SRC)/web_assets.c $(SRC)/tui.c $(SRC)/options.c
OBJS = $(SRC)/bridge.o $(SRC)/debug.o $(SRC)/getcmd.o $(SRC)/ip.o $(SRC)/init.o $(SRC)/modem_core.o $(SRC)/nvt.o $(SRC)/serial.o $(SRC)/ip232.o $(SRC)/util.o $(SRC)/phone_book.o $(SRC)/tcpser.o $(SRC)/dce.o $(SRC)/line.o $(SRC)/analyzer.o $(SRC)/dashboard.o $(SRC)/activity.o $(SRC)/petscii.o $(SRC)/connlog.o $(SRC)/webhook.o $(SRC)/webserver.o $(SRC)/secure_script.o $(SRC)/secure_paths.o $(SRC)/secure_http.o $(SRC)/web_assets.o $(SRC)/tui.o $(SRC)/options.o

# Web dashboard static files live in src/web/ and are embedded into the binary
# at build time (POSIX sh + od, no extra tools). Edit the files there, not the
# generated web_assets.c.
WEB_FILES = $(SRC)/web/station.css $(SRC)/web/station.js $(SRC)/web/floppy.svg \
            $(SRC)/web/index.html $(SRC)/web/app.js $(SRC)/web/demo.js $(SRC)/web/monitor.js $(SRC)/web/style.css \
            $(SRC)/web/dashboard.html $(SRC)/web/dashboard.css $(SRC)/web/dashboard.js $(SRC)/web/ambience.js $(SRC)/web/login.js
$(SRC)/web_assets.c: $(WEB_FILES) tools/embed.sh
	sh tools/embed.sh $@ $(WEB_FILES)
# cc is gcc on Linux and clang on macOS/BSD; override with make CC=...
CC ?= cc
# compiler for the sanitizer builds (check-asan / check-tsan); gcc works too
SAN_CC ?= clang
DEF =
UNAME_S := $(shell uname -s)

# Hardening: stack canaries, fortified libc calls, format-string checks, PIE.
HARDEN_CFLAGS = -fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2 \
                -Wformat -Wformat-security -fPIE
CFLAGS = -O2 -g $(DEF) -Wall -Wextra -Wno-unused-parameter $(HARDEN_CFLAGS)

LDFLAGS = -lpthread -fPIE
# Full RELRO + immediate binding are GNU ld features (Linux); harmless to skip
# elsewhere (macOS produces PIE by default).
ifeq ($(UNAME_S),Linux)
LDFLAGS += -pie -Wl,-z,relro,-z,now
endif
# Automatic header dependency tracking (gcc/clang): editing a .h now rebuilds
# every .c that includes it. Previously only the touched .c was recompiled, so
# a struct change in modem_core.h left other objects with a stale layout.
DEPFLAGS = -MMD -MP
DEPS = $(OBJS:.o=.d)

# Install paths (override with: make install PREFIX=/opt/tcpser)
PREFIX ?= /usr/local
BINDIR = $(PREFIX)/bin
MANDIR = $(PREFIX)/share/man/man1
DATADIR = $(PREFIX)/share/tcpser
DESTDIR ?=
# Only these shipped templates belong to the installer. A sysop may keep
# other PETSCII files next to them, or edit the installed copies in place.
TEMPLATES = accessgranted.seq backspace.seq busy.seq prelogin.seq \
            com.tcpser.bbs.plist tcpser.service tcpser.conf

all:	tcpser

$(SRC)/%.o: $(SRC)/%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

-include $(DEPS)

tcpser: $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

install: tcpser
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 tcpser $(DESTDIR)$(BINDIR)/tcpser
	install -d $(DESTDIR)$(MANDIR)
	install -m 644 man/tcpser.1 $(DESTDIR)$(MANDIR)/tcpser.1
	install -d $(DESTDIR)$(DATADIR)
	@set -e; for name in $(TEMPLATES) tcpser.blocklist; do \
	  dst="$(DESTDIR)$(DATADIR)/$$name"; \
	  if [ -e "$$dst" ] || [ -L "$$dst" ]; then \
	    echo "keeping existing $$dst"; \
	    if [ "$$name" != tcpser.blocklist ] && [ -f "$$dst" ] && [ ! -L "$$dst" ] && ! cmp -s "data/$$name" "$$dst"; then \
	      echo "new template: $$dst.new"; \
	      [ ! -L "$$dst.new" ] && [ ! -d "$$dst.new" ] || exit 1; \
	      install -m 644 "data/$$name" "$$dst.new"; \
	    fi; \
	  else install -m 644 "data/$$name" "$$dst"; fi; \
	done
	@echo ""
	@echo "Installed tcpser to $(DESTDIR)$(BINDIR)/tcpser"
	@echo "Data files installed to $(DESTDIR)$(DATADIR)/"
	@echo ""
	@echo "Example:"
	@echo "  tcpser -d /dev/ttyUSB0 -s 2400 -p 6400 -x -P $(DATADIR)/prelogin.seq"
	@echo ""
	@echo "Config file + service (Linux):"
	@echo "  sudo install -d /etc/tcpser && sudo cp -n $(DATADIR)/tcpser.conf /etc/tcpser/"
	@echo "  edit /etc/tcpser/tcpser.conf, then: tcpser check --config /etc/tcpser/tcpser.conf"
	@echo "  sudo cp $(DATADIR)/tcpser.service /etc/systemd/system/ && sudo systemctl enable --now tcpser"
	@echo "macOS:  sudo cp $(DATADIR)/com.tcpser.bbs.plist /Library/LaunchDaemons/  (edit paths first)"

# Removes what install put there; leaves operator data (connections.csv,
# an appended blocklist, stats) and anything else in the data dir alone.
uninstall:
	rm -f $(DESTDIR)$(BINDIR)/tcpser
	rm -f $(DESTDIR)$(MANDIR)/tcpser.1
	@set -e; for name in $(TEMPLATES); do \
	  for dst in "$(DESTDIR)$(DATADIR)/$$name" "$(DESTDIR)$(DATADIR)/$$name.new"; do \
	    if [ -f "$$dst" ] && [ ! -L "$$dst" ] && cmp -s "data/$$name" "$$dst"; then \
	      rm -f "$$dst"; \
	    fi; \
	  done; \
	done
	-rmdir $(DESTDIR)$(DATADIR) 2>/dev/null || echo "left $(DESTDIR)$(DATADIR) (contains operator data)"

depend:
	@echo "Header dependencies are tracked automatically (-MMD); nothing to do."

clean:
	-rm -f tcpser *.bak $(SRC)/*~ $(SRC)/*.o $(SRC)/*.d $(SRC)/*.bak $(SRC)/web_assets.c core
	-rm -rf build

# ---- tests ---------------------------------------------------------------
# make check       : drive the normal binary through a full modem session,
#                    the gates, the web dashboard, CLI validation, pty loss
# make check-asan  : same against an AddressSanitizer+UBSan build in build/;
#                    any sanitizer report fails the run
SAN_CFLAGS = -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter
build/check-activity: tests/activity.c $(SRC)/activity.c $(SRC)/activity.h
	mkdir -p build
	$(CC) $(CFLAGS) -I$(SRC) tests/activity.c $(SRC)/activity.c -o $@ $(LDFLAGS)

check: tcpser build/check-activity
	./build/check-activity
	@sh tools/gen-docs.sh ./tcpser --check || { echo "make check: FAILED (docs out of date)"; exit 1; }
	@python3 tests/run_tests.py ./tcpser || { echo "make check: FAILED"; exit 1; }

# Option tables in README.md / man/tcpser.1 / docs/configuration.md are generated from src/options.c
docs: tcpser
	sh tools/gen-docs.sh ./tcpser

check-docs: tcpser
	sh tools/gen-docs.sh ./tcpser --check

build/tcpser-asan: $(SRCS) $(wildcard $(SRC)/*.h)
	mkdir -p build
	$(SAN_CC) $(SAN_CFLAGS) $(DEF) $(SRCS) -o $@ -lpthread

check-asan: build/tcpser-asan
	ASAN_OPTIONS=halt_on_error=0:detect_leaks=0 python3 tests/run_tests.py build/tcpser-asan

# make check-tsan : same suite under ThreadSanitizer; any data race fails the run
TSAN_CFLAGS = -O1 -g -fsanitize=thread -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter
build/tcpser-tsan: $(SRCS) $(wildcard $(SRC)/*.h)
	mkdir -p build
	$(SAN_CC) $(TSAN_CFLAGS) $(DEF) $(SRCS) -o $@ -lpthread

check-tsan: build/tcpser-tsan
	TSAN_OPTIONS=report_signal_unsafe=0:halt_on_error=0:second_deadlock_stack=1 python3 tests/run_tests.py build/tcpser-tsan

.PHONY: all install uninstall depend clean check check-asan check-tsan docs check-docs

