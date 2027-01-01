# CursorMotionBlur for Linux. `make` builds the programs into build/; `sudo make install` puts them under PREFIX (default
# /usr/local) and gives cursormotionblur-cursor its right; packages use PREFIX=/usr DESTDIR=... and set it themselves.
# `make dist` makes the release tarball.
PREFIX     ?= /usr/local
VERSION    := $(shell sed -n 's/^\#define CMB_VERSION "\(.*\)"/\1/p' common/cmb.h)
DIST       := CursorMotionBlur-$(VERSION)-linux-x86_64
PROGRAMS   := cursormotionblur cursormotionblur-engine cursormotionblur-engine-x11 cursormotionblur-cursor cursormotionblur-settings
APPFILE    := io.github.sidlikesgrapess.CursorMotionBlur.desktop

all:
	$(MAKE) -C app

# the engine and the tray find the other programs in their own folder: they stay together
install: all
	for p in $(PROGRAMS); do install -Dm755 build/$$p $(DESTDIR)$(PREFIX)/bin/$$p || exit 1; done
	install -Dm644 data/$(APPFILE) $(DESTDIR)$(PREFIX)/share/applications/$(APPFILE)
	sed 's|^Exec=.*|Exec=$(PREFIX)/bin/cursormotionblur-engine|' data/cursormotionblur-engine.desktop > build/cursormotionblur-engine.desktop
	install -Dm644 build/cursormotionblur-engine.desktop $(DESTDIR)$(PREFIX)/share/applications/cursormotionblur-engine.desktop
	for s in 16 22 24 32 48 64 128 256; do \
		install -Dm644 data/icons/hicolor/$${s}x$${s}/apps/cursormotionblur.png $(DESTDIR)$(PREFIX)/share/icons/hicolor/$${s}x$${s}/apps/cursormotionblur.png || exit 1; \
	done
	if [ -z "$(DESTDIR)" ]; then setcap cap_sys_admin+ep $(PREFIX)/bin/cursormotionblur-cursor; fi

uninstall:
	for p in $(PROGRAMS); do rm -f $(DESTDIR)$(PREFIX)/bin/$$p; done
	rm -rf $(DESTDIR)$(PREFIX)/lib/cursormotionblur
	rm -f $(DESTDIR)$(PREFIX)/share/applications/$(APPFILE) $(DESTDIR)$(PREFIX)/share/applications/cursormotionblur-engine.desktop
	rm -f $(DESTDIR)$(PREFIX)/share/icons/hicolor/*/apps/cursormotionblur.png

# The release: the programs plus install.sh/uninstall.sh, which put them under ~/.local. Build it on Ubuntu 24.04, so it
# runs on newer distros too. (Starting at log in is a switch in the settings window.)
dist: all
	rm -rf dist/$(DIST)
	$(MAKE) install PREFIX=/ DESTDIR=$(CURDIR)/dist/$(DIST)
	cp dist-files/install.sh dist-files/uninstall.sh dist-files/README.txt dist/$(DIST)/
	$(MAKE) -C ../gnome install DEST=$(CURDIR)/dist/$(DIST)/gnome
	tar -C dist -czf dist/$(DIST).tar.gz $(DIST)
	@echo "dist/$(DIST).tar.gz"

clean:
	$(MAKE) -C app clean
	rm -rf dist

.PHONY: all install uninstall dist clean
