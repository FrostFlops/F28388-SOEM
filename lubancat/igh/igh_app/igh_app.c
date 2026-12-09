/*
 * igh_app.c - 最小的 IgH EtherCAT master 用户态测试程序 (libethercat, IgH 1.6.14)
 *
 * 一个从站 (alias:position, vendor, product 由命令行给定),
 *   RxPDO (默认 0x1600, SM2, 输出): 默认两个 UINT16 0x7000:01 / 0x7000:02
 *   TxPDO (默认 0x1A00, SM3, 输入): 默认两个 UINT16 0x6000:01 / 0x6000:02
 * 1 ms (可配置) 周期任务, clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME),
 * 每秒打印一次 WKC / domain 状态 / master 状态 / 从站配置状态 / 输入输出 /
 * 唤醒延迟统计。可选 SCHED_FIFO + CPU 绑定, 可选 DC (AssignActivate)。
 *
 * 输出: out[0] = 周期计数 (截断到 entry 位宽), out[k] = 周期计数 + k。
 *
 * 交叉验证补充 (2026-12-09, 向后兼容, 默认行为不变):
 *   -n/--count N   配置 position .. position+N-1 共 N 个相同的从站 (同 vendor/product/PDO),
 *                  第 s 个从站的输出 = 周期计数 + k + 0x1000*s。
 *   --sim-check    针对 esc_sim 的数据检查: in[0] (Counter) 每个 WKC 完整的周期必须 +1,
 *                  in[1] (Echo Out1) 必须等于若干周期前写出的 out[0] (统计滞后周期数)。
 *
 * 用法见 usage() 或 README_igh.md。
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <ecrt.h>

#define MAX_ENTRIES 16
#define MAX_SLAVES 16
#define HIST 16
#define NSEC_PER_SEC 1000000000LL
#define TIMESPEC2NS(T) ((uint64_t)(T).tv_sec * NSEC_PER_SEC + (T).tv_nsec)

typedef struct {
    uint16_t index;
    uint8_t subindex;
    uint8_t bits;          /* 1, 8, 16, 32, 64 */
    unsigned int offset;   /* byte offset in domain */
    unsigned int bitpos;   /* bit position (only for 1-bit entries) */
} entry_t;

static struct {
    unsigned int master_idx;
    uint16_t alias, position;
    uint32_t vendor, product;
    int have_product;
    uint16_t rx_pdo, tx_pdo;
    uint8_t sm_out, sm_in;
    entry_t out[MAX_ENTRIES];
    unsigned int n_out;
    entry_t in[MAX_ENTRIES];
    unsigned int n_in;
    int no_pdo_config;
    uint32_t period_ns;
    double duration_s;
    int prio;
    int no_idle;
    int cpu;
    uint16_t dc_assign;
    int32_t dc_shift;
    unsigned int count;
    int sim_check;
} cfg = {
    .master_idx = 0,
    .alias = 0, .position = 0,
    .vendor = 0x00000000, .product = 0, .have_product = 0,
    .rx_pdo = 0x1600, .tx_pdo = 0x1A00,
    .sm_out = 2, .sm_in = 3,
    .n_out = 0, .n_in = 0,
    .no_pdo_config = 0,
    .period_ns = 1000000,
    .duration_s = 0.0,
    .prio = 0, .cpu = -1, .no_idle = 0,
    .dc_assign = 0, .dc_shift = 0,
    .count = 1, .sim_check = 0,
};

/* per-slave runtime data (--count) */
static entry_t sl_out[MAX_SLAVES][MAX_ENTRIES], sl_in[MAX_SLAVES][MAX_ENTRIES];
static ec_slave_config_t *sl_sc[MAX_SLAVES];
static ec_slave_config_state_t sl_ss[MAX_SLAVES], sl_ss_last[MAX_SLAVES];
/* --sim-check */
static uint64_t out0_hist[MAX_SLAVES][HIST];   /* out[0] written in cycle c at [c % HIST] */
static uint64_t chk_cycles[MAX_SLAVES], chk_cnt_err[MAX_SLAVES], chk_echo_err[MAX_SLAVES];
static uint64_t chk_lag[MAX_SLAVES][HIST];
static int chk_have_prev[MAX_SLAVES];
static uint64_t chk_prev_cnt[MAX_SLAVES];

static volatile sig_atomic_t run = 1;

