/*
 * esc_sim - software EtherCAT slave chain simulator (user space, AF_PACKET)
 *
 * Receives EtherCAT frames (EtherType 0x88A4) on one interface, passes every
 * datagram through a chain of N simulated ESCs in order (as a line topology:
 * port 0 = upstream, port 1 = downstream, last ESC closes port 1) and sends
 * the frame back with SOURCE_MAC[1] (bit 1 of byte 0, locally administered)
 * set, like a real ESC with DL control forwarding rule = 1.
 *
 * Intended use: inside a network namespace on one end of a veth pair
 *     ip netns exec ecsim ./esc_sim -i ecs0 -n 2
 * with the EtherCAT master on the other end (ecm0).
 *
 * Safety: refuses physical NICs unless -F is given and always refuses end0.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <getopt.h>
#include <poll.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <linux/if_packet.h>
#include <linux/if_ether.h>
#include "esc.h"

#define ETH_P_ECAT   0x88A4
#define MAX_SLAVES   64
#define MAX_DGRAMS   128

static volatile sig_atomic_t g_stop, g_dump;
static esc_t      *g_esc;
static esc_cfg_t   g_cfg;
static const char *g_ifname = NULL;

static struct {
    uint64_t rx, tx, tx_err, not_ecat_type, malformed, dgrams;
    uint64_t by_cmd[16];
    int64_t  proc_min, proc_max, proc_sum;     /* receive -> frame processed (ESC model only) */
    int64_t  send_min, send_max, send_sum;     /* duration of send() */
} st;

static void on_sig(int s)
{
    if (s == SIGUSR1) g_dump = 1;
    else g_stop = 1;
}

static void usage(const char *p)
{
    fprintf(stderr,
        "usage: %s -i <ifname> [options]\n"
        "  -i IF     interface (veth end inside a netns, e.g. ecs0)\n"
        "  -n N      number of simulated ESCs in the chain (default 2, max %d)\n"
        "  -v        per-datagram trace (-vv: + register level detail)\n"
        "  -q        quiet (no AL state change log)\n"
        "  -s SEC    print a statistics line every SEC seconds\n"
        "  -e US     SII EEPROM busy time per read/reload command in us (default 300)\n"
        "  -E US     SII EEPROM busy time per write command in us (default 1000)\n"
        "  -4        advertise 4-byte EEPROM reads (0x0502[6]=0) instead of 8\n"
        "  -W        disable process-data (SM) watchdog emulation in OP\n"
        "  -d NS     forwarding delay per ESC for the DC model (default 450 ns)\n"
        "  -l NS     link delay between ESCs for the DC model (default 10 ns)\n"
        "  -a ALIAS  station alias base written into SII word 4 (alias = base + pos; default 0 = none)\n"
        "  -L        set SII flag NotLRW (master must use LRD/LWR instead of LRW)\n"
        "  -M        strict mailbox check: INIT->PREOP needs SM0/SM1 configured even though the\n"
        "            SII advertises no mailbox protocol (IgH 1.6 then fails with AL code 0x0016)\n"
        "  -b        busy-poll the socket (lower latency, burns one CPU)\n"
        "  -p PRIO   SCHED_FIFO priority (default: normal scheduling)\n"
        "  -c CPU    pin to CPU\n"
        "  -F        allow a physical NIC (never end0)\n",
        p, MAX_SLAVES);
}

static int open_if(const char *ifname)
{
    struct sockaddr_ll sll;
    struct packet_mreq mr;
    int fd, ifindex, one = 1;

    ifindex = (int)if_nametoindex(ifname);
    if (!ifindex) { fprintf(stderr, "interface %s not found\n", ifname); return -1; }
    fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ECAT));
    if (fd < 0) { perror("socket(AF_PACKET)"); return -1; }
    memset(&sll, 0, sizeof(sll));
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_ECAT);
    sll.sll_ifindex = ifindex;
    if (bind(fd, (struct sockaddr *)&sll, sizeof(sll)) < 0) { perror("bind"); close(fd); return -1; }
#ifdef PACKET_IGNORE_OUTGOING
    setsockopt(fd, SOL_PACKET, PACKET_IGNORE_OUTGOING, &one, sizeof(one));
#endif
    (void)one;
    /* accept any destination MAC (ESCs process every EtherCAT frame) */
    memset(&mr, 0, sizeof(mr));
    mr.mr_ifindex = ifindex;
    mr.mr_type = PACKET_MR_PROMISC;
    if (setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mr, sizeof(mr)) < 0)
        perror("PACKET_ADD_MEMBERSHIP (promisc)");
    return fd;
}

