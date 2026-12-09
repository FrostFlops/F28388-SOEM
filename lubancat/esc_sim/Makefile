# esc_sim - software EtherCAT slave chain simulator (no external dependencies)
CC      ?= gcc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Wshadow -Wno-unused-parameter
LDFLAGS ?=

OBJS = main.o esc.o sii.o

all: esc_sim

esc_sim: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS)

%.o: %.c esc.h
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f esc_sim $(OBJS)

.PHONY: all clean
