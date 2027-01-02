# make          builds blcit
# make test     builds and runs the engine tests, 4 parts at a time (needs Python 3)
# make deb      builds blcit_VERSION_amd64.deb
VERSION = 1.1.0
CC ?= gcc
O ?= build
PKGS = gtk+-3.0 libcrypto
WARN = -Wall -Wextra -Wno-missing-field-initializers -Wno-sign-compare -Wno-misleading-indentation -Wno-unused-result -Wno-format -Wno-format-truncation -Wno-stringop-truncation
# hidden: our inflate() must not take the place of zlib's inside the system's own libraries
# short wchar_t: names are UTF-16 inside a vault, on every system
CFLAGS = -std=gnu11 -fms-extensions -fshort-wchar -fvisibility=hidden -O2 -g -fno-strict-aliasing -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE $(WARN) -Iwin -I. -I../src -DBLCIT_VERSION='"$(VERSION)"' $(shell pkg-config --cflags $(PKGS)) $(EXTRA)
LDFLAGS = -pie -Wl,-z,relro,-z,now -Wl,--as-needed $(EXTRA)
LIBS = $(shell pkg-config --libs $(PKGS)) -lpthread -lm
ENGINE = $(addprefix $(O)/,vault.o crypto.o qr.o core.o xlsx.o json.o zip.o blackbox.o view.o win.o crypt.o)
# the locked-down helper of the Black Box, a program of its own
KID = $(addprefix $(O)/,kid.o gz.o json.o xlsx.o win.o crypt.o)
HEAD = $(wildcard win/*.h ../src/*.h *.h)
JOBS = 4
PARTS = basics fixes vault view tables excel archives box limit escape scanner blackbox torn0 torn1 torn2 torn3 torn4 deflate merge convert tries hurt1 hurt2 crash1 crash2 crash3 crash4

all: $(O)/blcit $(O)/blcit-box

$(O)/blcit-box: $(KID)
	$(CC) $(LDFLAGS) $^ -o $@ $(LIBS)
$(O)/blcit: $(O)/main.o $(O)/views.o $(O)/grid.o $(O)/inside.o $(ENGINE)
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
# these two take the helper's place in the tests
$(O)/liar.exe: ../tests/liar.c $(HEAD) $(O)/win.o
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(O)/win.o -o $@ $(LIBS)
$(O)/escape.exe: escape.c $(HEAD) $(O)/win.o
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(O)/win.o -o $@ $(LIBS)
$(O)/cross.o: ../tests/cross.c $(HEAD) | $(O)
	$(CC) $(CFLAGS) -c $< -o $@
$(O)/cross: $(O)/cross.o $(ENGINE)
	$(CC) $(LDFLAGS) $^ -o $@ $(LIBS)
$(O):
	mkdir -p $(O)
test: $(O)/test $(O)/blcit-box $(O)/liar.exe $(O)/escape.exe
	rm -rf $(O)/t && python3 -I ../tests/make.py $(O)/t
	@cd $(O) && rm -f *.ok && printf '%s\n' $(PARTS) | xargs -P $(JOBS) -I% sh -c './test t % > %.log 2>&1 && touch %.ok'; \
	bad=0; for p in $(PARTS); do cat $$p.log; [ -f $$p.ok ] || { echo "$$p FAILED"; bad=1; }; done; [ $$bad = 0 ] && python3 -I $(CURDIR)/../tests/make.py t check && echo "All tests passed"
deb: all
	sh deb.sh $(O) $(VERSION)
clean:
	rm -rf $(O)
.PHONY: all test deb clean
