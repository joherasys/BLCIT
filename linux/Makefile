# make          builds blcit
# make test     builds and runs the engine tests, 4 parts at a time (needs Python 3)
# make deb      builds blcit_VERSION_amd64.deb
VERSION = 1.0.0
CC ?= gcc
O ?= build
PKGS = gtk+-3.0 libcrypto
WARN = -Wall -Wextra -Wno-missing-field-initializers -Wno-sign-compare -Wno-misleading-indentation -Wno-unused-result -Wno-format -Wno-format-truncation -Wno-stringop-truncation
# short wchar_t: names are UTF-16 inside a vault, on every system
CFLAGS = -std=gnu11 -fms-extensions -fshort-wchar -O2 -g -fno-strict-aliasing -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE $(WARN) -Iwin -I. -I../src -DBLCIT_VERSION='"$(VERSION)"' $(shell pkg-config --cflags $(PKGS)) $(EXTRA)
LDFLAGS = -pie -Wl,-z,relro,-z,now -Wl,--as-needed $(EXTRA)
LIBS = $(shell pkg-config --libs $(PKGS)) -lpthread -lm
ENGINE = $(addprefix $(O)/,vault.o crypto.o qr.o core.o xlsx.o win.o crypt.o)
HEAD = $(wildcard win/*.h ../src/*.h *.h)
JOBS = 4
PARTS = basics fixes vault tables excel box limit merge convert tries crash1 crash2 crash3 crash4

$(O)/blcit: $(O)/main.o $(O)/views.o $(O)/grid.o $(ENGINE)
	$(CC) $(LDFLAGS) $^ -o $@ $(LIBS)
# ours first: ../src has a main.c and a grid.c for Windows
$(O)/%.o: %.c $(HEAD) | $(O)
	$(CC) $(CFLAGS) -c $< -o $@
$(O)/%.o: ../src/%.c $(HEAD) | $(O)
	$(CC) $(CFLAGS) -c $< -o $@
$(O)/test.o: ../tests/test.c $(HEAD) | $(O)
	$(CC) $(CFLAGS) -c $< -o $@
$(O)/test: $(O)/test.o $(ENGINE)
	$(CC) $(LDFLAGS) $^ -o $@ $(LIBS)
$(O)/cross.o: ../tests/cross.c $(HEAD) | $(O)
	$(CC) $(CFLAGS) -c $< -o $@
$(O)/cross: $(O)/cross.o $(ENGINE)
	$(CC) $(LDFLAGS) $^ -o $@ $(LIBS)
$(O):
	mkdir -p $(O)
test: $(O)/test
	rm -rf $(O)/t && python3 -I ../tests/make.py $(O)/t
	@cd $(O) && rm -f *.ok && printf '%s\n' $(PARTS) | xargs -P $(JOBS) -I% sh -c './test t % > %.log 2>&1 && touch %.ok'; \
	bad=0; for p in $(PARTS); do cat $$p.log; [ -f $$p.ok ] || { echo "$$p FAILED"; bad=1; }; done; [ $$bad = 0 ] && echo "All tests passed"
deb: $(O)/blcit
	sh deb.sh $(O) $(VERSION)
clean:
	rm -rf $(O)
.PHONY: test deb clean
