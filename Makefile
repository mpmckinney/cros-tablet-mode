CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
PKG_CFLAGS := $(shell pkg-config --cflags libevdev)
PKG_LIBS := $(shell pkg-config --libs libevdev)
BIN := cros-tablet-mode
PREFIX ?= /usr/local
UNITDIR ?= /etc/systemd/system

all: $(BIN)

$(BIN): cros-tablet-mode.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PKG_CFLAGS) $< $(LDFLAGS) -o $@ $(PKG_LIBS)

install: $(BIN)
	$(if $(DESTDIR),,systemctl stop cros-tablet-mode.service || true)
	install -Dm755 $(BIN) $(DESTDIR)$(PREFIX)/bin/$(BIN)
	install -d $(DESTDIR)$(UNITDIR)
	sed 's|@PREFIX@|$(PREFIX)|g' cros-tablet-mode.service.in > $(DESTDIR)$(UNITDIR)/cros-tablet-mode.service
	chmod 644 $(DESTDIR)$(UNITDIR)/cros-tablet-mode.service
	$(if $(DESTDIR),,systemctl daemon-reload)
	$(if $(DESTDIR),,systemctl enable cros-tablet-mode.service)
	$(if $(DESTDIR),,systemctl restart cros-tablet-mode.service)

uninstall:
	$(if $(DESTDIR),,systemctl disable --now cros-tablet-mode.service || true)
	rm -f $(DESTDIR)$(PREFIX)/bin/$(BIN) $(DESTDIR)$(UNITDIR)/cros-tablet-mode.service
	$(if $(DESTDIR),,systemctl daemon-reload)

clean:
	rm -f $(BIN)

.PHONY: all install uninstall clean
