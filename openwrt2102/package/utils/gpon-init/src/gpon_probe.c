/*
 * hg_gpon_probe - userspace bring-up probe for SD5116 GPON SerDes (HG8310)
 *
 * Replicates hi_bridge.ko:hi_kernel_dp_ponlink_init()/hi_kernel_dp_glb_serdes_wr()
 * from the vendor kernel (hi_bridge.ko, ARM Thumb-2), then allows raw peeks.
 *
 * Build: arm-linux-gnueabi-gcc -static -Os -s -o hg_gpon_probe hg_gpon_probe.c
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>

static int memfd = -1;
struct mapent { unsigned long page; volatile uint32_t *p; };
static struct mapent maps[64];
static int nmaps;

static volatile uint32_t *reg_page(unsigned long phys)
{
	unsigned long page = phys & ~0xfffUL;
	int i;
	for (i = 0; i < nmaps; i++)
		if (maps[i].page == page)
			return maps[i].p;
	if (nmaps >= 64) { fprintf(stderr, "too many pages\n"); exit(1); }
	void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, (off_t)page);
	if (p == MAP_FAILED) { perror("mmap"); exit(1); }
	maps[nmaps].page = page;
	maps[nmaps].p = (volatile uint32_t *)p;
	nmaps++;
	return (volatile uint32_t *)p;
}
static inline volatile uint32_t *R(unsigned long phys)
{
	return (volatile uint32_t *)((volatile char *)reg_page(phys) + (phys & 0xfff));
}

/* ---- SerDes tables from hi_bridge.ko .data+0x134 / +0x1c4 (36 entries) ---- */
static const uint8_t tbl0[36] = {
	0x50, 0x60, 0x00, 0x02, 0xbd, 0xa3, 0x88, 0x66, 0x23, 0x54, 0x80, 0x00,
	0x00, 0x10, 0x00, 0x00, 0x8a, 0xe2, 0x00, 0x00, 0x18, 0x25, 0x64, 0x86,
	0x74, 0x02, 0x08, 0x1e, 0x00, 0x00, 0x00, 0x0d, 0x85, 0x05, 0x00, 0x00
};
static const uint8_t tbl1[36] = {
	0x30, 0x00, 0x00, 0x02, 0xbd, 0xa0, 0x88, 0x66, 0x24, 0x54, 0x80, 0x00,
	0x00, 0x10, 0x00, 0x00, 0xaa, 0xa4, 0x00, 0x00, 0x18, 0x25, 0x64, 0x86,
	0x74, 0x02, 0x08, 0x1e, 0x00, 0x00, 0x00, 0x0d, 0x85, 0x05, 0x00, 0x00
};

#define SERDES_BASE 0x10110000UL

/*
 * SPI master at 0x10110000:
 *  +0x28 status: bit1 (0x2) = idle/ready, bit2 (0x4) = done, bit0 (0x1) = error,
 *                bit3 (0x8) = data pending (cleared by reading +0x60)
 *  +0x60 command/data: send  cmd = ((reg&0x7f)<<9) | val
 *                      read  cmd = (((reg&0x7f)<<1 | 1) << 8) | 0xff, then read +0x60 & 0xffff
 * The vendor bit3 wait-loop reads +0x60 every iteration; that read is what clears bit3,
 * so it must be part of the poll loop.
 */
static int serdes_xfer(uint32_t cmd, uint32_t *rd)
{
	volatile uint32_t *s = R(SERDES_BASE);
	uint32_t v = 0;
	int i, st;

	for (i = 0; i < 200000; i++) {
		if (s[0x28 / 4] & 0x2)
			break;
		usleep(10);
	}
	if (i == 200000) { fprintf(stderr, "spi: busy timeout status=%08x\n", s[0x28 / 4]); return -1; }

	s[0x60 / 4] = cmd;

	for (i = 0; i < 200000; i++) {
		st = s[0x28 / 4];
		v = s[0x60 / 4];
		if ((st & 0x4) && !(st & 0x1) && !(st & 0x8))
			break;
		usleep(10);
	}
	if (i == 200000) {
		fprintf(stderr, "spi: done timeout cmd=%05x status=%08x\n", cmd, s[0x28 / 4]);
		return -1;
	}
	if (rd)
		*rd = v & 0xffff;
	return 0;
}

static int serdes_wr(unsigned reg, uint32_t val)
{
	return serdes_xfer((((reg & 0x7f) << 1) << 8) | (val & 0xff), NULL);
}

static int serdes_rd(unsigned reg, uint32_t *val)
{
	return serdes_xfer(((((reg & 0x7f) << 1) | 1) << 8) | 0xff, val);
}

static uint32_t clk_div(uint32_t clk)
{
	uint64_t prod = (uint64_t)clk * 0x9c511f7fULL;
	uint32_t hi = (uint32_t)(prod >> 32);
	uint32_t t = clk - hi;
	uint32_t r2 = hi + (t >> 1);
	uint32_t q = r2 >> 22;
	if (q & 1)
		q++;
	return q;
}

static int cmd_serdes_init(int mode, uint32_t clk, int per_delay_us)
{
	volatile uint32_t *s = R(SERDES_BASE);
	volatile uint32_t *p7c = R(0x1010007c);
	volatile uint32_t *pa4 = R(0x101000a4);
	const uint8_t *tbl = mode ? tbl1 : tbl0;
	uint32_t v;
	int i;

	printf("serdes_init mode=%d clk=%u q=%u\n", mode, clk, clk_div(clk));

	v = s[0x2c / 4]; v &= ~0x3fu; s[0x2c / 4] = v;
	v = s[0x8 / 4];  v &= ~1u;    s[0x8 / 4] = v;

	v = s[0x14 / 4]; v = (v & 0xffff0000u) | clk_div(clk); s[0x14 / 4] = v;

	v = s[0];
	v &= ~((1u << 11) | (3u << 8) | (3u << 4));
	v |= 0xcfu;
	s[0] = v;

	*pa4 |= 0x20000u;
	*p7c |= 0x10000000u;  /* note: reads back 0 on this board (RO bit?) */

	v = s[0x10 / 4]; v = (v & 0xffff0000u) | 1u; s[0x10 / 4] = v;
	v = s[0x1c / 4]; v &= ~0xfu; s[0x1c / 4] = v; v = s[0x1c / 4]; v |= 0xfu; s[0x1c / 4] = v;
	v = s[0x18 / 4]; v &= ~0xfu; s[0x18 / 4] = v; v = s[0x18 / 4]; v |= 0xfu; s[0x18 / 4] = v;
	v = s[0x8 / 4];  v |= 1u;     s[0x8 / 4] = v;

	for (i = 0; i < 36; i++) {
		int rc = serdes_wr(i, tbl[i]);
		printf("  serdes[%2d] <= %02x %s\n", i, tbl[i], rc ? "FAIL" : "ok");
		if (rc)
			return -1;
		if (per_delay_us > 0)
			usleep(per_delay_us);
	}
	if (serdes_wr(27, 0x5e)) return -1;
	if (serdes_wr(22, 0x06)) return -1;

	printf("serdes_init done. s[0]=%08x s[8]=%08x s[10]=%08x s[14]=%08x s[18]=%08x s[1c]=%08x p7c=%08x pa4=%08x\n",
	       s[0], s[0x8 / 4], s[0x10 / 4], s[0x14 / 4], s[0x18 / 4], s[0x1c / 4], *p7c, *pa4);
	return 0;
}