static void hexdump_short(const uint8_t *p, unsigned n)
{
    unsigned m = n > 16 ? 16 : n;
    for (unsigned i = 0; i < m; i++) printf(" %02X", p[i]);
    if (n > m) printf(" ...");
}

static uint64_t g_frame_no;

static void process_frame(int fd, uint8_t *buf, int n, int64_t t_rx)
{
    int off = 12, nd = 0, nact = g_cfg.nslaves;
    uint16_t et, eh;
    unsigned flen, type;
    uint8_t *ec, *p, *end;
    dgram_t dg[MAX_DGRAMS];
    int64_t step = g_cfg.fwd_delay_ns + g_cfg.link_delay_ns, t_done;

    g_frame_no++;
    if (n < 14 + 2) return;
    et = (uint16_t)((buf[12] << 8) | buf[13]);
    if (et == 0x8100) {                          /* VLAN tag */
        off = 16;
        et = (uint16_t)((buf[16] << 8) | buf[17]);
    }
    if (et != ETH_P_ECAT) return;
    st.rx++;
    ec = buf + off + 2;
    end = buf + n;
    if (ec + 2 > end) { st.malformed++; return; }
    eh = (uint16_t)(ec[0] | (ec[1] << 8));
    flen = eh & 0x07FF;
    type = eh >> 12;
    if (type == 1) {
        if (ec + 2 + flen < end) end = ec + 2 + flen;    /* ignore padding */
        p = ec + 2;
        while (p + 12 <= end && nd < MAX_DGRAMS) {
            uint16_t lf = (uint16_t)(p[6] | (p[7] << 8));
            uint16_t dl = lf & 0x07FF;
            if (p + 10 + dl + 2 > end) { st.malformed++; break; }
            dg[nd].hdr = p;
            dg[nd].cmd = p[0];
            dg[nd].len = dl;
            dg[nd].data = p + 10;
            dg[nd].wkc = p + 10 + dl;
            dg[nd].adp_orig = (uint16_t)(p[2] | (p[3] << 8));
            dg[nd].ado_orig = (uint16_t)(p[4] | (p[5] << 8));
            dg[nd].wkc_orig = (uint16_t)(dg[nd].wkc[0] | (dg[nd].wkc[1] << 8));
            if (dg[nd].cmd < 16) st.by_cmd[dg[nd].cmd]++;
            nd++;
            p += 10 + dl + 2;
            if (!(lf & 0x8000)) break;           /* no more datagrams */
        }
        st.dgrams += (uint64_t)nd;

        /* line topology: frame stops at the first ESC whose port 1 is closed */
        for (int k = 0; k < g_cfg.nslaves - 1; k++)
            if (!esc_port1_open(&g_esc[k])) { nact = k + 1; break; }

        /* every ESC sees the whole frame before the next one does */
        for (int k = 0; k < nact; k++) {
            int64_t a = t_rx + g_cfg.link_delay_ns + (int64_t)k * step;
            int64_t r = a + 2 * (int64_t)(nact - 1 - k) * step;
            esc_frame_begin(&g_esc[k], a, r);
            for (int i = 0; i < nd; i++)
                esc_process_dgram(&g_esc[k], &dg[i]);
        }
        for (int k = 0; k < nact; k++)
            esc_frame_end(&g_esc[k], t_rx);
    } else {
        st.not_ecat_type++;                      /* other EtherCAT frame types: forwarded */
    }

    buf[6] |= 0x02;                              /* SOURCE_MAC[1]: locally administered */
    t_done = mono_ns();
    if (send(fd, buf, (size_t)n, 0) < 0) st.tx_err++;
    else st.tx++;
    {
        int64_t d = t_done - t_rx, ds = mono_ns() - t_done;
        if (st.proc_min == 0 || d < st.proc_min) st.proc_min = d;
        if (d > st.proc_max) st.proc_max = d;
        st.proc_sum += d;
        if (st.send_min == 0 || ds < st.send_min) st.send_min = ds;
        if (ds > st.send_max) st.send_max = ds;
        st.send_sum += ds;
    }

    if (g_cfg.verbose >= 1) {
        for (int i = 0; i < nd; i++) {
            uint16_t w = (uint16_t)(dg[i].wkc[0] | (dg[i].wkc[1] << 8));
            esc_log(NULL, "#%llu.%d idx=%02X %-4s adp=%04X ado=%04X len=%-4u wkc %u->%u data:",
                    (unsigned long long)g_frame_no, i, dg[i].hdr[1], ec_cmd_name(dg[i].cmd),
                    dg[i].adp_orig, dg[i].ado_orig, dg[i].len, dg[i].wkc_orig, w);
            hexdump_short(dg[i].data, dg[i].len);
            printf("\n");
        }
    }
}

