# Lingua — universal Linux installer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build: make            -> bin/lingua (CLI), bin/linguad (backend daemon),
#                            bin/lingua-gui-demo (unprivileged IPC demo)
# Test: make check       -> unit tests
# Clean: make clean

CC       ?= gcc
CFLAGS   ?= -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE
# header dependency tracking: without this, editing a .h leaves stale .o
# files with a skewed struct ABI (bit us in phase 3: profile.h change made
# disks.o read swap_enabled from the wrong offset — phantom test failures).
DEPFLAGS  = -MMD -MP
LDFLAGS  ?=
LIBS      = -lcrypt

# GUI (X11/Xft).  pkg-config when available, else sane defaults.
X11_CFLAGS  := $(shell pkg-config --cflags x11 xft 2>/dev/null || echo -I/usr/include/X11 -I/usr/include/freetype2)
X11_LIBS    := $(shell pkg-config --libs x11 xft 2>/dev/null || echo -lX11 -lXft)

COMMON_SRC := common/util.c common/json.c common/log.c common/proc.c \
              common/sysinfo.c common/ipc.c common/profile.c
BACKEND_SRC := backend/catalog.c backend/disks.c backend/net.c backend/locale.c \
              backend/mirrors.c \
              backend/privilege.c \
               backend/bootloader.c backend/install.c backend/linguad.c \
               backend/engines/engine.c backend/engines/engine_util.c \
               backend/engines/engine_debootstrap.c backend/engines/engine_pacstrap.c \
               backend/engines/engine_dnf.c backend/engines/engine_xbps.c \
               backend/engines/engine_nix.c
CLI_SRC := cli/main.c

ALL_INC := -Icommon -Ibackend -Ibackend/engines

BIN := bin
OBJS_DIR := obj

GUI_SRC := gui/xui.c gui/worldmap.c gui/worldmap_geo.c gui/worldmap_data.c gui/daemon.c gui/wizard.c

all: $(BIN)/lingua $(BIN)/linguad $(BIN)/lingua-gui-demo $(BIN)/lingua-gui

# ---- common + backend static libs -------------------------------------------------

$(OBJS_DIR):
	@mkdir -p $(OBJS_DIR)

$(OBJS_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(ALL_INC) -c $< -o $@

# pull in per-object header deps (-MMD -MP above)
DEPS := $(shell find $(OBJS_DIR) -name '*.d' 2>/dev/null)
-include $(DEPS)

$(OBJS_DIR)/libcommon.a: $(patsubst %.c,$(OBJS_DIR)/%.o,$(COMMON_SRC))
	ar rcs $@ $^

$(OBJS_DIR)/libbackend.a: $(patsubst %.c,$(OBJS_DIR)/%.o,$(filter-out backend/linguad.c,$(BACKEND_SRC)))
	ar rcs $@ $^

# ---- binaries ----------------------------------------------------------------------

# CLI links everything directly (works both as root CLI and as daemon client)
$(BIN)/lingua: $(patsubst %.c,$(OBJS_DIR)/%.o,$(COMMON_SRC) $(CLI_SRC) $(filter-out backend/linguad.c,$(BACKEND_SRC)))
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

# daemon: backend + common (no CLI)
$(BIN)/linguad: $(patsubst %.c,$(OBJS_DIR)/%.o,$(COMMON_SRC) $(filter-out backend/linguad.c,$(BACKEND_SRC)) backend/linguad.c)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

# unprivileged GUI demo client (socket only)
$(BIN)/lingua-gui-demo: $(OBJS_DIR)/gui/demo.o $(OBJS_DIR)/libcommon.a
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^

# the phase-2 GUI wizard (unprivileged X11/Xft client over the linguad socket)
$(OBJS_DIR)/gui/%.o: gui/%.c
	@mkdir -p $(OBJS_DIR)/gui
	$(CC) $(CFLAGS) $(DEPFLAGS) $(ALL_INC) $(X11_CFLAGS) -c $< -o $@

# links libbackend for the catalog (device presets) — filtered root daemon stays out
$(BIN)/lingua-gui: $(patsubst %.c,$(OBJS_DIR)/%.o,$(GUI_SRC)) $(OBJS_DIR)/libcommon.a $(OBJS_DIR)/libbackend.a
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^ $(X11_LIBS)

$(OBJS_DIR)/gui/demo.o: gui/demo.c
	@mkdir -p $(OBJS_DIR)/gui
	$(CC) $(CFLAGS) $(ALL_INC) -c $< -o $@

# ---- tests ------------------------------------------------------------------------

TEST_SRC := tests/test_main.c
TEST_EXTRA_SRC := gui/worldmap_geo.c gui/worldmap_data.c gui/wizard-core.c
$(BIN)/lingua-tests: $(patsubst %.c,$(OBJS_DIR)/%.o,$(COMMON_SRC) $(filter-out backend/linguad.c,$(BACKEND_SRC)) $(TEST_SRC) $(TEST_EXTRA_SRC))
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

check: $(BIN)/lingua-tests
	./$(BIN)/lingua-tests

# ---- housekeeping -----------------------------------------------------------------

install: all
	install -Dm755 $(BIN)/lingua $(DESTDIR)/usr/bin/lingua
	install -Dm755 $(BIN)/linguad $(DESTDIR)/usr/sbin/linguad
	install -Dm755 $(BIN)/lingua-gui-demo $(DESTDIR)/usr/bin/lingua-gui-demo
	install -Dm755 $(BIN)/lingua-gui $(DESTDIR)/usr/bin/lingua-gui

clean:
	rm -rf $(OBJS_DIR) $(BIN)

.PHONY: all check clean install

# ---- phase 5: GTK4 wizard (optional target; built when gtk4 is available) -------
GTK4_CFLAGS := $(shell pkg-config --cflags gtk4 2>/dev/null)
GTK4_LIBS   := $(shell pkg-config --libs gtk4 2>/dev/null)
GTK_SRC     := gui/wizard-gtk.c gui/wizard-core.c gui/lingua-gui-gtk.c gui/daemon.c

ifneq ($(GTK4_LIBS),)
.PHONY: gui-gtk
gui-gtk: $(OBJS_DIR)/libcommon.a $(OBJS_DIR)/libbackend.a
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) $(ALL_INC) $(GTK4_CFLAGS) $(GTK_SRC) \
	      $(OBJS_DIR)/libcommon.a $(OBJS_DIR)/libbackend.a \
	      -o $(BIN)/lingua-gui-gtk $(GTK4_LIBS) $(LIBS)
else
gui-gtk:
	@echo "gtk4 not found (pkg-config gtk4): skipping the GTK4 wizard target"
endif
