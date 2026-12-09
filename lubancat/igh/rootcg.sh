#!/bin/bash
# rootcg.sh <cmd...> : 把本进程移到 cgroup v2 根组再 exec 命令。
# 原因: 内核 CONFIG_RT_GROUP_SCHED=y + cgroup v2 cpu 控制器, ssh 会话所在的
# user.slice/session-N.scope 没有 RT 带宽, sched_setscheduler(SCHED_FIFO) 返回 EPERM。
# 仅影响本进程 (运行时), 不改任何持久配置。
echo $$ > /sys/fs/cgroup/cgroup.procs || exit 1
exec "$@"
