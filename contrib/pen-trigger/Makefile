# Builds the side-button trigger and installs it for the current user.
PREFIX ?= $(HOME)/.local
UNITDIR ?= $(HOME)/.config/systemd/user
CFLAGS ?= -std=c11 -O2 -Wall -Wextra

omasnap-pen-trigger: omasnap-pen-trigger.c
	$(CC) $(CFLAGS) -o $@ $<

install: omasnap-pen-trigger
	install -Dm755 omasnap-pen-trigger $(PREFIX)/bin/omasnap-pen-trigger
	install -Dm644 omasnap-pen-trigger.service $(UNITDIR)/omasnap-pen-trigger.service

uninstall:
	rm -f $(PREFIX)/bin/omasnap-pen-trigger $(UNITDIR)/omasnap-pen-trigger.service

clean:
	rm -f omasnap-pen-trigger

.PHONY: install uninstall clean