static int cmd_rd(unsigned long phys, int n)
{
	int i;
	for (i = 0; i < n; i++) {
		unsigned long a = phys + 4UL * i;
		if ((i % 4) == 0)
			printf("%08lx:", a);
		printf(" %08x", *R(a));
		if ((i % 4) == 3 || i == n - 1)
			printf("\n");
	}
	return 0;
}

static int cmd_wr(unsigned long phys, uint32_t val)
{
	*R(phys) = val;
	printf("wr %08lx <= %08x (now %08x)\n", phys, val, *R(phys));
	return 0;
}

#define UGTC_SYS   0x14080000UL
#define UGTC_LINE  0x14090000UL
#define DGTC_SYS   0x140a0000UL
#define DGTC_LINE  0x140b0000UL
#define DGEM_SYS   0x140c0000UL
#define GPON_EXT   0x140d0000UL
#define EMAC_BASE  0x14100000UL
#define IPS_PON    0x14180000UL
#define EPS_PON    0x14200000UL
#define NNI_SDSIF  0x14280000UL
#define ITF_GLB    0x14000000UL
#define IOMUX_1490 0x14900000UL
#define DP_BASE    0x11000000UL

static inline void rmw(unsigned long pa, uint32_t clr, uint32_t set)
{
	volatile uint32_t *p = R(pa);
	uint32_t v = *p;
	uint32_t nv = (v & ~clr) | set;
	*p = nv;
	printf("  %08lx: %08x -> %08x\n", pa, v, *p);
}

/* hi_gpon_calls: dn_init / up_init / idle_burst_init / gpon_start register writes */
static int cmd_mac_init(void)
{
	printf("== dn_init\n");
	rmw(DGTC_SYS + 0x4, 0, 0x2);
	rmw(DGTC_SYS + 0x78, 3u << 12, 1u << 12);
	rmw(DGTC_SYS + 0xc8, 7u << 3, 6u << 3);
	rmw(DGTC_LINE + 0x74, 0xffff, 0xf8);

	printf("== up_init\n");
	rmw(UGTC_LINE + 0x1c, (0xffu << 0) | (0xfu << 12), (2u << 0) | (2u << 12));
	rmw(NNI_SDSIF + 4, 0xff, 0x49);
	rmw(EPS_PON + 0x10, 0xffffffff, 0xffff);
	rmw(GPON_EXT + 4, 0xffffffff, 0);
	rmw(UGTC_SYS + 0x24, 0, 1);
	rmw(UGTC_SYS + 0xe8, 0x7fu << 13, 0x3fu << 13);
	rmw(ITF_GLB + 0x130, 1, 2);            /* TX_DISABLE_POL */
	{
		volatile uint32_t *p = R(IOMUX_1490 + 0x200);
		uint32_t v = *p;
		*p = v & ~8u;
		printf("  %08lx: %08x -> %08x (bit3)\n", IOMUX_1490 + 0x200, v, *p);
		v = *p;
		*p = v & ~16u;
		printf("  %08lx: %08x -> %08x (bit4)\n", IOMUX_1490 + 0x200, v, *p);
	}

	printf("== idle_burst_init\n");
	rmw(UGTC_LINE + 0x1c, 1u << 24, 0);

	printf("== gpon_start\n");
	rmw(GPON_EXT + 0x7c, 0x10040, 0);
	rmw(UGTC_SYS + 0x20, 1 | (0xfu << 2), 2 | (3u << 2));
	{
		volatile uint32_t *p = R(GPON_EXT + 0x78);
		*p = 0x200;
		printf("  %08lx: -> %08x\n", GPON_EXT + 0x78, *p);
	}
	rmw(DGTC_SYS + 0x80, 0xffff0000, 0x30d4u << 16);
	rmw(GPON_EXT + 0x8c, 0, 0x438);
	{
		volatile uint32_t *p = R(EPS_PON + 0x144);
		*p = 1; printf("  %08lx: -> %08x\n", EPS_PON + 0x144, *p);
		*p = *R(EPS_PON + 0x144);
		R(EPS_PON + 0x150)[0] = 1; printf("  %08lx: -> %08x\n", EPS_PON + 0x150, *R(EPS_PON + 0x150));
		R(IPS_PON + 0x720)[0] = 1; printf("  %08lx: -> %08x\n", IPS_PON + 0x720, *R(IPS_PON + 0x720));
		R(IPS_PON + 0x724)[0] = 1; printf("  %08lx: -> %08x\n", IPS_PON + 0x724, *R(IPS_PON + 0x724));
	}
	rmw(UGTC_LINE + 0x5c, 0, 1);
	rmw(NNI_SDSIF + 0, 0, 8);
	rmw(UGTC_LINE + 0x5c, 2, 0);
	rmw(UGTC_LINE + 0x80, 0, 1);
	printf("mac_init done\n");
	return 0;
}

/* mimic hi_kernel_dp_gpon_sta_get(): dump the bits it reads */
static int cmd_sta(void)
{
	uint32_t dgl = *R(DGTC_LINE + 0x18);
	uint32_t dp  = *R(DP_BASE + 0x2004);
	uint32_t dgs = *R(DGTC_SYS + 0xa8);
	uint32_t dgm = *R(DGEM_SYS + 0x4c);
	uint32_t ge78 = *R(GPON_EXT + 0x78);
	uint32_t ge7c = *R(GPON_EXT + 0x7c);
	uint32_t ge8c = *R(GPON_EXT + 0x8c);

	printf("sta: DGTC_LINE[18]=%08x -> bit1=%u bit0=%u\n", dgl, (dgl >> 1) & 1, dgl & 1);
	printf("     DP+2004      =%08x -> bit0=%u bit1=%u\n", dp, dp & 1, (dp >> 1) & 1);
	printf("     DGTC_SYS[a8] =%08x -> bit10=%u\n", dgs, (dgs >> 10) & 1);
	printf("     DGEM_SYS[4c] =%08x -> bit0=%u\n", dgm, dgm & 1);
	printf("     GPON_EXT: [78]=%08x [7c]=%08x [8c]=%08x\n", ge78, ge7c, ge8c);
	printf("     UGTC_LINE[1c]=%08x [5c]=%08x [80]=%08x\n",
	       *R(UGTC_LINE + 0x1c), *R(UGTC_LINE + 0x5c), *R(UGTC_LINE + 0x80));
	printf("     UGTC_SYS[20]=%08x [24]=%08x [e8]=%08x\n",
	       *R(UGTC_SYS + 0x20), *R(UGTC_SYS + 0x24), *R(UGTC_SYS + 0xe8));
	printf("     DGTC_SYS[04]=%08x [78]=%08x [80]=%08x [c8]=%08x\n",
	       *R(DGTC_SYS + 4), *R(DGTC_SYS + 0x78), *R(DGTC_SYS + 0x80), *R(DGTC_SYS + 0xc8));
	printf("     PLOAM: DGTC_SYS[00]=%08x (rx_pending=bit0) UGTC_SYS[18]=%08x (tx_busy=bit0)\n",
	       *R(DGTC_SYS + 0), *R(UGTC_SYS + 0x18));
	return 0;
}

