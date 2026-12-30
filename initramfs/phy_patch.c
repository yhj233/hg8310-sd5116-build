/*
 * phy_patch.c - SD5116S 内置 PHY patch 下载器 (initramfs 静态工具)
 *
 * 逆向自 vendor hi_bridge.ko:
 *   do_phy_patch      @0x5F5C : 读 bin, [addr16][cnt16][data*] 记录流, 逐字节写
 *   write_phy_exreg   @0x2DCC : MDIO reg0x1E <- addr16 ; reg0x1D <- data
 *   inner_mdio_write  @0x2BD0 : CMD@+4 = (phy<<2)|(reg<<7)|(val<<12)|3
 *                               STATUS@+0x10 bit0-2 忙, RDATA@+0xC
 *   触发                      : 最后 0x37F8 <- 0x01
 *
 * 用法: phy_patch [phy_addr]     (默认 1)
 *   写前回读 0x37F9 门闩验证通道; 成功后下载 patch 并触发, 再回读 BMSR。
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <stdint.h>
#include "phy_patch_blob.h"

#define MDIO_BASE   0x14600000UL
#define MDIO_SIZE   0x100

static volatile uint32_t *mdio;

static void mdio_wait(void)
{
    int t = 100000;
    while ((mdio[4] & 7) && t-- > 0)
        ;
}

static void mdio_write(int phy, int reg, int val)
{
    mdio_wait();
    mdio[1] = ((phy & 0x1F) << 2) | ((reg & 0x1F) << 7)
            | ((val & 0xFFFF) << 12) | 3u;
    mdio_wait();
}

static int mdio_read(int phy, int reg)
{
    int t = 100000;
    mdio_wait();
    mdio[1] = ((phy & 0x1F) << 2) | ((reg & 0x1F) << 7) | 1u;
    mdio_wait();
    while ((mdio[4] & 7) && t-- > 0)
        ;
    return mdio[3] & 0xFFFF;
}

static void exreg_write(int phy, uint16_t addr, uint16_t val)
{
    mdio_write(phy, 0x1E, addr);
    mdio_write(phy, 0x1D, val);
}

static int exreg_read(int phy, uint16_t addr)
{
    mdio_write(phy, 0x1E, addr);
    return mdio_read(phy, 0x1D);
}

int main(int argc, char **argv)
{
    int phy = (argc > 1) ? atoi(argv[1]) : 1;
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    mdio = mmap(0, MDIO_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, MDIO_BASE);
    if (mdio == (void *)-1) { perror("mmap"); return 1; }

    printf("phy_patch: PHY addr=%d\n", phy);

    /* 通道验证: 写门闩 0x37F9 <- 0xbd 再回读 */
    exreg_write(phy, 0x37F9, 0x00BD);
    int rb = exreg_read(phy, 0x37F9);
    printf("exreg probe: wrote 0x00BD to 0x37F9, read back 0x%04X\n", rb);
    if (rb != 0x00BD) {
        printf("exreg channel DEAD - wrong phy addr or bus down\n");
        return 2;
    }

    /* 补齐门闩剩余 3 字节 */
    exreg_write(phy, 0x37FA, 0x0038);
    exreg_write(phy, 0x37FB, 0x0000);
    exreg_write(phy, 0x37FC, 0x0039);

    /* 下载 patch: SEQ 是 (addr16, byte) 流 */
    for (int i = 0; i < PHY_PATCH_SEQ_LEN; i++) {
        uint16_t addr = phy_patch_seq[2 * i];
        uint16_t val  = phy_patch_seq[2 * i + 1];
        exreg_write(phy, addr, val);
        if ((i & 0x3FF) == 0)
            printf("  patch %d/%d (addr 0x%04X)\n", i, PHY_PATCH_SEQ_LEN, addr);
    }
    printf("patch body done\n");

    /* 触发: 0x37F8 <- 0x01 */
    exreg_write(phy, 0x37F8, 0x0001);
    printf("trigger written (0x37F8 = 1)\n");

    sleep(1);

    /* 验证: 回读 BMSR (reg1) */
    int bmsr = mdio_read(phy, 1);
    int bmcr = mdio_read(phy, 0);
    int id1  = mdio_read(phy, 2);
    int id2  = mdio_read(phy, 3);
    printf("after patch: BMCR=0x%04X BMSR=0x%04X ID1=0x%04X ID2=0x%04X\n",
           bmcr, bmsr, id1, id2);
    if (bmsr || id1 || id2)
        printf("PHY IS ALIVE\n");
    else
        printf("PHY still reads 0\n");
    return 0;
}
