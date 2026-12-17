# SPDX-License-Identifier: GPL-3.0-or-later
VERSION := 0.1.0
PREFIX ?= /usr/local
LIBDIR ?= $(PREFIX)/lib
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2
DRIVER := radeonsi_drv_video.so
DEST := $(DESTDIR)$(LIBDIR)/chromium-vaapi-h264-fix
COMMON = -std=c11 -Wall -Wextra -pthread -Isrc -include build/backend.h \
         $(shell $(PKG_CONFIG) --cflags libva)
export BACKEND

.PHONY: all check install uninstall clean dist FORCE
all: build/$(DRIVER)

build:
	mkdir -p $@

# Cache the choice across make, make check and make install. Keep the
# driver's symlink path so Mesa upgrades can replace its target.
build/backend.h: Makefile $(if $(BACKEND),FORCE) | build
	@set -eu; path="$${BACKEND:-}"; \
	if [ -z "$$path" ]; then \
	    dir=$$($(PKG_CONFIG) --variable=driverdir libva); \
	    test -n "$$dir" || { echo "Specify BACKEND=/absolute/path/to/$(DRIVER)" >&2; exit 1; }; \
	    dir=$${dir%/}; path="$$dir/$(DRIVER)"; \
	    if [ -f "$$dir-freeworld/$(DRIVER)" ]; then path="$$dir-freeworld/$(DRIVER)"; fi; \
	fi; \
	case "$$path" in /*) ;; *) echo 'BACKEND must be an absolute path' >&2; exit 1;; esac; \
	case "$$path" in *'"'*|*'\'*|*':'*) echo 'Use a single backend path without quotes, colons or backslashes' >&2; exit 1;; esac; \
	printf 'Mesa backend: %s\n' "$$path"; \
	printf '#define BACKEND_PATH "%s"\n' "$$path" > "$@.tmp"; \
	if cmp -s "$@.tmp" "$@"; then rm "$@.tmp"; else mv "$@.tmp" "$@"; fi

build/$(DRIVER): src/wrapper.c build/backend.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(COMMON) -fPIC -fvisibility=hidden -shared \
	    $(LDFLAGS) -o $@.tmp $< $(LDLIBS) -ldl
	mv -f $@.tmp $@

build/test: tests/test.c src/wrapper.c build/backend.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(COMMON) -UNDEBUG $(LDFLAGS) -o $@ $< $(LDLIBS) -ldl

check: all build/test
	./build/test

install: all
	install -d "$(DEST)"
	@set -eu; tmp=$$(mktemp "$(DEST)/.proxy.XXXXXX"); \
	trap 'rm -f "$$tmp"' EXIT; \
	install -m 755 build/$(DRIVER) "$$tmp"; \
	mv -fT "$$tmp" "$(DEST)/$(DRIVER)"

uninstall:
	rm -f "$(DEST)/$(DRIVER)"
	@rmdir --ignore-fail-on-non-empty "$(DEST)" 2>/dev/null || true

clean:
	rm -rf build

# Archive the committed sources only. No build output or browser profiles.
dist: | build
	git archive --format=tar.gz --prefix=chromium-vaapi-h264-fix-$(VERSION)/ \
	    -o build/chromium-vaapi-h264-fix-$(VERSION).tar.gz HEAD
