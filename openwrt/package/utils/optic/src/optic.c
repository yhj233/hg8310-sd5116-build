/*
 * optic - SFF-8472 PON transceiver reader (SD5116 HG8310, /dev/i2c-0)
 *
 * Usage:
 *   optic                     read 0x50 (A0h ID) + 0x51 (A2h DDM) on bus 0
 *   optic -b N                select i2c bus N (default 0)
 *   optic scan                probe addresses 0x08..0x77 on the bus
 *   optic dump ADDR           hex dump 256 bytes at 7-bit ADDR (e.g. 0x50)
 *
 * A0h: 0..95 ID block (vendor/PN/SN/wavelength), A2h: 96..105 live DDM
 * (temperature, Vcc, Tx bias, Tx power, Rx power). Modules with a
 * non-standard ID checksum (e.g. Semtech GN25L95) are still readable here
 * because we do raw i2c reads instead of the kernel sfp driver.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <errno.h>
#include <math.h>
#include <sys/ioctl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>

static int bus = 0;

static int i2c_open(int busno)
{
	char path[32];
	int fd;
	snprintf(path, sizeof(path), "/dev/i2c-%d", busno);
	fd = open(path, O_RDWR);
	if (fd < 0)
		fprintf(stderr, "optic: open %s: %s\n", path, strerror(errno));
	return fd;
}

static int i2c_sel(int fd, int addr)
{
	if (ioctl(fd, I2C_SLAVE, addr) < 0) {
		fprintf(stderr, "optic: select 0x%02x: %s\n", addr, strerror(errno));
		return -1;
	}
	return 0;
}

static int i2c_read(int fd, int addr, int reg, uint8_t *buf, int len)
{
	int i;
	uint8_t r = (uint8_t)reg;

	if (i2c_sel(fd, addr) < 0)
		return -1;
	/* EEPROM-style pointer write then block read */
	if (write(fd, &r, 1) == 1 && read(fd, buf, len) == len)
		return 0;
	/* fall back to SMBus byte reads (handles odd transceivers) */
	if (i2c_sel(fd, addr) < 0)
		return -1;
	for (i = 0; i < len; i++) {
		union i2c_smbus_data sd;
		struct i2c_smbus_ioctl_data d;
		d.read_write = I2C_SMBUS_READ;
		d.command = (uint8_t)(reg + i);
		d.size = I2C_SMBUS_BYTE_DATA;
		d.data = &sd;
		if (ioctl(fd, I2C_SMBUS, &d) < 0)
			return -1;
		buf[i] = sd.byte;
	}
	return 0;
}

static void hexdump(const uint8_t *b, int n)
{
	int i;
	for (i = 0; i < n; i++) {
		if (i % 16 == 0)
			printf("  %02x: ", i);
		printf("%02x ", b[i]);
		if (i % 16 == 15 || i == n - 1)
			printf("\n");
	}
}

static void rdstr(const uint8_t *b, int off, int len, char *out)
{
	int i;
	for (i = 0; i < len; i++) {
		uint8_t c = b[off + i];
		out[i] = (c >= 32 && c < 127) ? c : ' ';
	}
	out[len] = 0;
	while (len > 0 && out[len - 1] == ' ')
		out[--len] = 0;
}

static double dbm_from_uWx10(uint16_t raw)
{
	if (raw == 0)
		return -99.0;
	return 10.0 * log10((double)raw * 0.1 / 1000.0);
}

int main(int argc, char **argv)
{
	int fd, i;
	uint8_t a0[256], a2[256];
	char s[64];

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-b") && i + 1 < argc) {
			bus = atoi(argv[++i]);
		} else if (!strcmp(argv[i], "scan")) {
			fd = i2c_open(bus);
			if (fd < 0) return 1;
			printf("scan bus %d:", bus);
			for (i = 0x08; i < 0x78; i++) {
				if (i2c_sel(fd, i) == 0) {
					uint8_t b;
					if (i2c_read(fd, i, 0, &b, 1) == 0)
						printf(" 0x%02x", i);
				}
			}
			printf("\n");
			close(fd);
			return 0;
		} else if (!strcmp(argv[i], "dump") && i + 1 < argc) {
			int a = (int)strtol(argv[++i], NULL, 0);
			fd = i2c_open(bus);
			if (fd < 0) return 1;
			if (i2c_read(fd, a, 0, a0, 256) < 0) {
				printf("read 0x%02x failed: %s\n", a, strerror(errno));
				close(fd); return 1;
			}
			hexdump(a0, 256);
			close(fd);
			return 0;
		}
	}

	fd = i2c_open(bus);
	if (fd < 0)
		return 1;
	printf("=== i2c-%d transceiver (A0=0x50 / A2=0x51) ===\n", bus);
	if (i2c_read(fd, 0x50, 0, a0, 128) < 0) {
		printf("A0 (0x50) read failed: %s\n", strerror(errno));
	} else {
		rdstr(a0, 20, 16, s); printf("vendor : \"%s\"\n", s);
		rdstr(a0, 40, 16, s); printf("partno : \"%s\"\n", s);
		rdstr(a0, 56, 4, s);  printf("rev    : \"%s\"\n", s);
		rdstr(a0, 68, 16, s); printf("serial : \"%s\"\n", s);
		rdstr(a0, 84, 8, s);  printf("date   : \"%s\"\n", s);
		printf("id     : 0x%02x  ext 0x%02x  conn 0x%02x  xcvr 0x%02x  coding 0x%02x\n",
		       a0[0], a0[1], a0[2], a0[3], a0[11]);
		printf("wavelength: %u nm  (optical: %u / %u uW raw)\n",
		       (a0[60] << 8) | a0[61], (a0[76] << 8) | a0[77], (a0[78] << 8) | a0[79]);
		printf("A0[0..95]:\n"); hexdump(a0, 96);
	}
	if (i2c_read(fd, 0x51, 0, a2, 128) < 0) {
		printf("A2 (0x51) read failed: %s\n", strerror(errno));
	} else {
		int16_t t = (int16_t)((a2[96] << 8) | a2[97]);
		uint16_t vcc = (a2[98] << 8) | a2[99];
		uint16_t bias = (a2[100] << 8) | a2[101];
		uint16_t txp = (a2[102] << 8) | a2[103];
		uint16_t rxp = (a2[104] << 8) | a2[105];
		printf("temp    : %.2f C   (raw 0x%04x)\n", t / 256.0, (uint16_t)t);
		printf("Vcc     : %.3f V   (raw 0x%04x)\n", vcc * 0.1 / 1000.0, vcc);
		printf("Tx bias : %.3f mA  (raw 0x%04x)\n", bias * 0.002, bias);
		printf("Tx power: %.1f uW  %.2f dBm (raw 0x%04x)\n", txp * 0.1, dbm_from_uWx10(txp), txp);
		printf("Rx power: %.1f uW  %.2f dBm (raw 0x%04x)\n", rxp * 0.1, dbm_from_uWx10(rxp), rxp);
		printf("A2[96..111]:\n"); hexdump(a2 + 96, 16);
	}
	close(fd);
	return 0;
}