static void on_signal(int sig)
{
    (void) sig;
    run = 0;
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "usage: %s --product <code> [options]\n"
        "  -p, --product <u32>     product code of the slave (required)\n"
        "  -V, --vendor <u32>      vendor id (default 0x00000000)\n"
        "  -a, --alias <u16>       alias (default 0)\n"
        "  -s, --position <u16>    ring position (default 0)\n"
        "  -m, --master <n>        master index (default 0)\n"
        "  -n, --count <n>         configure n identical slaves at position..position+n-1 (default 1, max %d)\n"
        "      --sim-check         check esc_sim data: in[0] counter +1/cycle, in[1] echo of out[0]\n"
        "      --rxpdo <idx>       RxPDO index (default 0x1600)\n"
        "      --txpdo <idx>       TxPDO index (default 0x1A00)\n"
        "      --sm-out <n>        output sync manager (default 2)\n"
        "      --sm-in <n>         input sync manager (default 3)\n"
        "  -o, --out <list>        RxPDO entries idx:sub[:bits],... (default 0x7000:1:16,0x7000:2:16)\n"
        "  -i, --in <list>         TxPDO entries idx:sub[:bits],... (default 0x6000:1:16,0x6000:2:16)\n"
        "      --no-out / --no-in  no output / input entries\n"
        "      --no-pdo-config     do not call ecrt_slave_config_pdos() (use SII/CoE mapping)\n"
        "  -t, --period-us <us>    cycle time in us (default 1000)\n"
        "  -d, --duration <s>      run time in s (default 0 = until SIGINT)\n"
        "  -P, --prio <1..99>      SCHED_FIFO priority (default: none, SCHED_OTHER)\n"
        "  -c, --cpu <n>           pin to CPU n\n"
        "      --dc <assign>       enable DC with AssignActivate word (e.g. 0x0300), SYNC0 = period\n"
        "      --dc-shift <ns>     SYNC0 shift (default 0)\n"
        "      --no-idle           hold /dev/cpu_dma_latency = 0 while running (blocks deep CPU idle)\n"
        "note: with CONFIG_RT_GROUP_SCHED + cgroup v2, SCHED_FIFO needs the process in the\n"
        "      root cgroup (see /root/ecat/rootcg.sh)\n",
        prog, MAX_SLAVES);
}

static unsigned long parse_ul(const char *s, const char *what)
{
    char *end;
    errno = 0;
    unsigned long v = strtoul(s, &end, 0);
    if (errno || end == s || *end) {
        fprintf(stderr, "invalid %s: '%s'\n", what, s);
        exit(2);
    }
    return v;
}

/* "0x7000:1:16,0x7000:2:16" */
static unsigned int parse_entries(const char *arg, entry_t *e, const char *what)
{
    char *buf = strdup(arg), *save = NULL, *tok;
    unsigned int n = 0;
    for (tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        unsigned long idx, sub, bits = 16;
        char *p1 = strchr(tok, ':');
        if (!p1) {
            fprintf(stderr, "invalid %s entry '%s' (need idx:sub[:bits])\n", what, tok);
            exit(2);
        }
        *p1++ = 0;
        char *p2 = strchr(p1, ':');
        if (p2) {
            *p2++ = 0;
            bits = parse_ul(p2, "bit length");
        }
        idx = parse_ul(tok, "entry index");
        sub = parse_ul(p1, "entry subindex");
        if (idx > 0xffff || sub > 0xff ||
            !(bits == 1 || bits == 8 || bits == 16 || bits == 32 || bits == 64)) {
            fprintf(stderr, "invalid %s entry 0x%lx:%lu:%lu\n", what, idx, sub, bits);
            exit(2);
        }
        if (n >= MAX_ENTRIES) {
            fprintf(stderr, "too many %s entries (max %d)\n", what, MAX_ENTRIES);
            exit(2);
        }
        e[n].index = idx;
        e[n].subindex = sub;
        e[n].bits = bits;
        n++;
    }
    free(buf);
    return n;
}

static uint64_t read_entry(const uint8_t *pd, const entry_t *e)
{
    const uint8_t *p = pd + e->offset;
    switch (e->bits) {
    case 1:  return EC_READ_BIT(p, e->bitpos);
    case 8:  return EC_READ_U8(p);
    case 16: return EC_READ_U16(p);
    case 32: return EC_READ_U32(p);
    default: return EC_READ_U64(p);
    }
}