static void print_stats(const char *tag)
{
    int64_t nf = (int64_t)(st.tx + st.tx_err);
    esc_log(NULL, "%s: frames rx %llu tx %llu (tx err %llu, other type %llu, malformed %llu), datagrams %llu, "
            "processing min/avg/max %lld/%lld/%lld ns, send() min/avg/max %lld/%lld/%lld ns\n", tag,
            (unsigned long long)st.rx, (unsigned long long)st.tx, (unsigned long long)st.tx_err,
            (unsigned long long)st.not_ecat_type, (unsigned long long)st.malformed,
            (unsigned long long)st.dgrams, (long long)st.proc_min,
            (long long)(nf ? st.proc_sum / nf : 0), (long long)st.proc_max,
            (long long)st.send_min, (long long)(nf ? st.send_sum / nf : 0), (long long)st.send_max);
}

static void dump_all(void)
{
    print_stats("stats");
    printf("    datagrams by command:");
    for (int c = 0; c < EC_CMD_MAX; c++)
        if (st.by_cmd[c]) printf(" %s=%llu", ec_cmd_name(c), (unsigned long long)st.by_cmd[c]);
    printf("\n");
    for (int k = 0; k < g_cfg.nslaves; k++) {
        esc_t *e = &g_esc[k];
        uint16_t al = (uint16_t)(e->mem[0x0130] | (e->mem[0x0131] << 8));
        uint16_t code = (uint16_t)(e->mem[0x0134] | (e->mem[0x0135] << 8));
        printf("    S%d: station 0x%04X AL %s%s code 0x%04X, dgrams %llu hits %llu, AL changes %llu, "
               "SII cmds %llu, WD expired %llu, counter %u, outputs %02X %02X %02X %02X\n",
               k + 1, e->mem[0x10] | (e->mem[0x11] << 8), al_state_name(al), (al & AL_ERR) ? "+ERR" : "",
               code, (unsigned long long)e->st_dgrams, (unsigned long long)e->st_hits,
               (unsigned long long)e->st_al_trans, (unsigned long long)e->st_eep_cmds,
               (unsigned long long)e->st_wd_expired, e->counter,
               e->applied_out[0], e->applied_out[1], e->applied_out[2], e->applied_out[3]);
    }
    fflush(stdout);
}

