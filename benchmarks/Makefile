OUT    ?= build
WLR    ?= /usr/share/wlr-protocols/unstable
CFLAGS ?= -O2 -Wall -Wextra
PKGS   = wayland-client xkbcommon

all: $(OUT)/wlprobe $(OUT)/launch

$(OUT):
	mkdir -p $@

define proto
$(OUT)/$(1).h: $(2) | $(OUT)
	wayland-scanner client-header $$< $$@
$(OUT)/$(1).c: $(2) | $(OUT)
	wayland-scanner private-code $$< $$@
endef
$(eval $(call proto,screencopy,$(WLR)/wlr-screencopy-unstable-v1.xml))
$(eval $(call proto,virtual-pointer,$(WLR)/wlr-virtual-pointer-unstable-v1.xml))
$(eval $(call proto,virtual-keyboard,protocols/virtual-keyboard-unstable-v1.xml))

P = screencopy virtual-pointer virtual-keyboard
$(OUT)/wlprobe: wlprobe.c $(P:%=$(OUT)/%.h) $(P:%=$(OUT)/%.c)
	$(CC) $(CFLAGS) -I$(OUT) $(shell pkg-config --cflags $(PKGS)) -o $@ wlprobe.c $(P:%=$(OUT)/%.c) $(shell pkg-config --libs $(PKGS))

$(OUT)/launch: launch.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -rf $(OUT)

.PHONY: all clean
