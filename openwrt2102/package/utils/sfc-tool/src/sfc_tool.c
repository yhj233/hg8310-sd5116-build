// SPDX-License-Identifier: GPL-2.0
/*
 * sfc_tool.c - SD5116 SFC300 userspace SPI-NOR writer (talks to the
 * controller registers through /dev/mem; bypasses MTD entirely).
 *
 * Register layout taken from drivers/spi/spi-sd5116-sfc.c:
 *   base 0x10a20000
 *   0x120 INT_RAW_STATUS (bit0 = OP_DONE)
 *   0x12c INT_CLEAR      (bit0)
 *   0x300 CMD_CONFIG     (START|SEL_CS|ADDR_EN|DUMMY|DATA_EN|RW_READ|DATA_CNT)
 *   0x308 CMD_INS        (opcode)
 *   0x30c CMD_ADDR       (24-bit address)
 *   0x400 CMD_DATABUF    (up to 64 bytes)
 *
 * The flash is the ST M25P128 (16 MB, 256 KB uniform sectors, 256 B pages).
 * Erase opcode 0xD8 with 3-byte address erases one 256 KB sector.
 *
 * Build:
 *   arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -static -O2 \
 *       -o sfc_tool sfc_tool.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>

#define SFC_PHYS   0x10a20000UL
#define SFC_MAPLEN 0x1000UL

#define R_INT_RAW  (0x120 / 4)
#define R_INT_CLR  (0x12c / 4)
#define R_CFG      (0x300 / 4)
#define R_INS      (0x308 / 4)
#define R_ADDR     (0x30c / 4)
#define R_BUF      (0x400 / 4)

#define F_START  0x0001u
#define F_CS1    0x0002u
#define F_ADDREN 0x0008u
#define F_DATA   0x0080u
#define F_READ   0x0100u

#define BUF_MAX  64
#define SECTOR   0x40000u
#define PAGE     256

static volatile uint32_t *sfc;

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void die(const char *m, int code)
{
	fprintf(stderr, "sfc_tool: %s\n", m);
	exit(code);
}

static void sfc_map(void)
{
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	void *p;
	if (fd < 0) die("open /dev/mem failed", 2);
	p = mmap(NULL, SFC_MAPLEN, PROT_READ | PROT_WRITE, MAP_SHARED, fd, SFC_PHYS);
	close(fd);
	if (p == MAP_FAILED) die("mmap SFC registers failed", 2);
	sfc = (volatile uint32_t *)p;
}

/* one SFC command; returns 0 ok, -1 timeout */
static int xfer(uint8_t op, int use_addr, uint32_t addr,
		const uint8_t *out, uint8_t *in, int len)
{
	uint32_t cfg = F_START | F_CS1;
	int i, tries;

	if (len < 0 || len > BUF_MAX) return -1;
	if (use_addr) {
		sfc[R_ADDR] = addr & 0x0fffffffu;
		cfg |= F_ADDREN;
	}
	sfc[R_INS] = (uint32_t)op;
	if (len) {
		cfg |= F_DATA | ((uint32_t)(len - 1) << 9);
		if (in) {
			cfg |= F_READ;
		} else {
			for (i = 0; i < len; i += 4) {
				uint32_t v = 0;
				int n = (len - i >= 4) ? 4 : (len - i);
				memcpy(&v, out + i, n);
				sfc[R_BUF + i / 4] = v;
			}
		}
	}
	__sync_synchronize();
	sfc[R_INT_CLR] = 1;
	__sync_synchronize();
	sfc[R_CFG] = cfg;
	__sync_synchronize();

	/* busy-spin: OP_DONE is only microseconds away, and usleep() here would
	 * cost a full timer tick per command (32768 commands per 2 MB!) */
	tries = 0;
	for (;;) {
		uint32_t st = sfc[R_INT_RAW];
		if (st & 1) { __sync_synchronize(); goto done; }
		if (++tries > 20000000u)
			return -1;
	}

done:
	sfc[R_INT_CLR] = 1;
	__sync_synchronize();
	if (len && in) {
		for (i = 0; i < len; i += 4) {
			uint32_t v = sfc[R_BUF + i / 4];
			int n = (len - i >= 4) ? 4 : (len - i);
			memcpy(in + i, &v, n);
		}
	}
	return 0;
}

static int rdsr(void)
{
	uint8_t b = 0;
	if (xfer(0x05, 0, 0, NULL, &b, 1)) return -1;
	return b;
}

