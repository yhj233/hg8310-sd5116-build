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
			"ploam reset | ploam mon [sec]\n", argv[0]);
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
