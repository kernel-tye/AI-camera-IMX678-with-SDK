/* RTL8201F 寄存器小工具 (经 eth0 的 MII ioctl 读写 PHY 寄存器). 在板子上跑.
 *   phyreg                 读: page0 reg0/1, page7 reg17/18/19
 *   phyreg 7 19 0x0038     写: page7 reg19 = 0x0038 (写完回到 page0)
 * page 选择写在 reg31. 每次操作完都切回 page0, 免得内核读 BMSR 读错页. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <linux/mii.h>
#include <linux/sockios.h>

static int s; static struct ifreq ifr;
static struct mii_ioctl_data *mii(void) { return (struct mii_ioctl_data *)&ifr.ifr_data; }
static int rd(int reg) { mii()->reg_num = reg; if (ioctl(s, SIOCGMIIREG, &ifr) < 0) { perror("SIOCGMIIREG"); exit(1); } return mii()->val_out; }
static void wr(int reg, int v) { mii()->reg_num = reg; mii()->val_in = v; if (ioctl(s, SIOCSMIIREG, &ifr) < 0) { perror("SIOCSMIIREG"); exit(1); } }

int main(int argc, char **argv)
{
    int phy;
    s = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&ifr, 0, sizeof(ifr));
    strcpy(ifr.ifr_name, "eth0");
    if (ioctl(s, SIOCGMIIPHY, &ifr) < 0) { perror("SIOCGMIIPHY"); return 1; }
    phy = mii()->phy_id;
    if (argc == 4) {
        int pg = strtol(argv[1], 0, 0), reg = strtol(argv[2], 0, 0), v = strtol(argv[3], 0, 0);
        wr(31, pg); wr(reg, v); { int back = rd(reg); wr(31, 0); printf("phy %d page %d reg %d <= 0x%04x, readback 0x%04x\n", phy, pg, reg, v, back); }
        return 0;
    }
    {
        int b0 = rd(0), b1 = rd(1), id1 = rd(2), id2 = rd(3), r17, r18, r19;
        wr(31, 7); r17 = rd(17); r18 = rd(18); r19 = rd(19); wr(31, 0);
        printf("phy %d id %04x:%04x  BMCR %04x BMSR %04x (link %s)\n", phy, id1, id2, b0, b1, (b1 & 4) ? "up" : "down");
        printf("page7: r17(custom LED) %04x  r18(EEE LED) %04x  r19(LED func) %04x -> LED_sel=%d customized=%d\n",
               r17, r18, r19, (r19 >> 4) & 3, (r19 >> 3) & 1);
    }
    return 0;
}
