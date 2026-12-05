# Host build of the portable Zigbee core + tests.  make -C test/host test
CC      ?= cc
# ASan hangs in some sandboxed macOS shells; enable it with: make SAN=address,undefined test
SAN     ?= undefined
CFLAGS  ?= -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=$(SAN) -fno-sanitize-recover=all
ZB      := ../../src/zigbee
SRC     := $(ZB)/zb_aes_soft.c $(ZB)/zb_crypto.c $(ZB)/zb_sec.c
VECTORS ?= ../../captures/vectors_real.txt

test_crypto: test_crypto.c $(SRC) ccm_vectors.h $(wildcard $(ZB)/*.h)
	$(CC) $(CFLAGS) -I$(ZB) -I. -o $@ test_crypto.c $(SRC)

test_mac: test_mac.c $(ZB)/zb_mac_frame.c $(ZB)/zb_mac_frame.h
	$(CC) $(CFLAGS) -I$(ZB) -o $@ test_mac.c $(ZB)/zb_mac_frame.c

STACK   := $(ZB)/zb_mac_frame.c $(ZB)/zb_mac.c $(ZB)/zb_nwk.c $(ZB)/zb_aps.c $(ZB)/zb_zdo.c $(ZB)/zb_zcl.c $(ZB)/zb_stack.c $(SRC)

EX      := ../../examples/temperature_sensor
DEV     := $(EX)/device.c

test_stack: test_stack.c fake_plat.c fake_plat.h $(STACK) $(DEV) $(wildcard $(ZB)/*.h)
	$(CC) $(CFLAGS) -I$(ZB) -I. -Istub -I$(EX) -o $@ test_stack.c fake_plat.c $(STACK) $(DEV)

# the same with the SmartThings humidity cluster
test_stack_st: test_stack.c fake_plat.c fake_plat.h $(STACK) $(DEV) $(wildcard $(ZB)/*.h)
	$(CC) $(CFLAGS) -DSMARTTHINGS_HUMIDITY -I$(ZB) -I. -Istub -I$(EX) -o $@ test_stack.c fake_plat.c $(STACK) $(DEV)

test: test_crypto test_mac test_stack test_stack_st
	./test_crypto $(VECTORS)
	./test_mac
	./test_stack
	./test_stack_st

clean:
	rm -rf test_crypto test_crypto.dSYM test_mac test_mac.dSYM test_stack test_stack.dSYM test_stack_st test_stack_st.dSYM

.PHONY: test clean
