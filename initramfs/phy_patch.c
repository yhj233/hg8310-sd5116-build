/*
 * phy_patch.c - SD5116S 内置 PHY 唤醒 + patch 下载器 (initramfs 静态工具)
 *
 * 逆向自 vendor hi_bridge.ko, 按 vendor uni_phy_patch_set 的真实顺序:
 *   pre-pulse         @0x4B10 内部函数: g_dp_SYSCTL_reg_cbb_s +0x34 (物理
 *                     0x14880034) bit12 clear->set 脉冲 + msleep(50),
 *                     chip==4 (SD5116S) 专属分支。U-Boot 冷启动后 PHY 域
 *                     处于压死态 (无应答), 此脉冲释放它 -> MDIO 读活。
 *   set_phy_power     @0x3B58 : 读 BMCR(reg0) 清 bit11 写回 (上电)
 *   do_phy_patch      @0x5F5C : 读 bin, [addr16][cnt16][data*] 记录流, 逐字节写
 *   write_phy_exreg   @0x2DCC : MDIO reg0x1E <- addr16 ; reg0x1D <- data
 *   inner_mdio_write  @0x2BD0 : CMD@+4 = (phy<<2)|(reg<<7)|(val<<12)|3
 *                               STATUS@+0x10 bit0-2 忙, RDATA@+0xC
 *   触发                      : 最后 0x37F8 <- 0x01
 *
 * 用法: phy_patch [phy_addr]     (默认 1)
 *   复位脉冲后读通道才活; patch 下载后回读 BMSR/ID 判定 PHY 存活。
 *   存活返回 0 (init 据此 break 并 rebind switch), 否则返回 2。
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <stdint.h>
#include "phy_patch_blob.h"

#define MDIO_BASE    0x14600000UL
#define MDIO_SIZE    0x100
#define SYSCTL_BASE  0x14880000UL
#define SYSCTL_SIZE  0x1000
#define SYSCTL_DP_RST_34  0x34UL   /* bit12: SD5116S PHY 域复位释放 */

static volatile uint32_t *mdio;
static volatile uint32_t *sysctl;

static void msleep(int ms)
{
    usleep(ms * 1000);
}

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

int main(int argc, char **argv)
{
    int phy = (argc > 1) ? atoi(argv[1]) : 1;
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    mdio = mmap(0, MDIO_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, MDIO_BASE);
    if (mdio == (void *)-1) { perror("mmap mdio"); return 1; }
    sysctl = mmap(0, SYSCTL_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, SYSCTL_BASE);
    if (sysctl == (void *)-1) { perror("mmap sysctl"); return 1; }

    printf("phy_patch: PHY addr=%d, downloading %d records\n",
           phy, PHY_PATCH_SEQ_LEN);

    /*
     * 1. PHY 域复位释放 (vendor 0x4B10 chip==4 分支):
     *    U-Boot 冷启动后 PHY 无应答; 清->置 0x14880034 bit12 + 50ms 唤醒。
     */
    {
        uint32_t v = sysctl[SYSCTL_DP_RST_34 / 4];
        printf("  0x14880034 before pulse: 0x%08X\n", v);
        sysctl[SYSCTL_DP_RST_34 / 4] = v & ~0x1000u;
        usleep(1000);
        sysctl[SYSCTL_DP_RST_34 / 4] = (v & ~0x1000u) | 0x1000u;
        msleep(50);
        printf("  0x14880034 after pulse:  0x%08X\n", sysctl[SYSCTL_DP_RST_34 / 4]);
    }

    /* 2. set_phy_power(1): BMCR bit11 清 (上电) */
    {
        int bmcr = mdio_read(phy, 0);
        mdio_write(phy, 0, bmcr & ~0x0800);
        printf("  power-on: BMCR 0x%04X -> 0x%04X\n", bmcr, bmcr & ~0x0800);
        usleep(2000);
    }

    printf("  pre-patch PHY ID1=0x%04X ID2=0x%04X\n",
           mdio_read(phy, 2), mdio_read(phy, 3));

    /* SEQ 覆盖 0x37F9~FC 门闩 + 0x3800~0x4EF2 patch 程序体 + 尾部触发 */
    for (int i = 0; i < PHY_PATCH_SEQ_LEN; i++) {
        uint16_t addr = phy_patch_seq[2 * i];
        uint16_t val  = phy_patch_seq[2 * i + 1];
        exreg_write(phy, addr, val);
        if ((i & 0x7FF) == 0)
            printf("  patch %d/%d (addr 0x%04X)\n", i, PHY_PATCH_SEQ_LEN, addr);
    }
    /* 触发: 0x37F8 <- 0x01 */
    exreg_write(phy, 0x37F8, 0x0001);
    printf("patch body done, trigger written (0x37F8 = 1)\n");

    sleep(2);

    /* 3. patch 生效后回读 BMSR/ID 判活 */
    int bmsr = mdio_read(phy, 1);
    int bmcr = mdio_read(phy, 0);
    int id1  = mdio_read(phy, 2);
    int id2  = mdio_read(phy, 3);
    printf("after patch: BMCR=0x%04X BMSR=0x%04X ID1=0x%04X ID2=0x%04X\n",
           bmcr, bmsr, id1, id2);
    if ((bmsr || bmcr || id1 || id2)) {
        printf("PHY IS ALIVE (addr %d)\n", phy);
        return 0;
    }
    printf("PHY still reads 0 (addr %d wrong or patch rejected)\n", phy);
    return 2;
}