/*
 * PLOAM register interface, reconstructed from hi_gpon.ko:
 *   hi_kernel_dp_gpon_up_ploam_send()  (UGTC_SYS 0x14080000)
 *   hi_kernel_dp_gpon_dn_ploam_rx_process() (DGTC_SYS 0x140a0000, g_dp_spec >= 4)
 *
 * Upstream: 12-byte PLOAM msg is loaded into UGTC_SYS+0x08/+0x0c/+0x10 as three
 *   big-endian words; UGTC_SYS+0x14 bits[1:0] = mode (0 -> bit2 is set instead);
 *   UGTC_SYS+0x28 |= 1; UGTC_SYS+0x18 |= 1 starts the send.  bit0 of +0x18 is
 *   "tx in progress" and is what hi_kernel_dp_gpon_up_ploam_ready() reports.
 *   If it is still set when sending, the vendor code pulses +0x1c bit0 and
 *   clears +0x14 bit2 before loading a new message.
 * Downstream: DGTC_SYS+0x00 bit0 = message pending; the 12 bytes sit in
 *   DGTC_SYS+0x1c/+0x20/+0x24 (big-endian words); writing +0x00 back with
 *   bit0 cleared pops one message; up to 24 messages are drained per call.
 */
static uint32_t be_get(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void be_put(uint8_t *p, uint32_t v)
{
	p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static int ploam_rx_one(uint8_t m[12])
{
	volatile uint32_t *d = R(DGTC_SYS);
	uint32_t st = d[0];
	if (!(st & 1u))
		return 0;
	be_put(m + 0, d[0x1c / 4]);
	be_put(m + 4, d[0x20 / 4]);
	be_put(m + 8, d[0x24 / 4]);
	d[0] = st & ~1u;
	return 1;
}

static int ploam_tx(const uint8_t m[12], unsigned mode, int force)
{
	volatile uint32_t *s = R(UGTC_SYS);
	uint32_t v;
	if (mode > 3)
		return -1;
	if (s[0x18 / 4] & 1u) {
		if (!force)
			return -2;
		s[0x1c / 4] |= 1u;
		s[0x1c / 4] &= ~1u;
		s[0x14 / 4] &= ~4u;
	}
	v = s[0x14 / 4] & ~7u;
	v |= (mode == 0) ? 4u : mode;
	s[0x14 / 4] = v;
	s[0x28 / 4] |= 1u;
	s[0x08 / 4] = be_get(m + 0);
	s[0x0c / 4] = be_get(m + 4);
	s[0x10 / 4] = be_get(m + 8);
	s[0x18 / 4] |= 1u;
	return 0;
}

static int ploam_reset(void)
{
	volatile uint32_t *s = R(UGTC_SYS);
	s[0x1c / 4] |= 1u;
	s[0x1c / 4] &= ~1u;
	s[0x14 / 4] &= ~4u;
	return 0;
}

static int hex2bin(const char *s, uint8_t *out, int max)
{
	int n = 0;
	while (*s && n < max) {
		while (*s == ' ' || *s == ':' || *s == '-')
			s++;
		if (!*s || !s[1])
			break;
		char b[3] = { s[0], s[1], 0 };
		char *end;
		unsigned long v = strtoul(b, &end, 16);
		if (*end)
			return -1;
		out[n++] = (uint8_t)v;
		s += 2;
	}
	return n;
}

static int cmd_ploam(int argc, char **argv)
{
	if (argc >= 3 && !strcmp(argv[2], "rx")) {
		int max = argc >= 4 ? atoi(argv[3]) : 24, n = 0;
		uint8_t m[12];
		while (n < max && ploam_rx_one(m)) {
			printf("rx[%d]: ", n);
			for (int i = 0; i < 12; i++)
				printf("%02x", m[i]);
			printf("\n");
			n++;
		}
		printf("ploam rx: %d message(s), DGTC_SYS[0]=%08x\n", n, *R(DGTC_SYS + 0));
		return 0;
	}
	if (argc >= 4 && !strcmp(argv[2], "tx")) {
		uint8_t m[12];
		memset(m, 0, sizeof(m));
		if (hex2bin(argv[3], m, 12) != 12) {
			fprintf(stderr, "ploam tx needs exactly 12 bytes (24 hex digits)\n");
			return 1;
		}
		unsigned mode = argc >= 5 ? (unsigned)strtoul(argv[4], NULL, 0) : 0;
		int force = argc >= 6 ? atoi(argv[5]) : 0;
		int rc = ploam_tx(m, mode, force);
		printf("ploam tx: rc=%d mode=%u force=%d UGTC_SYS[14]=%08x [18]=%08x\n",
		       rc, mode, force, *R(UGTC_SYS + 0x14), *R(UGTC_SYS + 0x18));
		return rc ? 1 : 0;
	}
	if (argc >= 3 && !strcmp(argv[2], "reset")) {
		ploam_reset();
		printf("ploam reset: UGTC_SYS[14]=%08x [18]=%08x\n",
		       *R(UGTC_SYS + 0x14), *R(UGTC_SYS + 0x18));
		return 0;
	}
	if (argc >= 3 && !strcmp(argv[2], "mon")) {
		double secs = argc >= 4 ? atof(argv[3]) : 5.0;
		uint8_t m[12];
		int loops = (int)(secs * 10), i;
		uint32_t last_dgl = *R(DGTC_LINE + 0x18);
		printf("ploam mon %.1fs: DGTC_LINE[18]=%08x tx_busy=%u\n",
		       secs, last_dgl, *R(UGTC_SYS + 0x18) & 1);
		for (i = 0; i < loops; i++) {
			while (ploam_rx_one(m)) {
				printf("[%5.1fs] rx: ", i / 10.0);
				for (int k = 0; k < 12; k++)
					printf("%02x", m[k]);
				printf("\n");
				fflush(stdout);
			}
			uint32_t dgl = *R(DGTC_LINE + 0x18);
			if (dgl != last_dgl) {
				printf("[%5.1fs] DGTC_LINE[18] %08x -> %08x\n", i / 10.0, last_dgl, dgl);
				last_dgl = dgl;
				fflush(stdout);
			}
			usleep(100000);
		}
		printf("ploam mon done: DGTC_LINE[18]=%08x DGTC_SYS[0]=%08x\n",
		       *R(DGTC_LINE + 0x18), *R(DGTC_SYS + 0));
		return 0;
	}
	fprintf(stderr, "usage: ploam rx [n] | tx <24hex> [mode] [force] | reset | mon [sec]\n");
	return 1;
}

/*
 * ============================================================================
 * GPON upstream attribute ("up_attr") emulation + PLOAM registration state
 * machine, ported from the vendor modules:
 *   hi_gpon.ko            : hi_kernel_dp_gpon_up_attr_get/set, up_eqd_update
 *   hw_soc_sd5115_basic.ko: hw_sd5115_ploam_* (shim: get/attr+=xx/set)
 *   hw_module_ploam.ko    : GONT_RegStateProc* state machine, message builders
 *
 * SD5116 uses the g_dp_spec >= 4 code paths of hi_kernel_dp_gpon_up_attr_set.
 *
 * up_attr block layout (0x4c bytes, word index = byte/4):
 *   0x00..0x13  plou        upstream overhead (UGTC_LINE+0x28..0x38)
 *   0x14        ONU-ID      UGTC_SYS+0x04 low 8
 *   0x18        ?           UGTC_SYS+0x34 bits 2..4
 *   0x1c,0x20   ?           UGTC_LINE+0x10 / UGTC_LINE+0x00 low 16
 *   0x24        ?           NNI_SDSIF+0x04 low 8
 *   0x28        eqd mode    1 -> take the direct "ranging" EQD path
 *   0x2c        pre-eqd    UGTC_LINE+0x04 low 16 (0 during ranging)
 *   0x30        EqD         (hi<<3)|lo
 *   0x34,0x38   tx ctrl     UGTC_LINE+0x4c bit0 / NNI_SDSIF+0 bit0 / TX_DISABLE_POL bits0,1
 *   0x3c        tx mode     UGTC_LINE+0x1c bits 9..11  (0 normal, 1, 2 off)
 *   0x40        tx valid    UGTC_LINE+0x1c bits 12..15
 *   0x44        ?           GPON_EXT+0x04 low 8 (8 -> 0x80)
 *   0x48        ?           GPON_EXT+0x00 bits 15..26
 */
#define ITF_GLB_BASE    0x14000000UL
#define NNI_SDSIF_BASE  0x14280000UL
#define IOMUX_1490_BASE 0x14900000UL
#define TX_DISABLE_POL_PA (ITF_GLB_BASE + 0x130)

struct upattr { uint32_t w[19]; };
/* shadow of hi_gpon.ko g_st_dp_gpon_up_record fields not readable from hw */
static uint32_t uprec_10, uprec_14, uprec_38;

static void up_attr_get(struct upattr *a)
{
	uint32_t m, gp;
	memset(a, 0, sizeof(*a));
	a->w[0x14/4] = *R(UGTC_SYS + 0x04) & 0xff;
	a->w[0x18/4] = (*R(UGTC_SYS + 0x34) >> 2) & 7;
	a->w[0x40/4] = uprec_10;
	a->w[0x24/4] = uprec_14;
	m = (*R(UGTC_LINE + 0x1c) >> 8) & 0xff;
	a->w[0x3c/4] = !(m & 2) ? 2 : ((m & 4) ? 1 : 0);
	a->w[0x34/4] = *R(UGTC_LINE + 0x4c) & 1;
	a->w[0x38/4] = (*R(TX_DISABLE_POL_PA) >> 1) & 1;
	a->w[0x1c/4] = *R(UGTC_LINE + 0x10) & 0xffff;
	a->w[0x20/4] = *R(UGTC_LINE + 0x00) & 0xffff;
	a->w[0x2c/4] = *R(UGTC_LINE + 0x04) & 0xffff;
	a->w[0x30/4] = uprec_38;
	a->w[0] = *R(UGTC_LINE + 0x28) & 0xff;
	a->w[1] = *R(UGTC_LINE + 0x2c) & 0xff;
	a->w[2] = *R(UGTC_LINE + 0x30) & 0xff;
	a->w[3] = *R(UGTC_LINE + 0x34) & 0xff;
	a->w[4] = *R(UGTC_LINE + 0x38) & 0xffffff;
	gp = *R(GPON_EXT + 0x04) & 0xff;
	a->w[0x44/4] = (gp == 0x80) ? 8 : gp;
	a->w[0x48/4] = (*R(GPON_EXT + 0x00) >> 15) & 0xfff;
}

static void up_attr_set(const struct upattr *a)
{
	uint32_t v, mode, eqd, unit, val, a44;

	/* UGTC_SYS: ONU-ID, bits 2..4 of +0x34 */
	v = *R(UGTC_SYS + 0x04);
	*R(UGTC_SYS + 0x04) = (v & ~0xffu) | (a->w[0x14/4] & 0xff);
	v = *R(UGTC_SYS + 0x34);
	*R(UGTC_SYS + 0x34) = (v & ~(7u << 2)) | ((a->w[0x18/4] & 7) << 2);

	/* tx mode -> UGTC_LINE+0x1c bits 9..11, UGTC_LINE+0x48 bit0 */
	mode = a->w[0x3c/4];
	v = *R(UGTC_LINE + 0x1c);
	{
		uint32_t t = *R(UGTC_LINE + 0x48);
		if (mode == 2) {
			*R(IOMUX_1490_BASE + 0x200) |= 0x20u;
			v = (v & ~0x200u) | 0xc00u;
			t &= ~1u;
		} else if (mode == 1) {
			v = (v | 0x600u) & ~0x800u;
			t |= 1u;
			*R(IOMUX_1490_BASE + 0x200) &= ~0x20u;
		} else {
			v = ((v | 0x200u) & ~0x400u) | 0x800u;
			t |= 1u;
			*R(IOMUX_1490_BASE + 0x200) &= ~0x20u;
		}
		*R(UGTC_LINE + 0x1c) = v;
		*R(UGTC_LINE + 0x48) = t;
	}

	/* EqD (attr 0x30) */
	eqd  = a->w[0x30/4];
	unit = eqd & 7;
	val  = eqd >> 3;
	uprec_38 = eqd;
	/* UGTC_LINE+0x1c bits 12..15 <- attr 0x40 */
	v = *R(UGTC_LINE + 0x1c);
	v = (v & ~(0xfu << 12)) | ((a->w[0x40/4] & 0xf) << 12);
	*R(UGTC_LINE + 0x1c) = v;
	uprec_10 = a->w[0x40/4];
	/* NNI_SDSIF+0x04 low 8 <- attr 0x24 */
	v = *R(NNI_SDSIF_BASE + 0x04);
	*R(NNI_SDSIF_BASE + 0x04) = (v & ~0xffu) | (a->w[0x24/4] & 0xff);
	uprec_14 = a->w[0x24/4];
	/* UGTC_LINE+0x0c bits 0..2 <- eqd unit */
	v = *R(UGTC_LINE + 0x0c);
	*R(UGTC_LINE + 0x0c) = (v & ~7u) | unit;
	/* UGTC_LINE+0x18 = unit << 29 (whole word; bit2 is the trigger, self clearing) */
	*R(UGTC_LINE + 0x18) = unit << 29;

	/* EqD hi -> UGTC_LINE+0x08 ; pre-eqd/attr 0x1c/0x20 -> low16 of +4,+0x10,+0 */
	if (*R(UGTC_LINE + 0x08) != val ||
	    (*R(UGTC_LINE + 0x04) & 0xffff) != (a->w[0x2c/4] & 0xffff) ||
	    (*R(UGTC_LINE + 0x10) & 0xffff) != (a->w[0x1c/4] & 0xffff) ||
	    (*R(UGTC_LINE + 0x00) & 0xffff) != (a->w[0x20/4] & 0xffff)) {
		*R(UGTC_LINE + 0x08) = val;
		v = *R(UGTC_LINE + 0x04);
		*R(UGTC_LINE + 0x04) = (v & ~0xffffu) | (a->w[0x2c/4] & 0xffff);
		v = *R(UGTC_LINE + 0x10);
		*R(UGTC_LINE + 0x10) = (v & ~0xffffu) | (a->w[0x1c/4] & 0xffff);
		v = *R(UGTC_LINE + 0x00);
		*R(UGTC_LINE + 0x00) = (v & ~0xffffu) | (a->w[0x20/4] & 0xffff);
	}

	/* upstream overhead (plou) -> UGTC_LINE+0x28,0x2c,0x30,0x34 low8, +0x38 low24 */
	v = *R(UGTC_LINE + 0x28); *R(UGTC_LINE + 0x28) = (v & ~0xffu)      | (a->w[0] & 0xff);
	v = *R(UGTC_LINE + 0x2c); *R(UGTC_LINE + 0x2c) = (v & ~0xffu)      | (a->w[1] & 0xff);
	v = *R(UGTC_LINE + 0x30); *R(UGTC_LINE + 0x30) = (v & ~0xffu)      | (a->w[2] & 0xff);
	v = *R(UGTC_LINE + 0x34); *R(UGTC_LINE + 0x34) = (v & ~0xffu)      | (a->w[3] & 0xff);
	v = *R(UGTC_LINE + 0x38); *R(UGTC_LINE + 0x38) = (v & ~0xffffffu)  | (a->w[4] & 0xffffff);

	/* GPON_EXT+4 low8 <- attr 0x44 (8 is written as 0x80) */
	a44 = a->w[0x44/4];
	if (a44 == 8)
		a44 = 0x80;
	v = *R(GPON_EXT + 0x04);
	*R(GPON_EXT + 0x04) = (v & ~0xffu) | (a44 & 0xff);
	v = *R(GPON_EXT + 0x00);
	*R(GPON_EXT + 0x00) = (v & ~(0xfffu << 15)) | ((a->w[0x48/4] & 0xfff) << 15);

	/* tx control: UGTC_LINE+0x4c bit0, NNI_SDSIF+0 bit0, TX_DISABLE_POL bits 0..1 */
	v = *R(UGTC_LINE + 0x4c);
	*R(UGTC_LINE + 0x4c) = (v & ~1u) | (a->w[0x34/4] & 1);
	v = *R(NNI_SDSIF_BASE + 0x00);
	*R(NNI_SDSIF_BASE + 0x00) = (v & ~1u) | (a->w[0x34/4] & 1);
	v = *R(TX_DISABLE_POL_PA);
	v = (v & ~3u) | (a->w[0x34/4] & 1) | ((a->w[0x38/4] & 1) << 1);
	*R(TX_DISABLE_POL_PA) = v;
}

/* hi_kernel_dp_gpon_up_eqd_update(): UGTC_LINE+0x18 |= 4, poll bit2 clear */
static int up_eqd_update(void)
{
	int i;
	*R(UGTC_LINE + 0x18) |= 4u;
	for (i = 0; i < 125000; i++)
		if (!(*R(UGTC_LINE + 0x18) & 4u))
			return 0;
	return -1;
}

static void up_onuid_set(uint8_t id)
{
	struct upattr a;
	up_attr_get(&a); a.w[0x14/4] = id; up_attr_set(&a);
}
static void up_tx_mode_set(uint32_t mode)
{
	struct upattr a;
	up_attr_get(&a); a.w[0x3c/4] = mode; up_attr_set(&a);
}
static void up_tx_vld_fix(uint32_t v)
{
	struct upattr a;
	up_attr_get(&a); a.w[0x40/4] = v; up_attr_set(&a);
}
static void up_preeqd_set(uint32_t v)
{
	struct upattr a;
	up_attr_get(&a); a.w[0x2c/4] = v; up_attr_set(&a);
}
static void up_randomdelay_set(uint32_t r)
{
	struct upattr a;
	up_attr_get(&a); a.w[0x20/4] = r << 5; up_attr_set(&a);
}
static void up_plou_set(const uint32_t plou[5])
{
	struct upattr a;
	up_attr_get(&a); memcpy(a.w, plou, 20); up_attr_set(&a);
}
/* hw_sd5115_ploam_rang_time_set(eqd>>3, eqd&7, plou) */
static int up_rang_time_set(uint32_t eqd_hi, uint32_t eqd_lo, const uint32_t plou[5])
{
	struct upattr a;
	up_attr_get(&a);
	memcpy(a.w, plou, 20);
	a.w[0x28/4] = 1;
	a.w[0x2c/4] = 0;
	a.w[0x30/4] = (eqd_hi << 3) | (eqd_lo & 7);
	up_attr_set(&a);
	return up_eqd_update();
}

static const char *up_attr_field(uint32_t off)
{
	switch (off) {
	case 0x14: return "onuid";   case 0x18: return "a18";
	case 0x1c: return "a1c";     case 0x20: return "a20";
	case 0x24: return "a24";     case 0x28: return "eqdmode";
	case 0x2c: return "preeqd";  case 0x30: return "eqd";
	case 0x34: return "txctl";   case 0x38: return "txpol";
	case 0x3c: return "txmode";  case 0x40: return "txvld";
	case 0x44: return "a44";     case 0x48: return "a48";
	}
	return NULL;
}
static int up_attr_show(void)
{
	struct upattr a;
	int i;
	up_attr_get(&a);
	printf("up_attr (read from UGTC_SYS/UGTC_LINE/GPON_EXT/NNI_SDSIF):\n");
	printf("  onu-id=%u txmode=%u txvld=%u eqd=0x%x (hi=%u unit=%u)\n",
	       a.w[0x14/4], a.w[0x3c/4], a.w[0x40/4], a.w[0x30/4], a.w[0x30/4] >> 3, a.w[0x30/4] & 7);
	for (i = 0; i < 19; i++)
		printf("  +0x%02x = 0x%08x\n", i * 4, a.w[i]);
	printf("  plou[] = %08x %08x %08x %08x %08x\n", a.w[0], a.w[1], a.w[2], a.w[3], a.w[4]);
	printf("  shadow: uprec_10=0x%x uprec_14=0x%x uprec_38=0x%x\n", uprec_10, uprec_14, uprec_38);
	printf("  UGTC_LINE[1c]=%08x [48]=%08x [18]=%08x [08]=%08x [0c]=%08x\n",
	       *R(UGTC_LINE + 0x1c), *R(UGTC_LINE + 0x48), *R(UGTC_LINE + 0x18),
	       *R(UGTC_LINE + 0x08), *R(UGTC_LINE + 0x0c));
	return 0;
}
static int cmd_attr(int argc, char **argv)
{
	if (argc < 3 || !strcmp(argv[2], "show"))
		return up_attr_show();
	if (argc >= 3 && !strcmp(argv[2], "init_shadow")) {
		/* re-derive the non-register shadow fields from the registers */
		uprec_38 = (*R(UGTC_LINE + 0x08) << 3) | (*R(UGTC_LINE + 0x0c) & 7);
		uprec_10 = (*R(UGTC_LINE + 0x1c) >> 12) & 0xf;
		uprec_14 = *R(NNI_SDSIF_BASE + 0x04) & 0xff;
		return up_attr_show();
	}
	if (argc >= 5 && !strcmp(argv[2], "set")) {
		uint32_t off = strtoul(argv[3], NULL, 0);
		uint32_t val = strtoul(argv[4], NULL, 0);
		struct upattr a;
		if (off & 3 || off >= 0x4c) { fprintf(stderr, "bad offset\n"); return 1; }
		up_attr_get(&a);
		a.w[off / 4] = val;
		up_attr_set(&a);
		printf("attr[0x%02x] <= 0x%x (up_attr_set done)\n", off, val);
		return 0;
	}
	fprintf(stderr, "usage: attr | attr show | attr set <off> <val> | attr init_shadow\n");
	return 1;
}

/* ------------------------- PLOAM registration ------------------------------ */

enum { REG_O2 = 2, REG_O3 = 3, REG_O4 = 4, REG_O5 = 5 };

struct regctx {
	uint8_t  sn[8];
	uint8_t  pwd[10];
	int      pwd_set;
	uint8_t  onu_id;
	int      state;
	uint32_t plou[5];
	int      oh_valid;
	uint8_t  ss, power, sn_mask;
	uint32_t rnd;
	uint32_t eqd;
	uint8_t  alloc_id; int have_alloc;
	uint8_t  port_id;  int have_port;
	uint32_t txmode;
	double   t0;
	double   next_sn;
};

static double now_mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static const char *reg_state_name(int st)
{
	switch (st) {
	case REG_O2: return "O2 standby";
	case REG_O3: return "O3 serial-number";
	case REG_O4: return "O4 ranging";
	case REG_O5: return "O5 operation";
	}
	return "?";
}

static const char *ploam_id_name(uint8_t id)
{
	switch (id) {
	case 0x01: return "Serial_Number_ONU";
	case 0x02: return "Password";
	case 0x03: return "Assign_ONU-ID";
	case 0x04: return "Ranging_Time";
	case 0x05: return "Deactivate_ONU-ID";
	case 0x06: return "Disable_Serial_Number";
	case 0x09: return "Request_Password";
	case 0x0a: return "Assign_Alloc-ID";
	case 0x0c: return "POPUP";
	case 0x0d: return "Request_Key";
	case 0x0e: return "Configure_Port-ID";
	case 0x0f: return "Physical_Equipment_Error";
	case 0x10: return "Change_Power_Level";
	case 0x11: return "PST";
	case 0x12: return "BER_Interval";
	case 0x13: return "Key_Switch_Time";
	case 0x14: return "Extended_Burst_Length";
	case 0x18: return "Upstream_Overhead";
	}
	return "unknown";
}

static void hexdump12(const char *tag, const uint8_t *m)
{
	printf("%s %02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x",
	       tag, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11]);
}

static int ploam_wait_ready(int ms)
{
	int i;
	for (i = 0; i < ms; i++) {
		if (!(*R(UGTC_SYS + 0x18) & 1u))
			return 0;
		usleep(1000);
	}
	return -1;
}

static void reg_send_sn(struct regctx *c)
{
	uint8_t m[12];
	int rc;
	memset(m, 0, sizeof(m));
	m[0] = 0xff;                      /* broadcast ONU-ID before assignment */
	m[1] = 0x01;                      /* Serial_Number_ONU */
	memcpy(m + 2, c->sn, 8);
	m[10] = (c->rnd >> 4) & 0xff;     /* random delay (vendor encoding) */
	m[11] = ((c->rnd & 0x0f) << 4) | 0x04 | (c->power & 0x03);
	ploam_wait_ready(200);
	rc = ploam_tx(m, 0, 1);
	printf("[%5.1fs] tx ", now_mono() - c->t0);
	hexdump12("", m);
	printf(" (Serial_Number_ONU, mode 0) rc=%d\n", rc);
	c->next_sn = now_mono() + 2.0;
	fflush(stdout);
}

static void reg_send_password(struct regctx *c)
{
	uint8_t m[12];
	int rc;
	memset(m, 0, sizeof(m));
	m[0] = c->onu_id;
	m[1] = 0x02;                      /* Password */
	memcpy(m + 2, c->pwd, 10);
	ploam_wait_ready(200);
	rc = ploam_tx(m, 3, 1);
	printf("[%5.1fs] tx ", now_mono() - c->t0);
	hexdump12("", m);
	printf(" (Password, mode 3) rc=%d\n", rc);
	fflush(stdout);
}

/* PLOAM_ReceiveUpstreamOverhead (hw_module_ploam.ko 0x3aa0) + shims */
static int reg_apply_overhead(struct regctx *c, const uint8_t *m)
{
	uint32_t plou[5];
	uint32_t preeq = 0;
	int rem;

	if (m[0] != 0xff)
		return -1;
	if (m[2] <= 31 || (m[2] & 7))
		return -1;
	rem = 96 - (m[2] + 20 + m[3] + m[4]);
	if (rem < 0)
		return -1;
	memset(plou, 0, sizeof(plou));
	plou[0] = m[3];                    /* struct +0x00 */
	plou[1] = m[4];                    /* struct +0x04 */
	plou[2] = (uint32_t)rem >> 3;      /* struct +0x08 */
	plou[3] = m[5];                    /* struct +0x0c */
	((uint8_t *)plou)[16] = m[8];      /* struct +0x10..0x12 = msg[8],msg[7],msg[6] */
	((uint8_t *)plou)[17] = m[7];
	((uint8_t *)plou)[18] = m[6];
	((uint8_t *)plou)[19] = 0;
	if (m[9] & 0x20)
		preeq = ((uint32_t)m[10] << 8) | m[11];
	up_plou_set(plou);
	up_preeqd_set(preeq);
	c->ss = ((m[9] >> 2) & 3) + 1;
	c->power = m[9] & 3;
	c->sn_mask = (m[9] >> 4) & 1;
	memcpy(c->plou, plou, sizeof(plou));
	c->oh_valid = 1;
	printf("[%5.1fs] overhead: msg[2]=%u msg[3]=%u msg[4]=%u rem=%d "
	       "ss=%u power=%u snmask=%u preeq=%u (0x%x) delim=%02x%02x%02x%02x\n",
	       now_mono() - c->t0, m[2], m[3], m[4], rem, c->ss, c->power,
	       c->sn_mask, preeq, preeq, m[5], m[8], m[7], m[6]);
	return 0;
}

static void reg_handle(struct regctx *c, const uint8_t *m)
{
	uint8_t id = m[1];
	double t = now_mono() - c->t0;
	uint32_t eqd;

	printf("[%5.1fs] rx ", t);
	hexdump12("", m);
	printf("  (%s)\n", ploam_id_name(id));

	/* common messages */
	if (id == 0x05 && (m[0] == c->onu_id || m[0] == 0xff)) {
		printf("[%5.1fs] Deactivate_ONU-ID: back to O2 (waiting for Upstream_Overhead)\n", t);
		c->state = REG_O2;
		c->onu_id = 0xff;
		up_tx_mode_set(c->txmode == 1 ? 1 : 2);   /* laser_close */
		up_onuid_set(0xff);
		fflush(stdout);
		return;
	}
	if (id == 0x06) {
		printf("[%5.1fs] Disable_Serial_Number: OLT disabled our SN, stopping registration\n", t);
		c->state = -1;
		fflush(stdout);
		return;
	}
	if (id == 0x18) {
		if (reg_apply_overhead(c, m) != 0) {
			printf("[%5.1fs] Upstream_Overhead rejected (bad fields)\n", t);
		} else if (c->state == REG_O2) {
			/* vendor: RegStateMove(2), start retransmit timer, laser_open,
			 * random delay, send Serial_Number_ONU, allocid_set(1, 0xFE) */
			printf("[%5.1fs] state -> %s\n", t, reg_state_name(REG_O3));
			c->state = REG_O3;
			c->rnd = (uint32_t)time(NULL) * 2654435761u ^ (uint32_t)getpid();
			if (c->txmode != 0 && c->txmode <= 2)
				up_tx_mode_set(c->txmode);   /* laser_open (default mode 0) */
			else
				up_tx_mode_set(0);
			up_randomdelay_set(c->rnd);
			reg_send_sn(c);
		}
		fflush(stdout);
		return;
	}

	switch (c->state) {
	case REG_O2:
		printf("[%5.1fs] (ignored in O2: waiting for Upstream_Overhead 0x18 broadcast)\n", t);
		break;

	case REG_O3:
		if (id == 0x03) {                     /* Assign_ONU-ID */
			if (m[0] != 0xff) { printf("   bad Assign_ONU-ID (msg[0]=%02x != ff)\n", m[0]); break; }
			if (m[2] > 0xfd) { printf("   bad ONU-ID %u\n", m[2]); break; }
			if (memcmp(m + 3, c->sn, 8) != 0) {
				printf("   Assign_ONU-ID for other SN (%02x%02x%02x%02x%02x%02x%02x%02x), ignore\n",
				       m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10]);
				break;
			}
			c->onu_id = m[2];
			up_onuid_set(m[2]);
			up_randomdelay_set(0);
			printf("[%5.1fs] ONU-ID = %u, state -> %s\n", t, c->onu_id, reg_state_name(REG_O4));
			c->state = REG_O4;
		} else if (id == 0x04) {
			printf("   Ranging_Time before Assign_ONU-ID ignored\n");
		}
		break;

	case REG_O4:
		if (id == 0x04) {
			if (m[0] != c->onu_id) { printf("   Ranging_Time not for us (onu-id %u)\n", m[0]); break; }
			if (m[2] & 1) { printf("   Ranging_Time path bit set, ignore\n"); break; }
			eqd = ((uint32_t)m[3] << 24) | ((uint32_t)m[4] << 16) |
			      ((uint32_t)m[5] << 8) | m[6];
			printf("   EqD = %u (0x%x) -> hi=%u unit=%u\n", eqd, eqd, eqd >> 3, eqd & 7);
			if (up_rang_time_set(eqd >> 3, eqd & 7, c->plou) != 0)
				printf("   !! up_eqd_update timeout (UGTC_LINE[18]=%08x)\n", *R(UGTC_LINE + 0x18));
			c->eqd = eqd;
			printf("[%5.1fs] ranged, state -> %s\n", t, reg_state_name(REG_O5));
			c->state = REG_O5;
		}
		break;

	case REG_O5:
		if (id == 0x09) {                     /* Request_Password */
			if (m[0] != c->onu_id) { printf("   Request_Password not for us\n"); break; }
			if (c->pwd_set)
				reg_send_password(c);
			else
				printf("   Request_Password but no PLOAM password configured\n");
		} else if (id == 0x0a) {              /* Assign_Alloc-ID */
			c->alloc_id = m[2];
			c->have_alloc = 1;
			printf("   Assign_Alloc-ID: bytes2..3=%02x%02x (alloc-id raw)\n", m[2], m[3]);
		} else if (id == 0x0e) {              /* Configure_Port-ID */
			c->port_id = m[2];
			c->have_port = 1;
			printf("   Configure_Port-ID: bytes2..=%02x%02x%02x%02x (OMCC port raw)\n",
			       m[2], m[3], m[4], m[5]);
		} else if (id == 0x0d) {
			printf("   Request_Key: encryption key exchange NOT supported (ignored)\n");
		} else if (id == 0x04) {
			printf("   Ranging_Time again in O5 (micro-ranging) - ignored\n");
		} else if (id == 0x0c) {
			printf("   POPUP: ignored\n");
		}
		break;
	}
	fflush(stdout);
}

