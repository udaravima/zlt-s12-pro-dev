# Mobile-line trunk: mobiled (next to the modem) and trunkd (next to Asterisk).
# Tests link every common/mobiled/trunkd module except main.c, so a new
# module + tests/test_<module>.c needs no Makefile change.
CC     ?= gcc
CFLAGS ?= -std=gnu11 -Wall -Wextra -O2
PYTHON ?= $(if $(wildcard .venv/bin/python),.venv/bin/python,python3)

INC       = -Icommon -Imobiled -Itrunkd -Itests
TESTFLAGS = -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
            -fno-sanitize-recover=undefined $(INC)

LIBSRC    = $(filter-out %/main.c,$(wildcard common/*.c mobiled/*.c trunkd/*.c))
TESTSRC   = $(wildcard tests/test_*.c)
TESTBINS  = $(patsubst tests/%.c,tests/bin/%,$(TESTSRC))

.PHONY: test mobiled trunkd clean modemaudio-host

# The integration tests (tests/mobiled_pty_test.py, tests/trunkd_ws_test.py)
# run tests/bin/mobiled and tests/bin/trunkd, the daemons built with the
# sanitizers.
test: $(TESTBINS) tests/bin/mobiled tests/bin/trunkd modemaudio-host
	@set -e; for t in $(TESTBINS); do echo "== $$t"; ./$$t; done; \
	for t in tests/*_test.py; do [ -e "$$t" ] || continue; echo "== $$t"; $(PYTHON) $$t; done; \
	for t in tests/*_test.sh; do [ -e "$$t" ] || continue; echo "== $$t"; sh $$t; done; \
	echo "ALL TESTS PASSED"

tests/bin/%: tests/%.c $(LIBSRC) $(wildcard common/*.h mobiled/*.h trunkd/*.h tests/t.h)
	@mkdir -p tests/bin
	gcc $(TESTFLAGS) -o $@ $< $(LIBSRC)

MOBILEDSRC = $(wildcard common/*.c mobiled/*.c)
MOBILEDHDR = $(wildcard common/*.h mobiled/*.h)

tests/bin/mobiled: $(MOBILEDSRC) $(MOBILEDHDR)
	@mkdir -p tests/bin
	gcc $(TESTFLAGS) -o $@ $(MOBILEDSRC)

TRUNKDSRC = $(wildcard common/*.c trunkd/*.c)
TRUNKDHDR = $(wildcard common/*.h trunkd/*.h)

tests/bin/trunkd: $(TRUNKDSRC) $(TRUNKDHDR)
	@mkdir -p tests/bin
	gcc $(TESTFLAGS) -o $@ $(TRUNKDSRC)

mobiled:
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -o build/mobiled $(MOBILEDSRC)

trunkd:
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -o build/trunkd $(TRUNKDSRC)

clean:
	rm -rf build tests/bin

# Host build of modemaudio for tests/modemaudio_fake_test.py. The pcm code is
# compiled in (tinyalsa sources) so one code path serves host and modem; only
# fake mode is exercised here. Needs: sh modemaudio/fetch-tinyalsa.sh
TA = modemaudio/tinyalsa
modemaudio-host: tests/bin/modemaudio

tests/bin/modemaudio: modemaudio/modemaudio.c modemaudio/dtmf.c modemaudio/stub.c
	@test -f $(TA)/include/tinyalsa/pcm.h || { echo "tinyalsa missing: run  sh trunk/modemaudio/fetch-tinyalsa.sh"; exit 1; }
	@mkdir -p tests/bin
	gcc -std=gnu11 -Wall -Wextra -O1 -g -I$(TA)/include -Imodemaudio -o $@ modemaudio/modemaudio.c modemaudio/dtmf.c \
	    $(TA)/src/pcm.c $(TA)/src/pcm_hw.c $(TA)/src/limits.c $(TA)/src/mixer.c $(TA)/src/mixer_hw.c modemaudio/stub.c -lm