static void write_entry(uint8_t *pd, const entry_t *e, uint64_t v)
{
    uint8_t *p = pd + e->offset;
    switch (e->bits) {
    case 1:  EC_WRITE_BIT(p, e->bitpos, v & 1); break;
    case 8:  EC_WRITE_U8(p, (uint8_t) v); break;
    case 16: EC_WRITE_U16(p, (uint16_t) v); break;
    case 32: EC_WRITE_U32(p, (uint32_t) v); break;
    default: EC_WRITE_U64(p, v); break;
    }
}

static const char *wc_state_str(ec_wc_state_t s)
{
    switch (s) {
    case EC_WC_ZERO:       return "ZERO";
    case EC_WC_INCOMPLETE: return "INCOMPLETE";
    case EC_WC_COMPLETE:   return "COMPLETE";
    default:               return "?";
    }
}

static int64_t ts_diff_ns(const struct timespec *a, const struct timespec *b)
{
    return (int64_t)(a->tv_sec - b->tv_sec) * NSEC_PER_SEC + (a->tv_nsec - b->tv_nsec);
}

static void ts_add_ns(struct timespec *t, uint64_t ns)
{
    t->tv_nsec += ns;
    while (t->tv_nsec >= NSEC_PER_SEC) {
        t->tv_nsec -= NSEC_PER_SEC;
        t->tv_sec++;
    }
}

