# e470-scan — libchmp + CLI + SANE PoC + eSCL PoC

PREFIX  ?= /usr/local
BUILD   ?= build

CC      ?= cc
CFLAGS  ?= -O2 -g -Wall -Wextra -std=c11
# glibc hides strdup/usleep/sigaction/strncasecmp under -std=c11 without this.
CFLAGS  += -D_DEFAULT_SOURCE
CFLAGS  += -Ilibchmp/include -Ilibchmp/src

CURL_CFLAGS := $(shell pkg-config --cflags libcurl 2>/dev/null)
CURL_LIBS   := $(shell pkg-config --libs libcurl 2>/dev/null)
ifeq ($(CURL_LIBS),)
  CURL_LIBS := -lcurl
endif

SANE_CFLAGS := $(shell pkg-config --cflags sane-backends 2>/dev/null)
SANE_LIBS   := $(shell pkg-config --libs sane-backends 2>/dev/null)

JPEG_CFLAGS := $(shell pkg-config --cflags libjpeg 2>/dev/null)
JPEG_LIBS   := $(shell pkg-config --libs libjpeg 2>/dev/null)
ifeq ($(JPEG_LIBS),)
  JPEG_LIBS := -ljpeg
endif

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  # Homebrew SANE loads Mach-O bundles named libsane-BACKEND.1.so
  SHLIB_EXT := 1.so
  SHLIB_FLAGS := -bundle -undefined dynamic_lookup
else
  SHLIB_EXT := so
  SHLIB_FLAGS := -shared -fPIC
  CFLAGS += -fPIC
endif

LIBCHMP_SRCS := libchmp/src/chmp_http.c libchmp/src/chmp_proto.c libchmp/src/chmp_scan.c libchmp/src/chmp_snmp.c libchmp/src/chmp_status.c
LIBCHMP_OBJS := $(patsubst libchmp/src/%.c,$(BUILD)/%.o,$(LIBCHMP_SRCS))

.PHONY: all lib cli sane escl test clean install-cli

all: lib cli sane escl

lib: $(BUILD)/libchmp.a

cli: $(BUILD)/e470-scan

sane: $(BUILD)/libsane-chmp.$(SHLIB_EXT) sane/chmp.conf sane/dll.conf

escl: $(BUILD)/e470-escl

test: $(BUILD)/chmp-reply-test
	$(BUILD)/chmp-reply-test

$(BUILD):
	mkdir -p $(BUILD)

SANE_LIBDIR ?= $(shell brew --prefix sane-backends 2>/dev/null)/lib/sane
SANE_ETCDIR ?= /usr/local/etc/sane.d

.PHONY: install-sane
install-sane: sane
	@test -d "$(SANE_LIBDIR)" || (echo "SANE libdir missing: $(SANE_LIBDIR)"; exit 1)
	install -m 755 $(BUILD)/libsane-chmp.$(SHLIB_EXT) $(SANE_LIBDIR)/libsane-chmp.$(SHLIB_EXT)
	ln -sf libsane-chmp.$(SHLIB_EXT) $(SANE_LIBDIR)/libsane-chmp.so
	@if [ ! -f "$(SANE_ETCDIR)/chmp.conf" ]; then \
	  install -m 644 sane/chmp.conf $(SANE_ETCDIR)/chmp.conf; \
	else \
	  echo "Keeping existing $(SANE_ETCDIR)/chmp.conf"; \
	fi
	grep -q '^chmp$$' $(SANE_ETCDIR)/dll.conf 2>/dev/null || echo chmp >> $(SANE_ETCDIR)/dll.conf
	@echo "Installed. Try: scanimage -L"

$(BUILD)/%.o: libchmp/src/%.c libchmp/include/chmp.h libchmp/src/chmp_internal.h | $(BUILD)
	$(CC) $(CFLAGS) $(CURL_CFLAGS) -c -o $@ $<

$(BUILD)/libchmp.a: $(LIBCHMP_OBJS)
	ar rcs $@ $^

$(BUILD)/e470-scan: cli/e470-scan.c $(BUILD)/libchmp.a | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $< $(BUILD)/libchmp.a $(CURL_LIBS)

$(BUILD)/libsane-chmp.$(SHLIB_EXT): sane/chmp.c $(BUILD)/libchmp.a | $(BUILD)
	$(CC) $(CFLAGS) $(SANE_CFLAGS) $(JPEG_CFLAGS) $(SHLIB_FLAGS) -o $@ $< \
		$(BUILD)/libchmp.a $(CURL_LIBS) $(JPEG_LIBS) $(SANE_LIBS)

sane/chmp.conf: sane/chmp.conf.in
	cp $< $@

sane/dll.conf:
	echo chmp > $@

$(BUILD)/chmp-reply-test: test/chmp_reply_test.c $(BUILD)/libchmp.a | $(BUILD)
	$(CC) $(CFLAGS) $(CURL_CFLAGS) -o $@ $< $(BUILD)/libchmp.a $(CURL_LIBS)

$(BUILD)/e470-escl: escl/main.c escl/escl_http.c escl/escl_http.h $(BUILD)/libchmp.a | $(BUILD)
	$(CC) $(CFLAGS) -o $@ escl/main.c escl/escl_http.c \
		$(BUILD)/libchmp.a $(CURL_LIBS) -lpthread

install-cli: $(BUILD)/e470-scan
	install -d $(PREFIX)/bin
	install -m 755 $(BUILD)/e470-scan $(PREFIX)/bin/e470-scan

clean:
	rm -rf $(BUILD) sane/chmp.conf sane/dll.conf
