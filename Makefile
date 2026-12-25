CC      ?= cc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2
PREFIX  ?= /usr/local
AR      ?= ar
CFLAGS  += -Iinclude -DCAELIX_STDLIB_DIR=\"$(PREFIX)/share/caelix/stdlib\" -DCAELIX_SDK_DIR=\"$(PREFIX)/share/caelix\"
LDLIBS  += -lm -lpthread
LINKLIBS := -lm -lpthread

# HTTPS: TLS=auto (default) uses OpenSSL when its development files are installed; TLS=0 or TLS=1 force it.
TLS      ?= auto
TLS_INC  ?=
TLS_LIBS ?= -lssl -lcrypto
ifeq ($(TLS),auto)
  TLS := $(if $(shell $(CC) tools/tls_probe.c -o .tlsprobe $(TLS_INC) $(TLS_LIBS) 2>/dev/null && rm -f .tlsprobe && echo 1),1,0)
endif
ifeq ($(TLS),1)
  CFLAGS += -DCAELIX_TLS $(TLS_INC)
  LDLIBS += $(TLS_LIBS)
  LINKLIBS += $(TLS_LIBS)
endif
# libraries a compiled Caelix program is linked with (used by `caelix build`)
CFLAGS  += '-DCAELIX_LINK_LIBS="$(LINKLIBS)"'
ifneq ($(MAKECMDGOALS),clean)
  $(info Caelix build: HTTPS $(if $(filter 1,$(TLS)),ENABLED (OpenSSL),disabled - install OpenSSL then 'make clean && make' to enable))
endif
# An explicit list, not a wildcard: unzipping a new version over an old folder leaves removed files behind
# (for example src/interpreter.c, now src/runtime_glue.c), and compiling those breaks the build.
SRC     := $(addprefix src/,ast.c cgen.c compiler.c core.c database.c date.c dump.c edit.c error.c gc.c highlight.c http.c \
             ir.c iropt.c lexer.c lower.c main.c memory.c native.c network.c parser.c runtime.c runtime_glue.c sysutil.c vm.c)
STALE   := $(filter-out $(SRC),$(wildcard src/*.c))
ifneq ($(STALE),)
$(warning Ignoring leftover files from an older Caelix: $(STALE). Extract each release into a NEW empty folder, or run `make prune`.)
endif
OBJ     := $(SRC:.c=.o)
# libcaelix.a is the runtime every compiled program links against: everything except the command line and the compiler (compiler.c, cgen.c); the IR front end and the VM stay in it because `use` loads modules at run time
LIBOBJ  := $(filter-out src/main.o src/compiler.o src/cgen.o,$(OBJ))

all: caelix libcaelix.a

# The program itself is built with link-time optimisation (function calls get much faster). libcaelix.a is not: its
# objects must stay usable by a newer compiler. `make LTO=0` turns it off; a compiler without LTO falls back by itself.
LTO ?= 1
caelix: $(OBJ)
	@if [ "$(LTO)" = 1 ]; then echo "linking caelix with LTO"; $(CC) $(CFLAGS) -flto $(SRC) -o $@ $(LDLIBS) && exit 0; \
	  echo "LTO did not work with this compiler; linking without it"; fi; $(CC) $(OBJ) -o $@ $(LDLIBS)

libcaelix.a: $(LIBOBJ)
	rm -f $@
	$(AR) rcs $@ $(LIBOBJ)

src/%.o: src/%.c include/caelix.h
	$(CC) $(CFLAGS) -c $< -o $@

# `make manifest` (maintainers, before a release) records the files of this release; `make test` refuses others
manifest:
	sh tools/check_tree.sh --write

# moves leftovers of older releases into stale-files/ (nothing is deleted)
prune:
	sh tools/check_tree.sh --prune

test: caelix libcaelix.a
	sh tools/check_tree.sh
	sh tests/portability_test.sh
	sh tests/treewalk_test.sh
	sh tests/dump_test.sh
	sh tests/lexer_test.sh
	sh tests/parser_test.sh
	sh tests/lowerer_test.sh
	sh tests/cgen_test.sh
	sh tests/native_test.sh
	sh tests/pixels_test.sh
	sh tests/run_tests.sh
	CAELIX_GC_STRESS=1 sh tests/run_tests.sh
	sh tests/compile_test.sh
	CAELIX_GC_STRESS=1 sh tests/compile_test.sh
	sh tests/ir_test.sh
	sh tests/fuzz_test.sh
	sh tests/repl_test.sh
	sh tests/clxpm_test.sh
	sh tests/http_test.sh
	sh tests/https_test.sh
	sh tests/network_test.sh
	sh tests/date_tz_test.sh
	sh tests/highlight_test.sh
	sh tests/pty_test.sh
	sh tests/migrate_test.sh
	sh tests/pip_test.sh

install: caelix libcaelix.a
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/caelix/stdlib $(DESTDIR)$(PREFIX)/share/caelix/include $(DESTDIR)$(PREFIX)/share/caelix/lib
	cp include/caelix.h $(DESTDIR)$(PREFIX)/share/caelix/include/
	cp libcaelix.a $(DESTDIR)$(PREFIX)/share/caelix/lib/
	rm -f $(DESTDIR)$(PREFIX)/bin/caelix $(DESTDIR)$(PREFIX)/bin/clxpm
	cp caelix clxpm $(DESTDIR)$(PREFIX)/bin/
	chmod +x $(DESTDIR)$(PREFIX)/bin/clxpm
	cp stdlib/*.clx $(DESTDIR)$(PREFIX)/share/caelix/stdlib/
	mkdir -p $(DESTDIR)$(PREFIX)/share/caelix/compiler
	cp compiler/*.clx $(DESTDIR)$(PREFIX)/share/caelix/compiler/

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/caelix $(DESTDIR)$(PREFIX)/bin/clxpm
	rm -rf $(DESTDIR)$(PREFIX)/share/caelix

clean:
	rm -f $(OBJ) caelix libcaelix.a
	rm -rf build dist python/*.egg-info

.PHONY: all test clean install uninstall manifest prune