static int reg_parse_sn(const char *s, uint8_t sn[8])
{
	size_t n = strlen(s);
	if (n == 12) {
		memcpy(sn, s, 4);
		return hex2bin(s + 4, sn + 4, 4) == 4 ? 0 : -1;
	}
	if (n == 16)
		return hex2bin(s, sn, 8) == 8 ? 0 : -1;
	if (n == 8) {
		memcpy(sn, s, 8);
		return 0;
	}
	return -1;
}

static int cmd_reg(int argc, char **argv)
{
	struct regctx c;
	const char *snstr = "HWTC00000000";
	const char *pwdstr = NULL;
	int pwdhex = 0, secs = 30;
	double end;
	uint8_t m[12];
	int i;

	memset(&c, 0, sizeof(c));
	c.state = REG_O2;
	c.onu_id = 0xff;
	c.txmode = 0;

	for (i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "sn") && i + 1 < argc)
			snstr = argv[++i];
		else if (!strcmp(argv[i], "pwd") && i + 1 < argc)
			pwdstr = argv[++i];
		else if (!strcmp(argv[i], "pwdhex") && i + 1 < argc) {
			pwdstr = argv[++i]; pwdhex = 1;
		} else if (!strcmp(argv[i], "secs") && i + 1 < argc)
			secs = atoi(argv[++i]);
		else if (!strcmp(argv[i], "txmode") && i + 1 < argc)
			c.txmode = (uint32_t)strtoul(argv[++i], NULL, 0);
		else {
			fprintf(stderr, "usage: reg [sn <SN>] [pwd <text> | pwdhex <hex>] "
				"[secs N] [txmode 0|1|2]\n");
			return 1;
		}
	}
	if (reg_parse_sn(snstr, c.sn) != 0) {
		fprintf(stderr, "bad SN '%s' (need 12 chars VENDOR+8hex, 16 hex, or 8 ASCII)\n", snstr);
		return 1;
	}
	if (pwdstr) {
		if (pwdhex) {
			int n = hex2bin(pwdstr, c.pwd, 10);
			if (n < 0) { fprintf(stderr, "bad pwdhex\n"); return 1; }
			c.pwd_set = 1;
		} else {
			size_t n = strlen(pwdstr);
			if (n > 10) { fprintf(stderr, "pwd longer than 10 bytes\n"); return 1; }
			memcpy(c.pwd, pwdstr, n);
			c.pwd_set = 1;
		}
	}

	c.t0 = now_mono();
	printf("== gpon_probe reg: SN=%02x%02x%02x%02x%02x%02x%02x%02x ",
	       c.sn[0], c.sn[1], c.sn[2], c.sn[3], c.sn[4], c.sn[5], c.sn[6], c.sn[7]);
	if (c.pwd_set) {
		printf("pwd=");
		for (i = 0; i < 10; i++) printf("%02x", c.pwd[i]);
	} else
		printf("pwd=<none>");
	printf(" secs=%d txmode=%u\n", secs, c.txmode);
	printf("   state %s: waiting for Upstream_Overhead (msg 0x18) from the OLT\n",
	       reg_state_name(c.state));
	fflush(stdout);

	/* vendor: entering Standby calls tx_vld_fix(2); ONU-ID defaults to 0xff */
	up_tx_vld_fix(2);
	up_onuid_set(0xff);

	end = c.t0 + secs;
	c.next_sn = end + 1.0;
	while (1) {
		double now = now_mono();
		if (now >= end || c.state < 0)
			break;
		while (ploam_rx_one(m))
			reg_handle(&c, m);
		if (c.state == REG_O3 && now >= c.next_sn)
			reg_send_sn(&c);
		usleep(20000);
	}

	/* final state dump */
	printf("== reg done: state=%s onu-id=%u ", reg_state_name(c.state), c.onu_id);
	if (c.oh_valid)
		printf("eqd=0x%x ", c.eqd);
	if (c.have_alloc) printf("alloc=0x%02x ", c.alloc_id);
	if (c.have_port) printf("port=0x%02x ", c.port_id);
	printf("\n");
	printf("   UGTC_SYS[04]=%08x UGTC_LINE[1c]=%08x [08]=%08x [0c]=%08x [18]=%08x\n",
	       *R(UGTC_SYS + 4), *R(UGTC_LINE + 0x1c), *R(UGTC_LINE + 8),
	       *R(UGTC_LINE + 0xc), *R(UGTC_LINE + 0x18));
	return c.state >= REG_O5 ? 0 : (c.state == REG_O4 ? 2 : 3);
}

