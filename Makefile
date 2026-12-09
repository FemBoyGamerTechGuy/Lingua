# Lingua — universal Linux installer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build: make            -> bin/lingua (CLI), bin/linguad (backend daemon),
#                            bin/lingua-gui-demo (unprivileged IPC demo)
# Test: make check       -> unit tests
# Clean: make clean

CC       ?= gcc
CFLAGS   ?= -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE
LDFLAGS  ?=
LIBS      = -lcrypt

COMMON_SRC := common/util.c common/json.c common/log.c common/proc.c \
              common/sysinfo.c common/ipc.c common/profile.c
BACKEND_SRC := backend/catalog.c backend/disks.c backend/net.c backend/locale.c \
               backend/bootloader.c backend/install.c backend/linguad.c \
               backend/engines/engine.c backend/engines/engine_util.c \
               backend/engines/engine_debootstrap.c backend/engines/engine_pacstrap.c \
               backend/engines/engine_dnf.c backend/engines/engine_xbps.c \
               backend/engines/engine_nix.c
CLI_SRC := cli/main.c

ALL_INC := -Icommon -Ibackend -Ibackend/engines

BIN := bin
OBJS_DIR := obj

all: $(BIN)/lingua $(BIN)/linguad $(BIN)/lingua-gui-demo

# ---- common + backend static libs -------------------------------------------------

$(OBJS_DIR):
	@mkdir -p $(OBJS_DIR)

$(OBJS_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(ALL_INC) -c $< -o $@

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

$(OBJS_DIR)/gui/demo.o: gui/demo.c
	@mkdir -p $(OBJS_DIR)/gui
	$(CC) $(CFLAGS) $(ALL_INC) -c $< -o $@

# ---- tests ------------------------------------------------------------------------

TEST_SRC := tests/test_main.c
$(BIN)/lingua-tests: $(patsubst %.c,$(OBJS_DIR)/%.o,$(COMMON_SRC) $(filter-out backend/linguad.c,$(BACKEND_SRC)) $(TEST_SRC))
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

check: $(BIN)/lingua-tests
	./$(BIN)/lingua-tests

# ---- housekeeping -----------------------------------------------------------------

install: all
	install -Dm755 $(BIN)/lingua $(DESTDIR)/usr/bin/lingua
	install -Dm755 $(BIN)/linguad $(DESTDIR)/usr/sbin/linguad
	install -Dm755 $(BIN)/lingua-gui-demo $(DESTDIR)/usr/bin/lingua-gui-demo

clean:
	rm -rf $(OBJS_DIR) $(BIN)

.PHONY: all check clean install
