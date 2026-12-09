#!/bin/bash
# igh_unload.sh - 卸载 IgH 模块 (ec_generic 先, ec_master 后)
set -uo pipefail
if [ "$(id -u)" != 0 ]; then echo "need root" >&2; exit 1; fi
lsmod | grep -q '^ec_generic' && rmmod ec_generic
lsmod | grep -q '^ec_master' && rmmod ec_master
lsmod | grep -E '^ec_' || echo "ec_* modules unloaded"
dmesg | grep -E 'EtherCAT|ec_generic' | tail -n 5
