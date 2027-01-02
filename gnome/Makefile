# CursorMotionBlur for GNOME Shell 46-51. `make zip` makes the extension's zip for a release; `make install` puts the extension in
# ~/.local/share/gnome-shell/extensions (log out and in, then turn it on in Extensions); `make check` runs the tests that need no
# GNOME (node and gcc); `make test` runs the ones in a hidden GNOME Shell, in the root that ../linux/test/make-root.sh makes (~/.cache/cmb-test/root, or CMB_GNOME_ROOT).
UUID    := cursormotionblur@sidlikesgrapess.github.io
VERSION := $(shell sed -n 's/.*"version-name": *"\(.*\)".*/\1/p' $(UUID)/metadata.json)
ZIP     := dist/CursorMotionBlur-$(VERSION)-gnome.zip
CODE    := metadata.json extension.js engine.js trail.js theme.js settings.js prefs.js
DEST    ?= $(HOME)/.local/share/gnome-shell/extensions
ENGINE  := ../linux/app/engine.c

zip:
	mkdir -p dist
	rm -f $(ZIP)
	cd $(UUID) && python3 -m zipfile -c ../$(ZIP) $(CODE) icons   # a file in a folder would lose the folder
	@echo $(ZIP)

install:
	rm -rf $(DEST)/$(UUID)
	mkdir -p $(DEST)/$(UUID)/icons
	cd $(UUID) && for f in $(CODE) icons/*.svg; do install -m644 $$f $(DEST)/$(UUID)/$$f; done

uninstall:
	rm -rf $(DEST)/$(UUID)

build/engine_ref: test/engine_ref.c $(ENGINE) ../linux/app/app.h ../linux/common/cmb.h
	mkdir -p build
	$(CC) -O2 -Wall -std=gnu11 test/engine_ref.c $(ENGINE) -o $@ -lm

build/drawn: test/drawn.c $(ENGINE) ../linux/app/render.c ../linux/app/app.h ../linux/common/cmb.h
	mkdir -p build
	$(CC) -O2 -Wall -std=gnu11 test/drawn.c $(ENGINE) ../linux/app/render.c -o $@ -lm

check: build/engine_ref
	build/engine_ref 1000 | node test/engine.mjs
	node test/extension.mjs

# `make -j4 test`: each part has a shell of its own
SCALES := 1 1.25 1.5 2
VISUAL := $(SCALES:%=visual-%) $(SCALES:%=client-%) themes
test: check functional $(VISUAL)

functional $(VISUAL): build/drawn cursorclient
functional:
	cd test && python3 -I functional.py
$(SCALES:%=visual-%): visual-%:
	cd test && python3 -I visual.py --scale $*
$(SCALES:%=client-%): client-%:
	cd test && python3 -I visual.py --client --scale $*
themes:
	cd test && python3 -I visual.py --themes --scale 2
cursorclient:
	$(MAKE) -C ../linux/test cursorclient

clean:
	rm -rf dist build test/out

.PHONY: zip install uninstall check test functional $(VISUAL) cursorclient clean