static int wait_wip(unsigned long timeout_ms)
{
	uint64_t end = now_ms() + timeout_ms;
	for (;;) {
		int sr = rdsr();
		if (sr < 0) return -1;
		if (!(sr & 1)) return 0;
		if (now_ms() > end) return -1;
	}
}

static int wren(void)
{
	if (xfer(0x06, 0, 0, NULL, NULL, 0)) return -1;
	return 0;
}

/* clear block-protection bits in the status register if present */
static int unlock_sr(void)
{
	int sr = rdsr();
	uint8_t val;
	if (sr < 0) return -1;
	if (!(sr & 0x1c)) return 0;
	fprintf(stderr, "sfc_tool: SR=0x%02x has BP bits set, clearing\n", sr);
	val = (uint8_t)(sr & ~0x1c);
	if (wren()) return -1;
	if (xfer(0x01, 0, 0, &val, NULL, 1)) return -1;
	return wait_wip(2000);
}

static int erase_sector(uint32_t addr)
{
	if (addr & (SECTOR - 1)) die("erase address not 256K aligned", 3);
	if (wren()) return -1;
	if (xfer(0xd8, 1, addr, NULL, NULL, 0)) return -1;
	/* poll with 1 ms gaps (erase takes 1-3 s; a busy spin here would just
	 * hammer the flash with RDSR) */
	{
		uint64_t end = now_ms() + 20000;
		for (;;) {
			int sr = rdsr();
			if (sr < 0) return -1;
			if (!(sr & 1)) return 0;
			if (now_ms() > end) return -1;
			usleep(1000);
		}
	}
}

static int erase_range(uint32_t addr, uint32_t len)
{
	uint32_t a;
	uint32_t end = addr + len;
	for (a = addr & ~(SECTOR - 1); a < end; a += SECTOR) {
		if (erase_sector(a)) {
			fprintf(stderr, "sfc_tool: erase 0x%06x failed\n", a);
			return -1;
		}
	}
	return 0;
}

static int write_chunk(uint32_t addr, const uint8_t *data, int len)
{
	if (wren()) return -1;
	if (xfer(0x02, 1, addr, data, NULL, len)) return -1;
	return wait_wip(2000);
}

static int write_buf(uint32_t addr, const uint8_t *data, size_t len)
{
	size_t off = 0;
	while (off < len) {
		uint32_t a = addr + (uint32_t)off;
		size_t n = len - off;
		size_t page_left = PAGE - (a % PAGE);
		if (n > page_left) n = page_left;
		while (n > 0) {
			size_t c = n > BUF_MAX ? BUF_MAX : n;
			if (write_chunk(a, data + off, (int)c)) {
				fprintf(stderr, "sfc_tool: program 0x%06x failed\n", a);
				return -1;
			}
			a += (uint32_t)c;
			off += c;
			n -= c;
		}
	}
	return 0;
}

static int read_buf(uint32_t addr, uint8_t *data, size_t len)
{
	size_t off = 0;
	while (off < len) {
		size_t c = len - off > BUF_MAX ? BUF_MAX : len - off;
		if (xfer(0x03, 1, addr + (uint32_t)off, NULL, data + off, (int)c)) {
			fprintf(stderr, "sfc_tool: read 0x%06x failed\n", addr + (uint32_t)off);
			return -1;
		}
		off += c;
	}
	return 0;
}

static uint8_t *load_file(const char *path, size_t *sz)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b;
	long n;
	if (!f) { fprintf(stderr, "sfc_tool: open %s: %s\n", path, strerror(errno)); exit(4); }
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n <= 0) { fclose(f); die("empty file", 4); }
	b = (uint8_t *)malloc((size_t)n);
	if (!b) { fclose(f); die("out of memory", 4); }
	if (fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); die("short read", 4); }
	fclose(f);
	*sz = (size_t)n;
	return b;
}

static uint32_t parse_u32(const char *s)
{
	char *e = NULL;
	unsigned long v = strtoul(s, &e, 0);
	if (!e || *e) { fprintf(stderr, "sfc_tool: bad number %s\n", s); exit(3); }
	return (uint32_t)v;
}

