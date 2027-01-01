/*
 * hg_optic_init - userspace bring-up tool for the HG8310 PON BOB MCU
 * (SD5171-style 8051 BOB@ I2C 0x2c, 16-bit LE registers; A0 EEPROM @0x50).
 *
 * Reconstructed from vendor hw_module_optic.ko (ARM Thumb):
 *   reset:    write16 0x2c reg 0x0023 = 0x23   (then 100ms)
 *   prepare:  read 0x8f2c[4], 0x8f0c[4]; pick mode byte -> write 0x88a0[1]
 *   app:      /lib/modules/sdk/sd5171_app.bin   (<=0x3800) -> write @ base 0
 *   regs:     10 hardcoded (reg,len,data) from rodata 0x584
 *   par:      /lib/modules/sdk/sd5171_gpon_par.bin (795B) -> write @ base 0x3c00
 *   boot:     write 0x2c reg 0x8034 = {00 00 01 00}
 *   check:    read 0x50 offset 0x28 succeeds once firmware runs
 *
 * Usage:
 *   hg_optic_init status
 *   hg_optic_init reset
 *   hg_optic_init prepare
 *   hg_optic_init load <path> <base_hex>
 *   hg_optic_init regs
 *   hg_optic_init boot
 *   hg_optic_init wr <reg_hex> <hexbytes>
 *   hg_optic_init rd <reg_hex> <len>
 *   hg_optic_init seq [app.bin] [par.bin]   full bring-up (defaults below)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

#define BUS 0
#define MCU 0x2c
#define A0  0x50
#define DEFAULT_APP "/usr/share/optic-init/sd5171_app.bin"
#define DEFAULT_PAR "/usr/share/optic-init/sd5171_gpon_par.bin"

static int fd = -1;

static int open_bus(void)
{
	fd = open("/dev/i2c-0", O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "open /dev/i2c-0: %s\n", strerror(errno));
		return -1;
	}
	return 0;
}

/* write wbuf then optionally read rbuf using repeated start */
static int xfer(int addr, const uint8_t *wbuf, int wlen, uint8_t *rbuf, int rlen)
{
	struct i2c_msg msgs[2];
	struct i2c_rdwr_ioctl_data d;
	int n = 0;

	if (ioctl(fd, I2C_SLAVE_FORCE, addr) < 0)
		return -1;
	if (wlen) {
		msgs[n].addr = addr; msgs[n].flags = 0; msgs[n].len = wlen;
		msgs[n].buf = (uint8_t *)wbuf; n++;
	}
	if (rlen) {
		msgs[n].addr = addr; msgs[n].flags = I2C_M_RD; msgs[n].len = rlen;
		msgs[n].buf = rbuf; n++;
	}
	d.msgs = msgs; d.nmsgs = n;
	return ioctl(fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}

static int wr16(uint16_t reg, const uint8_t *buf, int len)
{
	uint8_t w[80];
	w[0] = reg & 0xff; w[1] = reg >> 8;
	memcpy(w + 2, buf, len);
	return xfer(MCU, w, len + 2, NULL, 0);
}

static int rd16(uint16_t reg, uint8_t *buf, int len)
{
	uint8_t w[2];
	w[0] = reg & 0xff; w[1] = reg >> 8;
	return xfer(MCU, w, 2, buf, len);
}

static int rd_a0(uint8_t off, uint8_t *buf, int len)
{
	return xfer(A0, &off, 1, buf, len);
}

static void hex(const uint8_t *b, int n)
{
	int i;
	for (i = 0; i < n; i++) printf("%02x ", b[i]);
	printf("\n");
}

static int do_status(void)
{
	uint8_t b[16]; int i;

	printf("MCU@0x2c registers:\n");
	for (i = 0; i < 4; i++) {
		uint16_t regs[4] = {0x8f2c, 0x8f0c, 0x8f00, 0x8f14};
		memset(b, 0, sizeof(b));
		if (rd16(regs[i], b, 8) == 0) {
			printf("  %04x: ", regs[i]); hex(b, 8);
		} else {
			printf("  %04x: ERR %s\n", regs[i], strerror(errno));
		}
	}
	memset(b, 0, sizeof(b));
	if (rd_a0(0x28, b, 4) == 0) {
		printf("A0@0x50 off 0x28: "); hex(b, 4);
	} else {
		printf("A0@0x50 off 0x28: ERR %s\n", strerror(errno));
	}
	return 0;
}

static int do_reset(void)
{
	uint8_t c = 0x23;
	if (wr16(0x0023, &c, 1) != 0) {
		printf("reset: wr16 0x0023 failed: %s\n", strerror(errno));
		return 1;
	}
	printf("reset: wrote 0x0023=0x23, sleep 100ms\n");
	usleep(100000);
	return 0;
}

static int do_prepare(void)
{
	uint8_t b8[4], b0c[4];
	int mode;
	uint8_t v;

	if (rd16(0x8f2c, b8, 4)) { printf("prepare: rd 0x8f2c failed %s\n", strerror(errno)); return 1; }
	if (rd16(0x8f0c, b0c, 4)) { printf("prepare: rd 0x8f0c failed %s\n", strerror(errno)); return 1; }
	printf("prepare: 8f2c=%02x %02x %02x %02x  8f0c=%02x %02x %02x %02x\n",
	       b8[0], b8[1], b8[2], b8[3], b0c[0], b0c[1], b0c[2], b0c[3]);
	if (b0c[0]) mode = 0;
	else if (b0c[1]) mode = 1;
	else if (b0c[2]) mode = 2;
	else if (b0c[3]) mode = 3;
	else { printf("prepare: no mode byte set (all zero), abort\n"); return 1; }
	v = b0c[mode];
	printf("prepare: mode=%d -> write 0x88a0 = 0x%02x\n", mode, v);
	if (wr16(0x88a0, &v, 1)) { printf("prepare: wr 0x88a0 failed %s\n", strerror(errno)); return 1; }
	return 0;
}

/* vendor bin_load: 8-byte chunks, write+readback compare, retry on mismatch */
static int bin_load(const uint8_t *buf, int len, uint16_t base)
{
	int off, nchunk = (len + 7) / 8, i;
	for (i = 0; i < nchunk; i++) {
		uint8_t tmp[8], rd[8];
		int clen = len - i * 8;
		uint16_t reg = base + i * 8;
		int tries;
		if (clen > 8) clen = 8;
		memset(tmp, 0, 8);
		memcpy(tmp, buf + i * 8, clen);
		for (tries = 0; tries < 5; tries++) {
			if (wr16(reg, tmp, clen) != 0) {
				if (tries == 4) { printf("  bin_load: wr %04x err %s\n", reg, strerror(errno)); return 1; }
				usleep(1000); continue;
			}
			memset(rd, 0, 8);
			if (rd16(reg, rd, clen) == 0 && memcmp(tmp, rd, clen) == 0)
				break;
			if (tries == 4) {
				printf("  bin_load: verify mismatch at %04x: wrote ", reg);
				hex(tmp, clen); printf("                          read  "); hex(rd, clen);
				return 1;
			}
		}
		off = i * 8;
		if ((i & 0x3f) == 0)
			printf("  %04x / %04x\n", off, len);
	}
	return 0;
}

static uint8_t *read_file(const char *path, int *out_len)
{
	FILE *f = fopen(path, "rb");
	long sz; uint8_t *b;
	if (!f) { printf("open %s: %s\n", path, strerror(errno)); return NULL; }
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz);
	if (!b) { fclose(f); return NULL; }
	if (fread(b, 1, sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
	fclose(f);
	*out_len = (int)sz;
	return b;
}

static int do_load(const char *path, uint16_t base)
{
	int len; uint8_t *b = read_file(path, &len);
	if (!b) return 1;
	printf("load %s (%d bytes) -> base 0x%04x\n", path, len, base);
	if (len > 0x3800) { printf("too big\n"); free(b); return 1; }
	if (bin_load(b, len, base)) { free(b); return 1; }
	printf("load ok\n");
	free(b);
	return 0;
}

struct regent { uint16_t reg; uint8_t len; uint8_t data[4]; };
static const struct regent regs_tbl[] = {
	{0x8800, 4, {0x0a, 0x10, 0x04, 0x04}},
	{0x88a4, 4, {0x2d, 0x10, 0xff, 0x00}},
	{0x88a8, 4, {0x08, 0x09, 0x20, 0x14}},
	{0x88ac, 2, {0x28, 0x00}},
	{0x88b0, 4, {0x10, 0x33, 0x1a, 0x52}},
	{0x88b4, 4, {0x08, 0x05, 0x11, 0x03}},
	{0x88b8, 4, {0x18, 0x23, 0x07, 0x03}},
	{0x88c3, 1, {0x78}},
	{0x88c4, 4, {0x00, 0x46, 0x0a, 0x05}},
	{0x88c8, 1, {0x2c}},
};

static int do_regs(void)
{
	unsigned i;
	for (i = 0; i < sizeof(regs_tbl) / sizeof(regs_tbl[0]); i++) {
		const struct regent *r = &regs_tbl[i];
		if (wr16(r->reg, r->data, r->len) != 0) {
			printf("regs: wr %04x failed %s\n", r->reg, strerror(errno));
			return 1;
		}
		printf("  reg %04x <- ", r->reg); hex(r->data, r->len);
	}
	return 0;
}

static int do_boot(void)
{
	uint8_t b[4] = {0x00, 0x00, 0x01, 0x00};
	if (wr16(0x8034, b, 4) != 0) {
		printf("boot: wr 0x8034 failed %s\n", strerror(errno));
		return 1;
	}
	printf("boot: wrote 0x8034 = 00 00 01 00, sleep 1200ms\n");
	usleep(1200000);
	return 0;
}

static int parse_hex16(const char *s) { return (int)strtol(s, NULL, 16); }

static int hexbytes(const char *s, uint8_t *out, int max)
{
	int n = 0;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
	while (*s && n < max) {
		unsigned v;
		if (sscanf(s, "%2x", &v) != 1) break;
		out[n++] = v; s += 2;
	}
	return n;
}

int main(int argc, char **argv)
{
	uint8_t b[64];
	int n;

	if (argc < 2) {
		fprintf(stderr, "usage: %s status|reset|prepare|load|regs|boot|wr|rd|seq ...\n", argv[0]);
		return 2;
	}
	if (open_bus()) return 1;

	if (!strcmp(argv[1], "status")) return do_status();
	if (!strcmp(argv[1], "reset")) return do_reset();
	if (!strcmp(argv[1], "prepare")) return do_prepare();
	if (!strcmp(argv[1], "regs")) return do_regs();
	if (!strcmp(argv[1], "boot")) return do_boot();
	if (!strcmp(argv[1], "load")) {
		if (argc < 4) return 2;
		return do_load(argv[2], parse_hex16(argv[3]));
	}
	if (!strcmp(argv[1], "wr")) {
		if (argc < 4) return 2;
		n = hexbytes(argv[3], b, 60);
		if (wr16(parse_hex16(argv[2]), b, n)) {
			printf("wr failed %s\n", strerror(errno)); return 1;
		}
		printf("wr ok\n"); return 0;
	}
	if (!strcmp(argv[1], "rd")) {
		if (argc < 4) return 2;
		n = parse_hex16(argv[3]); if (n > 60) n = 60;
		memset(b, 0, sizeof(b));
		if (rd16(parse_hex16(argv[2]), b, n)) {
			printf("rd failed %s\n", strerror(errno)); return 1;
		}
		printf("%04x: ", parse_hex16(argv[2])); hex(b, n); return 0;
	}
	if (!strcmp(argv[1], "seq")) {
		const char *app = argc > 2 ? argv[2] : DEFAULT_APP;
		const char *par = argc > 3 ? argv[3] : DEFAULT_PAR;
		printf("=== status (before)\n"); do_status();
		printf("=== reset\n"); if (do_reset()) return 1;
		printf("=== status (after reset)\n"); do_status();
		printf("=== prepare\n"); if (do_prepare()) return 1;
		printf("=== load app\n"); if (do_load(app, 0x0000)) return 1;
		printf("=== regs\n"); if (do_regs()) return 1;
		printf("=== load par\n"); if (do_load(par, 0x3c00)) return 1;
		printf("=== boot\n"); if (do_boot()) return 1;
		printf("=== status (final)\n"); do_status();
		return 0;
	}
	fprintf(stderr, "unknown %s\n", argv[1]);
	return 2;
}