int main(int argc, char **argv)
{
    enum { O_RXPDO = 1000, O_TXPDO, O_SMOUT, O_SMIN, O_NOOUT, O_NOIN,
           O_NOPDO, O_DC, O_DCSHIFT, O_NOIDLE, O_SIMCHECK };
    static const struct option opts[] = {
        { "product",       required_argument, 0, 'p' },
        { "vendor",        required_argument, 0, 'V' },
        { "alias",         required_argument, 0, 'a' },
        { "position",      required_argument, 0, 's' },
        { "master",        required_argument, 0, 'm' },
        { "count",         required_argument, 0, 'n' },
        { "sim-check",     no_argument,       0, O_SIMCHECK },
        { "rxpdo",         required_argument, 0, O_RXPDO },
        { "txpdo",         required_argument, 0, O_TXPDO },
        { "sm-out",        required_argument, 0, O_SMOUT },
        { "sm-in",         required_argument, 0, O_SMIN },
        { "out",           required_argument, 0, 'o' },
        { "in",            required_argument, 0, 'i' },
        { "no-out",        no_argument,       0, O_NOOUT },
        { "no-in",         no_argument,       0, O_NOIN },
        { "no-pdo-config", no_argument,       0, O_NOPDO },
        { "period-us",     required_argument, 0, 't' },
        { "duration",      required_argument, 0, 'd' },
        { "prio",          required_argument, 0, 'P' },
        { "cpu",           required_argument, 0, 'c' },
        { "dc",            required_argument, 0, O_DC },
        { "dc-shift",      required_argument, 0, O_DCSHIFT },
        { "no-idle",       no_argument,       0, O_NOIDLE },
        { "help",          no_argument,       0, 'h' },
        { 0, 0, 0, 0 }
    };
    int c, out_set = 0, in_set = 0;

    while ((c = getopt_long(argc, argv, "p:V:a:s:m:n:o:i:t:d:P:c:h", opts, NULL)) != -1) {
        switch (c) {
        case 'p': cfg.product = parse_ul(optarg, "product"); cfg.have_product = 1; break;
        case 'V': cfg.vendor = parse_ul(optarg, "vendor"); break;
        case 'a': cfg.alias = parse_ul(optarg, "alias"); break;
        case 's': cfg.position = parse_ul(optarg, "position"); break;
        case 'm': cfg.master_idx = parse_ul(optarg, "master"); break;
        case 'n': cfg.count = parse_ul(optarg, "count"); break;
        case O_SIMCHECK: cfg.sim_check = 1; break;
        case O_RXPDO: cfg.rx_pdo = parse_ul(optarg, "rxpdo"); break;
        case O_TXPDO: cfg.tx_pdo = parse_ul(optarg, "txpdo"); break;
        case O_SMOUT: cfg.sm_out = parse_ul(optarg, "sm-out"); break;
        case O_SMIN: cfg.sm_in = parse_ul(optarg, "sm-in"); break;
        case 'o': cfg.n_out = parse_entries(optarg, cfg.out, "out"); out_set = 1; break;
        case 'i': cfg.n_in = parse_entries(optarg, cfg.in, "in"); in_set = 1; break;
        case O_NOOUT: cfg.n_out = 0; out_set = 1; break;
        case O_NOIN: cfg.n_in = 0; in_set = 1; break;
        case O_NOPDO: cfg.no_pdo_config = 1; break;
        case 't': cfg.period_ns = parse_ul(optarg, "period") * 1000UL; break;
        case 'd': cfg.duration_s = atof(optarg); break;
        case 'P': cfg.prio = parse_ul(optarg, "prio"); break;
        case 'c': cfg.cpu = parse_ul(optarg, "cpu"); break;
        case O_DC: cfg.dc_assign = parse_ul(optarg, "dc assign"); break;
        case O_DCSHIFT: cfg.dc_shift = strtol(optarg, NULL, 0); break;
        case O_NOIDLE: cfg.no_idle = 1; break;
        case 'h':
        default:
            usage(argv[0]);
            return c == 'h' ? 0 : 2;
        }
    }
    if (!cfg.have_product) {
        usage(argv[0]);
        return 2;
    }
    if (!out_set)
        cfg.n_out = parse_entries("0x7000:1:16,0x7000:2:16", cfg.out, "out");
    if (!in_set)
        cfg.n_in = parse_entries("0x6000:1:16,0x6000:2:16", cfg.in, "in");
    if (cfg.count < 1 || cfg.count > MAX_SLAVES) {
        fprintf(stderr, "count must be 1..%d\n", MAX_SLAVES);
        return 2;
    }
    if (cfg.sim_check && (cfg.n_out < 1 || cfg.n_in < 2)) {
        fprintf(stderr, "--sim-check needs >= 1 output and >= 2 input entries\n");
        return 2;
    }
    if (cfg.period_ns < 100000 || cfg.period_ns > 1000000000) {
        fprintf(stderr, "period must be 100..1000000 us\n");
        return 2;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    if (mlockall(MCL_CURRENT | MCL_FUTURE) == -1)
        perror("mlockall (continuing)");

    /* PM QoS: 进程存活期间禁止深度 idle (RK3588 cpu-sleep 退出延迟 ~220 us) */
    int dma_fd = -1;
    if (cfg.no_idle) {
        int32_t zero = 0;
        dma_fd = open("/dev/cpu_dma_latency", O_RDWR);
        if (dma_fd < 0 || write(dma_fd, &zero, sizeof(zero)) != sizeof(zero))
            perror("/dev/cpu_dma_latency (continuing)");
    }

    printf("igh_app: libethercat ECRT %u.%u, master %u, slave %u:%u (count %u) vendor 0x%08x product 0x%08x\n",
           ECRT_VER_MAJOR, ECRT_VER_MINOR, cfg.master_idx, cfg.alias, cfg.position, cfg.count,
           cfg.vendor, cfg.product);

    ec_master_t *master = ecrt_request_master(cfg.master_idx);
    if (!master) {
        fprintf(stderr, "ecrt_request_master(%u) failed (module loaded? /dev/EtherCAT%u? root?)\n",
                cfg.master_idx, cfg.master_idx);
        return 1;
    }
    ec_domain_t *domain = ecrt_master_create_domain(master);
    if (!domain) {
        fprintf(stderr, "ecrt_master_create_domain failed\n");
        ecrt_release_master(master);
        return 1;
    }

    /* PDO 配置: SM_out <- RxPDO, SM_in <- TxPDO */
    ec_pdo_entry_info_t out_ei[MAX_ENTRIES], in_ei[MAX_ENTRIES];
    for (unsigned int k = 0; k < cfg.n_out; k++) {
        out_ei[k].index = cfg.out[k].index;
        out_ei[k].subindex = cfg.out[k].subindex;
        out_ei[k].bit_length = cfg.out[k].bits;
    }
    for (unsigned int k = 0; k < cfg.n_in; k++) {
        in_ei[k].index = cfg.in[k].index;
        in_ei[k].subindex = cfg.in[k].subindex;
        in_ei[k].bit_length = cfg.in[k].bits;
    }
    ec_pdo_info_t rx_pdo = { cfg.rx_pdo, cfg.n_out, out_ei };
    ec_pdo_info_t tx_pdo = { cfg.tx_pdo, cfg.n_in, in_ei };
    ec_sync_info_t syncs[3];
    unsigned int ns = 0;
    if (cfg.n_out) {
        syncs[ns].index = cfg.sm_out;
        syncs[ns].dir = EC_DIR_OUTPUT;
        syncs[ns].n_pdos = 1;
        syncs[ns].pdos = &rx_pdo;
        syncs[ns].watchdog_mode = EC_WD_DEFAULT;
        ns++;
    }
    if (cfg.n_in) {
        syncs[ns].index = cfg.sm_in;
        syncs[ns].dir = EC_DIR_INPUT;
        syncs[ns].n_pdos = 1;
        syncs[ns].pdos = &tx_pdo;
        syncs[ns].watchdog_mode = EC_WD_DEFAULT;
        ns++;
    }
    syncs[ns].index = 0xff;   /* EC_END terminator */

    for (unsigned int s = 0; s < cfg.count; s++) {
    ec_slave_config_t *sc = ecrt_master_slave_config(master, cfg.alias, cfg.position + s,
                                                     cfg.vendor, cfg.product);
    if (!sc) {
        fprintf(stderr, "ecrt_master_slave_config(%u:%u) failed\n", cfg.alias, cfg.position + s);
        ecrt_release_master(master);
        return 1;
    }
    sl_sc[s] = sc;
    memcpy(sl_out[s], cfg.out, sizeof(cfg.out));
    memcpy(sl_in[s], cfg.in, sizeof(cfg.in));

    if (!cfg.no_pdo_config && ns) {
        if (ecrt_slave_config_pdos(sc, EC_END, syncs)) {
            fprintf(stderr, "ecrt_slave_config_pdos failed\n");
            ecrt_release_master(master);
            return 1;
        }
    }

    for (unsigned int k = 0; k < cfg.n_out + cfg.n_in; k++) {
        entry_t *e = k < cfg.n_out ? &sl_out[s][k] : &sl_in[s][k - cfg.n_out];
        unsigned int bitpos = 0;
        int off = ecrt_slave_config_reg_pdo_entry(sc, e->index, e->subindex, domain, &bitpos);
        if (off < 0) {
            fprintf(stderr, "ecrt_slave_config_reg_pdo_entry(0x%04x:%02x) failed: %d\n",
                    e->index, e->subindex, off);
            ecrt_release_master(master);
            return 1;
        }
        if (e->bits != 1 && bitpos != 0) {
            fprintf(stderr, "entry 0x%04x:%02x is not byte aligned (bit %u)\n",
                    e->index, e->subindex, bitpos);
            ecrt_release_master(master);
            return 1;
        }
        e->offset = off;
        e->bitpos = bitpos;
        printf("  slave %u:%u %s 0x%04x:%02x %2u bit -> domain offset %u.%u\n", cfg.alias, cfg.position + s,
               k < cfg.n_out ? "out" : "in ", e->index, e->subindex, e->bits, e->offset, e->bitpos);
    }

    if (cfg.dc_assign) {
        if (ecrt_slave_config_dc(sc, cfg.dc_assign, cfg.period_ns, cfg.dc_shift, 0, 0)) {
            fprintf(stderr, "ecrt_slave_config_dc failed\n");
            ecrt_release_master(master);
            return 1;
        }
        printf("  DC: AssignActivate 0x%04x SYNC0 %u ns shift %d ns\n",
               cfg.dc_assign, cfg.period_ns, cfg.dc_shift);
    }
    }   /* for each slave */

    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    ecrt_master_application_time(master, TIMESPEC2NS(t0));

    if (ecrt_master_activate(master)) {
        fprintf(stderr, "ecrt_master_activate failed\n");
        ecrt_release_master(master);
        return 1;
    }
    uint8_t *pd = ecrt_domain_data(domain);
    if (!pd) {
        fprintf(stderr, "ecrt_domain_data returned NULL\n");
        ecrt_release_master(master);
        return 1;
    }
    printf("activated: domain size %zu bytes, period %u us%s\n",
           ecrt_domain_size(domain), cfg.period_ns / 1000,
           cfg.no_pdo_config ? " (no PDO config)" : "");

    /* 实时属性 (激活之后设置, 与 IgH 示例一致) */
    if (cfg.cpu >= 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(cfg.cpu, &set);
        if (sched_setaffinity(0, sizeof(set), &set))
            perror("sched_setaffinity (continuing)");
    }
    if (cfg.prio > 0) {
        struct sched_param sp = { .sched_priority = cfg.prio };
        if (sched_setscheduler(0, SCHED_FIFO, &sp))
            perror("sched_setscheduler SCHED_FIFO (continuing)");
    }

    struct timespec wake, now, start, end;
    clock_gettime(CLOCK_MONOTONIC, &wake);
    start = wake;
    uint64_t cycle = 0, cyc_in_sec = 0, total_overruns = 0;
    int64_t lat_max_total = 0, lat_sum_total = 0;
    int64_t lat_min = INT64_MAX, lat_max = 0, lat_sum = 0, exec_max = 0;
    unsigned int wkc_min = ~0u, wkc_max = 0, not_complete = 0, overruns = 0;
    ec_domain_state_t ds = {0}, ds_last = {0};
    ec_master_state_t ms = {0}, ms_last = {0};
    int first = 1;

    while (run) {
        ts_add_ns(&wake, cfg.period_ns);
        int r;
        do {
            r = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, NULL);
        } while (r == EINTR && run);
        if (!run)
            break;
        clock_gettime(CLOCK_MONOTONIC, &now);
        int64_t lat = ts_diff_ns(&now, &wake);
        if (lat < lat_min) lat_min = lat;
        if (lat > lat_max) lat_max = lat;
        if (lat > lat_max_total) lat_max_total = lat;
        lat_sum += lat;
        lat_sum_total += lat;
        if (lat > (int64_t) cfg.period_ns) {
            overruns++;
            total_overruns++;
        }

        ecrt_master_receive(master);
        ecrt_domain_process(domain);

        ecrt_domain_state(domain, &ds);
        ecrt_master_state(master, &ms);
        for (unsigned int s = 0; s < cfg.count; s++)
            ecrt_slave_config_state(sl_sc[s], &sl_ss[s]);
        if (ds.working_counter < wkc_min) wkc_min = ds.working_counter;
        if (ds.working_counter > wkc_max) wkc_max = ds.working_counter;
        if (ds.wc_state != EC_WC_COMPLETE) not_complete++;

        /* 状态变化立即打印 */
        if (first || ds.wc_state != ds_last.wc_state)
            printf("[%7.3f s] domain: WKC %u, %s\n", ts_diff_ns(&now, &start) / 1e9,
                   ds.working_counter, wc_state_str(ds.wc_state));
        if (first || ms.slaves_responding != ms_last.slaves_responding ||
            ms.al_states != ms_last.al_states || ms.link_up != ms_last.link_up)
            printf("[%7.3f s] master: %u slave(s) responding, AL states 0x%02x, link %s\n",
                   ts_diff_ns(&now, &start) / 1e9, ms.slaves_responding, ms.al_states,
                   ms.link_up ? "up" : "down");
        for (unsigned int s = 0; s < cfg.count; s++) {
            ec_slave_config_state_t *ss = &sl_ss[s], *sl = &sl_ss_last[s];
            if (first || ss->online != sl->online || ss->operational != sl->operational ||
                ss->al_state != sl->al_state)
                printf("[%7.3f s] slave %u:%u: %s, %s, AL state 0x%02x\n",
                       ts_diff_ns(&now, &start) / 1e9, cfg.alias, cfg.position + s,
                       ss->online ? "online" : "offline",
                       ss->operational ? "operational" : "not operational", ss->al_state);
            *sl = *ss;
        }
        ds_last = ds;
        ms_last = ms;
        first = 0;

        /* --sim-check: 只在 WKC 完整且从站 operational 的周期检查 */
        if (cfg.sim_check && ds.wc_state == EC_WC_COMPLETE) {
            for (unsigned int s = 0; s < cfg.count; s++) {
                const uint64_t m16 = 0xFFFF;
                uint64_t cnt, echo;
                if (!sl_ss[s].operational) {
                    chk_have_prev[s] = 0;
                    continue;
                }
                cnt = read_entry(pd, &sl_in[s][0]);
                echo = read_entry(pd, &sl_in[s][1]);
                chk_cycles[s]++;
                if (chk_have_prev[s] && ((cnt - chk_prev_cnt[s]) & m16) != 1)
                    chk_cnt_err[s]++;
                chk_prev_cnt[s] = cnt;
                chk_have_prev[s] = 1;
                if (cycle >= HIST) {
                    unsigned int lag;
                    for (lag = 1; lag < HIST; lag++)
                        if ((out0_hist[s][(cycle - lag) % HIST] & m16) == (echo & m16))
                            break;
                    if (lag < HIST)
                        chk_lag[s][lag]++;
                    else
                        chk_echo_err[s]++;
                }
            }
        } else if (cfg.sim_check) {
            for (unsigned int s = 0; s < cfg.count; s++)
                chk_have_prev[s] = 0;     /* 不完整的周期: 不检查, 计数器连续性重新开始 */
        }

        /* 输出 */
        for (unsigned int s = 0; s < cfg.count; s++) {
            for (unsigned int k = 0; k < cfg.n_out; k++)
                write_entry(pd, &sl_out[s][k], cycle + k + ((uint64_t) s << 12));
            out0_hist[s][cycle % HIST] = cycle + ((uint64_t) s << 12);
        }

        if (cfg.dc_assign) {
            ecrt_master_application_time(master, TIMESPEC2NS(wake));
            ecrt_master_sync_reference_clock_to(master, TIMESPEC2NS(now));
            ecrt_master_sync_slave_clocks(master);
        }

        ecrt_domain_queue(domain);
        ecrt_master_send(master);

        clock_gettime(CLOCK_MONOTONIC, &end);
        int64_t exec = ts_diff_ns(&end, &now);
        if (exec > exec_max) exec_max = exec;

        cycle++;
        cyc_in_sec++;
        if (cyc_in_sec * cfg.period_ns >= (uint64_t) NSEC_PER_SEC) {
            printf("[%7.3f s] cyc %" PRIu64 " WKC %u %s (min %u max %u, !COMPLETE %u) | "
                   "resp %u AL 0x%02x |",
                   ts_diff_ns(&now, &start) / 1e9, cycle, ds.working_counter,
                   wc_state_str(ds.wc_state), wkc_min, wkc_max, not_complete,
                   ms.slaves_responding, ms.al_states);
            for (unsigned int s = 0; s < cfg.count; s++) {
                printf(" s%u %s/%s AL 0x%02x in:", cfg.position + s,
                       sl_ss[s].online ? "on" : "off", sl_ss[s].operational ? "OP" : "-",
                       sl_ss[s].al_state);
                for (unsigned int k = 0; k < cfg.n_in; k++)
                    printf(" %04x:%02x=0x%" PRIx64, sl_in[s][k].index, sl_in[s][k].subindex,
                           read_entry(pd, &sl_in[s][k]));
                printf(" out:");
                for (unsigned int k = 0; k < cfg.n_out; k++)
                    printf(" 0x%" PRIx64, read_entry(pd, &sl_out[s][k]));
                printf(" |");
            }
            printf(" lat us min/avg/max %.1f/%.1f/%.1f exec max %.1f ovr %u\n",
                   lat_min / 1e3, (double) lat_sum / cyc_in_sec / 1e3, lat_max / 1e3,
                   exec_max / 1e3, overruns);
            fflush(stdout);
            cyc_in_sec = 0;
            lat_min = INT64_MAX;
            lat_max = lat_sum = exec_max = 0;
            wkc_min = ~0u;
            wkc_max = 0;
            not_complete = overruns = 0;
        }
        if (cfg.duration_s > 0 && ts_diff_ns(&now, &start) >= cfg.duration_s * 1e9)
            break;
    }

    printf("stopping after %" PRIu64 " cycles (%" PRIu64 " overruns), wakeup latency avg %.1f us"
           " max %.1f us, releasing master\n", cycle, total_overruns,
           cycle ? (double) lat_sum_total / cycle / 1e3 : 0.0, lat_max_total / 1e3);
    if (cfg.sim_check) {
        for (unsigned int s = 0; s < cfg.count; s++) {
            printf("sim-check slave %u:%u: %" PRIu64 " checked cycles, counter errors %" PRIu64
                   ", echo errors %" PRIu64 ", echo lag histogram (lag:cycles):", cfg.alias,
                   cfg.position + s, chk_cycles[s], chk_cnt_err[s], chk_echo_err[s]);
            for (unsigned int lag = 1; lag < HIST; lag++)
                if (chk_lag[s][lag])
                    printf(" %u:%" PRIu64, lag, chk_lag[s][lag]);
            printf("\n");
        }
    }
    ecrt_release_master(master);
    if (dma_fd >= 0)
        close(dma_fd);
    return 0;
}
