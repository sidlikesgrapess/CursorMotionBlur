CFLAGS ?= -O2
CFLAGS += -Wall -Wextra -std=c11 -D_GNU_SOURCE -I../common
B       = ../build
WP      = $(shell pkg-config --variable=pkgdatadir wayland-protocols)
XML     = $(WP)/stable/viewporter/viewporter.xml $(WP)/stable/xdg-shell/xdg-shell.xml $(WP)/staging/ext-idle-notify/ext-idle-notify-v1.xml \
          $(WP)/staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml $(WP)/unstable/xdg-output/xdg-output-unstable-v1.xml \
          $(wildcard *.xml)
PROTO   = $(patsubst %.xml,$(B)/%-protocol.o,$(notdir $(XML)))
HEADERS = $(patsubst %.xml,$(B)/%-client-protocol.h,$(notdir $(XML)))
X11     = x11 xi xfixes xrandr xcomposite xext xcb xcb-present
ENGINE  = $(B)/engine.o $(B)/render.o $(B)/overlay.o $(B)/desktop.o $(B)/loop.o $(PROTO)
vpath %.xml $(sort $(dir $(XML)))

all: $(B)/cursormotionblur $(B)/cursormotionblur-engine $(B)/cursormotionblur-engine-x11 $(B)/cursormotionblur-cursor $(B)/cursormotionblur-settings

$(B)/%-client-protocol.h: %.xml
	@mkdir -p $(B)
	wayland-scanner client-header $< $@
$(B)/%-protocol.o: %.xml
	@mkdir -p $(B)
	wayland-scanner private-code $< $(B)/$*-protocol.c
	$(CC) $(CFLAGS) -c $(B)/$*-protocol.c -o $@
$(B)/%.o: %.c app.h helper.h ../common/cmb.h $(HEADERS)
	$(CC) $(CFLAGS) -I$(B) $(shell pkg-config --cflags libdrm) -c $< -o $@

$(B)/cursormotionblur-engine: $(ENGINE) $(B)/cursor.o
	$(CC) $(LDFLAGS) $^ -o $@ $(shell pkg-config --libs wayland-client libdrm libsystemd) -lm
$(B)/cursormotionblur-engine-x11: $(B)/engine.o $(B)/render.o $(B)/loop.o $(B)/x11.o
	$(CC) $(LDFLAGS) $^ -o $@ $(shell pkg-config --libs $(X11)) -lm
$(B)/engine-fake: $(ENGINE) ../test/cursor_fake.c
	$(CC) $(CFLAGS) $^ -o $@ $(shell pkg-config --libs wayland-client libsystemd) -lm
$(B)/cursormotionblur-cursor: helper.c helper.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -fPIE -pie -fstack-protector-strong -Wl,-z,relro,-z,now $< -o $@ $(shell pkg-config --cflags --libs libdrm)
$(B)/cursormotionblur: main.c helper.h icon_pixmaps.h ../common/cmb.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) $< -o $@ $(shell pkg-config --cflags --libs libsystemd)
$(B)/cursormotionblur-settings: ui.c ../common/cmb.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) $< -o $@ $(shell pkg-config --cflags --libs gtk4)

clean:
	rm -rf $(B)
.PHONY: all clean
.SECONDARY:
