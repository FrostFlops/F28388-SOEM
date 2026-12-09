# sim_check - SOEM v2.0.1 based end-to-end checker for esc_sim (LubanCat)
SOEM    ?= /root/ecat/soem
SOEMB   ?= $(SOEM)/build
CC      ?= gcc
CFLAGS  ?= -O2 -g
CFLAGS  += -Wall -Wextra -Wno-unused-parameter \
           -I$(SOEM)/include -I$(SOEMB)/include -I$(SOEM)/osal -I$(SOEM)/osal/linux -I$(SOEM)/oshw/linux
LDLIBS  = $(SOEMB)/libsoem.a -lpthread -lrt

all: sim_check

sim_check: sim_check.c $(SOEMB)/libsoem.a
	$(CC) $(CFLAGS) -o $@ sim_check.c $(LDLIBS)

clean:
	rm -f sim_check

.PHONY: all clean