int main(int argc, char **argv)
{
	size_t len = 0, i;
	uint8_t *buf;
	int rc = 0;

	if (argc < 2) {
		fprintf(stderr,
			"usage: %s id | sr | unlock | erase <addr> <len> |\n"
			"       write <addr> <file> | read <addr> <len> <file> |\n"
			"       verify <addr> <file>\n", argv[0]);
		return 1;
	}
	sfc_map();

	if (!strcmp(argv[1], "id")) {
		uint8_t id[3] = {0, 0, 0};
		if (xfer(0x9f, 0, 0, NULL, id, 3)) die("RDID failed", 5);
		printf("id: %02x %02x %02x\n", id[0], id[1], id[2]);
		return (id[0] == 0x20 && id[1] == 0x20 && id[2] == 0x18) ? 0 : 5;
	}
	if (!strcmp(argv[1], "sr")) {
		int sr = rdsr();
		if (sr < 0) die("RDSR failed", 5);
		printf("sr: 0x%02x\n", sr);
		return 0;
	}
	if (!strcmp(argv[1], "unlock")) {
		if (unlock_sr()) die("unlock failed", 5);
		printf("sr after unlock: 0x%02x\n", rdsr());
		return 0;
	}
	if (!strcmp(argv[1], "erase")) {
		uint32_t a, n;
		if (argc < 4) die("erase needs <addr> <len>", 1);
		a = parse_u32(argv[2]);
		n = parse_u32(argv[3]);
		if (unlock_sr()) die("unlock failed", 5);
		if (erase_range(a, n)) die("erase failed", 5);
		/* verify erased (sampled: first bytes of every 64K) */
		for (i = 0; i < n; i += 0x10000) {
			uint8_t c[64];
			size_t j;
			if (read_buf(a + (uint32_t)i, c, 64)) die("readback failed", 5);
			for (j = 0; j < 64; j++)
				if (c[j] != 0xff) {
					fprintf(stderr, "sfc_tool: erase check failed @0x%06x\n", a + (uint32_t)i);
					return 5;
				}
		}
		printf("erased %u bytes @0x%06x\n", n, a);
		return 0;
	}
	if (!strcmp(argv[1], "write")) {
		uint32_t a;
		if (argc < 4) die("write needs <addr> <file>", 1);
		a = parse_u32(argv[2]);
		buf = load_file(argv[3], &len);
		if (unlock_sr()) die("unlock failed", 5);
		printf("erasing %u bytes @0x%06x...\n", (uint32_t)len, a);
		if (erase_range(a, (uint32_t)len)) die("erase failed", 5);
		printf("programming...\n");
		if (write_buf(a, buf, len)) die("program failed", 5);
		printf("verifying %u bytes...\n", (uint32_t)len);
		{
			uint8_t *rd = (uint8_t *)malloc(len);
			if (!rd) die("out of memory", 4);
			if (read_buf(a, rd, len)) die("verify read failed", 5);
			if (memcmp(rd, buf, len)) {
				for (i = 0; i < len; i++)
					if (rd[i] != buf[i]) {
						fprintf(stderr, "sfc_tool: verify mismatch @0x%06x: got %02x want %02x\n",
							a + (uint32_t)i, rd[i], buf[i]);
						break;
					}
				free(rd);
				return 5;
			}
			free(rd);
		}
		printf("write ok: %u bytes @0x%06x\n", (uint32_t)len, a);
		free(buf);
		return 0;
	}
	if (!strcmp(argv[1], "read")) {
		uint32_t a, n;
		uint8_t *rd;
		FILE *f;
		if (argc < 5) die("read needs <addr> <len> <file>", 1);
		a = parse_u32(argv[2]);
		n = parse_u32(argv[3]);
		rd = (uint8_t *)malloc(n);
		if (!rd) die("out of memory", 4);
		if (read_buf(a, rd, n)) die("read failed", 5);
		f = fopen(argv[4], "wb");
		if (!f) die("cannot open output file", 4);
		if (fwrite(rd, 1, n, f) != n) die("short write", 4);
		fclose(f);
		free(rd);
		printf("read ok: %u bytes @0x%06x -> %s\n", n, a, argv[4]);
		return 0;
	}
	if (!strcmp(argv[1], "verify")) {
		uint32_t a;
		uint8_t *rd;
		if (argc < 4) die("verify needs <addr> <file>", 1);
		a = parse_u32(argv[2]);
		buf = load_file(argv[3], &len);
		rd = (uint8_t *)malloc(len);
		if (!rd) die("out of memory", 4);
		if (read_buf(a, rd, len)) die("verify read failed", 5);
		if (memcmp(rd, buf, len)) {
			for (i = 0; i < len; i++)
				if (rd[i] != buf[i]) {
					fprintf(stderr, "sfc_tool: verify mismatch @0x%06x: got %02x want %02x\n",
						a + (uint32_t)i, rd[i], buf[i]);
					rc = 5;
					break;
				}
		} else {
			printf("verify ok: %u bytes @0x%06x\n", (uint32_t)len, a);
		}
		free(rd);
		free(buf);
		return rc;
	}
	fprintf(stderr, "sfc_tool: unknown command %s\n", argv[1]);
	return 1;
}