int main(int argc, char **argv)
{
    int opt, fd, busy = 0, prio = 0, cpu = -1, force = 0, stats_sec = 0;
    uint8_t buf[2048];
    struct sigaction sa;
    int64_t last_tick, last_stats;
    char path[300];
    struct stat sb;

    memset(&g_cfg, 0, sizeof(g_cfg));
    g_cfg.nslaves = 2;
    g_cfg.eep_8byte = 1;
    g_cfg.eep_read_ns = 300000;
    g_cfg.eep_write_ns = 1000000;
    g_cfg.watchdog = 1;
    g_cfg.fwd_delay_ns = 450;
    g_cfg.link_delay_ns = 10;
    g_cfg.vendor = 0x00000000;      /* test values: no real ETG vendor ID */
    g_cfg.product = 0x00EC5100;
    g_cfg.revision = 0x00010000;
    g_cfg.serial_base = 1;

    while ((opt = getopt(argc, argv, "i:n:vqs:e:E:4Wd:l:a:LMbp:c:Fh")) != -1) {
        switch (opt) {
        case 'i': g_ifname = optarg; break;
        case 'n': g_cfg.nslaves = atoi(optarg); break;
        case 'v': g_cfg.verbose++; break;
        case 'q': g_cfg.verbose = -1; break;
        case 's': stats_sec = atoi(optarg); break;
        case 'e': g_cfg.eep_read_ns = atoll(optarg) * 1000; break;
        case 'E': g_cfg.eep_write_ns = atoll(optarg) * 1000; break;
        case '4': g_cfg.eep_8byte = 0; break;
        case 'W': g_cfg.watchdog = 0; break;
        case 'd': g_cfg.fwd_delay_ns = atoll(optarg); break;
        case 'l': g_cfg.link_delay_ns = atoll(optarg); break;
        case 'a': g_cfg.alias_base = (uint16_t)strtoul(optarg, NULL, 0); break;
        case 'L': g_cfg.no_lrw = 1; break;
        case 'M': g_cfg.strict_mbx = 1; break;
        case 'b': busy = 1; break;
        case 'p': prio = atoi(optarg); break;
        case 'c': cpu = atoi(optarg); break;
        case 'F': force = 1; break;
        default: usage(argv[0]); return 1;
        }
    }
    if (!g_ifname || g_cfg.nslaves < 1 || g_cfg.nslaves > MAX_SLAVES) { usage(argv[0]); return 1; }

    /* --- safety: this tool must never talk on the shared LAN --- */
    if (strcmp(g_ifname, "end0") == 0) {
        fprintf(stderr, "refusing to run on end0 (shared LAN with a real ESC)\n");
        return 2;
    }
    snprintf(path, sizeof(path), "/sys/class/net/%s/device", g_ifname);
    if (lstat(path, &sb) == 0 && !force) {
        fprintf(stderr, "refusing: %s looks like a physical NIC (%s exists); use a veth in a netns, "
                "or -F if you really mean it\n", g_ifname, path);
        return 2;
    }

    setvbuf(stdout, NULL, _IOLBF, 0);
    esc_t0 = mono_ns();

    g_esc = calloc((size_t)g_cfg.nslaves, sizeof(esc_t));
    if (!g_esc) { perror("calloc"); return 1; }
    for (int k = 0; k < g_cfg.nslaves; k++)
        esc_init(&g_esc[k], k, g_cfg.nslaves, &g_cfg, esc_t0);

    fd = open_if(g_ifname);
    if (fd < 0) return 1;

    if (cpu >= 0) {
        cpu_set_t cs;
        CPU_ZERO(&cs);
        CPU_SET(cpu, &cs);
        if (sched_setaffinity(0, sizeof(cs), &cs) < 0) perror("sched_setaffinity");
    }
    if (prio > 0) {
        struct sched_param sp = { .sched_priority = prio };
        if (sched_setscheduler(0, SCHED_FIFO, &sp) < 0) perror("sched_setscheduler");
        if (mlockall(MCL_CURRENT | MCL_FUTURE) < 0) perror("mlockall");
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGUSR1, &sa, NULL);

    esc_log(NULL, "esc_sim: %d ESC(s) on %s, vendor 0x%08X product 0x%08X rev 0x%08X, SII %s-byte reads, "
            "EEPROM busy %lld/%lld us, watchdog %s, DC model %lld+%lld ns/hop%s%s%s\n",
            g_cfg.nslaves, g_ifname, g_cfg.vendor, g_cfg.product, g_cfg.revision,
            g_cfg.eep_8byte ? "8" : "4", (long long)(g_cfg.eep_read_ns / 1000),
            (long long)(g_cfg.eep_write_ns / 1000), g_cfg.watchdog ? "on" : "off",
            (long long)g_cfg.fwd_delay_ns, (long long)g_cfg.link_delay_ns,
            g_cfg.no_lrw ? ", NotLRW" : "", g_cfg.strict_mbx ? ", strict mailbox check" : "",
            busy ? ", busy-poll" : "");

    last_tick = last_stats = mono_ns();
    while (!g_stop) {
        int64_t now;
        if (!busy) {
            struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
            int r = poll(&pfd, 1, 2);
            if (r < 0 && errno != EINTR) { perror("poll"); break; }
        }
        for (;;) {
            struct sockaddr_ll from;
            socklen_t fl = sizeof(from);
            ssize_t n = recvfrom(fd, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
            if (n < 0) break;
            if (from.sll_pkttype == PACKET_OUTGOING) continue;
            process_frame(fd, buf, (int)n, mono_ns());
        }
        now = mono_ns();
        if (now - last_tick >= 1000000) {
            for (int k = 0; k < g_cfg.nslaves; k++) esc_tick(&g_esc[k], now);
            last_tick = now;
        }
        if (stats_sec > 0 && now - last_stats >= (int64_t)stats_sec * 1000000000LL) {
            print_stats("periodic");
            last_stats = now;
        }
        if (g_dump) { g_dump = 0; dump_all(); }
    }
    dump_all();
    close(fd);
    free(g_esc);
    return 0;
}
