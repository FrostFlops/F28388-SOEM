# igh_app - IgH libethercat test application
# 使用 /opt/etherlab 下安装的 libethercat; 通过 rpath 找到 .so,
# 不需要改 /etc/ld.so.conf.
PREFIX  ?= /opt/etherlab
CC      ?= gcc
CFLAGS  ?= -O2 -g -Wall -Wextra
CPPFLAGS += -I$(PREFIX)/include
LDFLAGS += -L$(PREFIX)/lib -Wl,-rpath,$(PREFIX)/lib
LDLIBS  += -lethercat

all: igh_app

igh_app: igh_app.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $< $(LDFLAGS) $(LDLIBS)

clean:
	rm -f igh_app

.PHONY: all clean
