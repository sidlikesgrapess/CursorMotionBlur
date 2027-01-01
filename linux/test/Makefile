# The tests: `make check` (engine, hiding, settings file, other desktops; nothing on screen), live.py (hidden Hyprland), sway.py (hidden Sway), ../build/test_helper (real
# session). The plain `make` builds the tools of live.py and the GNOME tests.
CFLAGS  = -O2 -Wall
WL      = `pkg-config --cflags --libs wayland-client`
XDG     = /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
VPTR    = protocols/wlr-virtual-pointer-unstable-v1
B       = ../build

all: reference vpointer cursorclient locker xdgv5.so upright.so idlev1.so

x11: vpointer x11tool $(B)/x11draw   # for x11.py

reference: reference.c
	$(CC) $(CFLAGS) $< -o $@ -lm

vpointer: vpointer.c $(VPTR)-protocol.c $(VPTR)-client-protocol.h $(B)/fake-input-protocol.c $(B)/fake-input-client-protocol.h
	$(CC) $(CFLAGS) -Iprotocols -I$(B) vpointer.c $(VPTR)-protocol.c $(B)/fake-input-protocol.c -o $@ -lm $(WL)
$(B)/fake-input-client-protocol.h: protocols/fake-input.xml
	@mkdir -p $(B)
	wayland-scanner client-header $< $@
$(B)/fake-input-protocol.c: protocols/fake-input.xml
	@mkdir -p $(B)
	wayland-scanner private-code $< $@

protocols/xdg-shell-client-protocol.h:
	wayland-scanner client-header $(XDG) $@
protocols/xdg-shell-protocol.c:
	wayland-scanner private-code $(XDG) $@

cursorclient: cursorclient.c protocols/xdg-shell-protocol.c protocols/xdg-shell-client-protocol.h
	$(CC) $(CFLAGS) -Iprotocols cursorclient.c protocols/xdg-shell-protocol.c -o $@ -lm $(WL)

LOCK    = /usr/share/wayland-protocols/staging/ext-session-lock/ext-session-lock-v1.xml
$(B)/ext-session-lock-v1-client-protocol.h: $(LOCK)
	@mkdir -p $(B)
	wayland-scanner client-header $< $@
$(B)/ext-session-lock-v1-protocol.c: $(LOCK)
	@mkdir -p $(B)
	wayland-scanner private-code $< $@
locker: locker.c $(B)/ext-session-lock-v1-protocol.c $(B)/ext-session-lock-v1-client-protocol.h
	$(CC) $(CFLAGS) -I$(B) locker.c $(B)/ext-session-lock-v1-protocol.c -o $@ $(WL)

xdgv5.so: xdgv5.c
	$(CC) $(CFLAGS) -shared -fPIC $< -o $@ -ldl $(WL)
upright.so idlev1.so: %.so: %.c
	$(CC) $(CFLAGS) -shared -fPIC $< -o $@ -ldl $(WL)

x11tool: x11tool.c
	$(CC) $(CFLAGS) $< -o $@ `pkg-config --cflags --libs x11 xcursor xtst xcomposite xdamage xfixes xrandr xrender xext` -lm

$(B)/x11draw: x11draw.c ../app/x11.c ../app/engine.c ../app/render.c ../app/app.h ../common/cmb.h
	$(CC) -O2 -Wall -std=gnu11 -D_GNU_SOURCE x11draw.c ../app/x11.c ../app/engine.c ../app/render.c -o $@ -lm `pkg-config --libs x11 xi xfixes xrandr xcomposite xext xcb xcb-present`

$(B)/test_engine: test_engine.c reference.c ../app/engine.c ../app/render.c ../app/app.h ../common/cmb.h
	@mkdir -p $(B)
	$(CC) -O2 -std=gnu11 test_engine.c ../app/engine.c ../app/render.c -o $@ -lm

$(B)/test_helper: test_helper.c ../app/cursor.c ../app/app.h ../app/helper.h ../common/cmb.h
	@mkdir -p $(B)
	$(CC) -O2 -Wall -std=gnu11 -D_GNU_SOURCE test_helper.c -o $@ `pkg-config --cflags --libs libdrm`

$(B)/test_settings: test_settings.c ../common/cmb.h
	@mkdir -p $(B)
	$(CC) -O1 -g -Wall -Wextra -std=gnu11 -fsanitize=address,undefined -fno-sanitize-recover test_settings.c -o $@

$(B)/helper_sim: helper_sim.c ../app/helper.c ../app/helper.h
	@mkdir -p $(B)
	$(CC) -O1 -g -Wall -Wno-unused-value -Wno-empty-body -std=gnu11 -D_GNU_SOURCE helper_sim.c -o $@ `pkg-config --cflags --libs libdrm`

$(B)/test_restore: test_restore.c ../app/cursor.c ../app/app.h ../app/helper.h ../common/cmb.h
	@mkdir -p $(B)
	$(CC) -O1 -g -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -fsanitize=address,undefined test_restore.c -o $@ `pkg-config --cflags --libs libdrm`

$(B)/engine-fake: FORCE
	$(MAKE) -C ../app $@
PROTOS  = $(patsubst %,$(B)/%-protocol.o,cosmic-toplevel-info-unstable-v1 ext-foreign-toplevel-list-v1 plasma-window-management wlr-foreign-toplevel-management-unstable-v1)
$(B)/test_desktop: test_desktop.c ../app/desktop.c ../app/app.h $(B)/engine-fake
	$(CC) -O1 -g -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -fsanitize=address,undefined -I$(B) test_desktop.c $(PROTOS) -o $@ `pkg-config --cflags --libs wayland-client wayland-server libsystemd`

OVERLAY = $(patsubst %,$(B)/%-protocol.o,ext-idle-notify-v1 viewporter wlr-layer-shell-unstable-v1 xdg-output-unstable-v1 xdg-shell)
$(B)/test_density: test_density.c ../app/overlay.c ../app/app.h $(B)/engine-fake
	$(CC) -O1 -g -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -fsanitize=address,undefined -I$(B) test_density.c $(B)/desktop.o $(OVERLAY) $(PROTOS) -o $@ `pkg-config --cflags --libs wayland-client libsystemd` -lm

$(B)/test_cards: test_cards.c ../app/cursor.c ../app/app.h ../app/helper.h ../common/cmb.h
	@mkdir -p $(B)
	$(CC) -O1 -g -Wall -Wextra -Wno-unused-value -Wno-empty-body -std=gnu11 -D_GNU_SOURCE -fsanitize=address,undefined test_cards.c -o $@ `pkg-config --cflags --libs libdrm`

check: $(B)/test_cards $(B)/test_engine $(B)/test_settings $(B)/test_restore $(B)/helper_sim $(B)/test_desktop $(B)/test_density
	$(B)/test_engine 200
	$(B)/test_restore $(B)/helper_sim
	$(B)/test_cards
	$(B)/test_settings
	$(B)/test_desktop $(B)/engine-fake
	$(B)/test_density

clean:
	rm -f reference vpointer cursorclient locker x11tool xdgv5.so upright.so idlev1.so protocols/xdg-shell-* $(B)/x11draw $(B)/test_engine $(B)/test_helper $(B)/test_settings $(B)/test_restore $(B)/helper_sim $(B)/test_desktop $(B)/test_density $(B)/test_cards

FORCE:
.PHONY: all x11 check clean FORCE