static int cmd_status(void)
{
	static const struct { const char *name; unsigned long base; } blk[] = {
		{ "PONPHY/SerDes", 0x10110000 },
		{ "UGTC_SYS", 0x14080000 }, { "UGTC_LINE", 0x14090000 },
		{ "DGTC_SYS", 0x140a0000 }, { "DGTC_LINE", 0x140b0000 },
		{ "DGEM_SYS", 0x140c0000 }, { "GPON_EXT", 0x140d0000 },
		{ "IPS_PON", 0x14180000 },  { "EPS_PON", 0x14200000 },
	};
	unsigned i, j;
	for (i = 0; i < sizeof(blk) / sizeof(blk[0]); i++) {
		printf("%-14s %08lx:", blk[i].name, blk[i].base);
		for (j = 0; j < 16; j++)
			printf(" %08x", *R(blk[i].base + 4 * j));
		printf("\n");
	}
	printf("%-14s %08lx: 7c=%08x 80=%08x a4=%08x 12c=%08x 140=%08x\n", "SYSCTL_10100",
	       0x10100000UL, *R(0x1010007c), *R(0x10100080), *R(0x101000a4),
	       *R(0x1010012c), *R(0x10100140));
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr,
			"usage: %s rd <phys> [n] | wr <phys> <val> | status | sta | "
			"mac_init | serdes_init [mode] [clk_hz] [delay_us] | spi <reg> <val> | "
			"readall | ploam rx [n] | ploam tx <24hex> [mode] [force] | "
			"ploam reset | ploam mon [sec] | attr | attr set <off> <val> | "
			"reg [sn <SN>] [pwd <text> | pwdhex <hex>] [secs N] [txmode 0|1|2]\n", argv[0]);
		return 1;
	}
	memfd = open("/dev/mem", O_RDWR | O_SYNC);
	if (memfd < 0) { perror("/dev/mem"); return 1; }

	if (!strcmp(argv[1], "rd") && argc >= 3)
		return cmd_rd(strtoul(argv[2], NULL, 0), argc >= 4 ? atoi(argv[3]) : 1);
	if (!strcmp(argv[1], "wr") && argc >= 4)
		return cmd_wr(strtoul(argv[2], NULL, 0), (uint32_t)strtoul(argv[3], NULL, 0));
	if (!strcmp(argv[1], "status"))
		return cmd_status();
	if (!strcmp(argv[1], "sta"))
		return cmd_sta();
	if (!strcmp(argv[1], "ploam"))
		return cmd_ploam(argc, argv);
	if (!strcmp(argv[1], "attr"))
		return cmd_attr(argc, argv);
	if (!strcmp(argv[1], "reg"))
		return cmd_reg(argc, argv);
	if (!strcmp(argv[1], "mac_init"))
		return cmd_mac_init();
	if (!strcmp(argv[1], "serdes_init")) {
		int mode = argc >= 3 ? atoi(argv[2]) : 0;
		uint32_t clk = argc >= 4 ? (uint32_t)strtoul(argv[3], NULL, 0) : 100000000u;
		int dly = argc >= 5 ? atoi(argv[4]) : 1000;
		return cmd_serdes_init(mode, clk, dly);
	}
	if (!strcmp(argv[1], "spi") && argc >= 4) {
		int rc = serdes_wr(strtoul(argv[2], NULL, 0), (uint32_t)strtoul(argv[3], NULL, 0));
		printf("spi %s rc=%d status=%08x\n", argv[2], rc, *R(SERDES_BASE + 0x28));
		return rc ? 1 : 0;
	}
	if (!strcmp(argv[1], "readall")) {
		int r, rc;
		for (r = 0; r < 40; r++) {
			uint32_t v = 0;
			rc = serdes_rd(r, &v);
			printf("serdes_rd[%2d] = %04x rc=%d\n", r, v, rc);
		}
		return 0;
	}
	fprintf(stderr, "bad args\n");
	return 1;
}
