/* ============================================================================
 *  TianYuan IMX678 Web + SD Card OTA Upgrade Module (/dev/mtd5 "user" only)
 *  Safety layers:
 *    1. Hardcoded /dev/mtd5 + verify /sys/class/mtd/mtd5/name == "user"
 *    2. Refuse while recording / timelapse / another OTA is active
 *    3. Validate SquashFS 4.0 superblock (magic "hsqs", v4.0, block, comp, size)
 *    4. Full SHA-256 integrity check against browser-computed digest before erase
 *    5. mlock() every /opt/ VMA from /proc/self/maps so erasing mtd5 never SIGBUS
 *    6. Full SHA-256 readback verification of /dev/mtd5 before reboot(RB_AUTOBOOT)
 * ============================================================================ */
#ifndef CAM_OTA_H
#define CAM_OTA_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/time.h>

#define OTA_MTD_DEV       "/dev/mtd5"
#define OTA_MTD_NAME_PATH "/sys/class/mtd/mtd5/name"
#define OTA_TMP_PATH      "/tmp/ota.sq"
#define OTA_MIN_BYTES     (1024u * 1024u)
#define OTA_MAX_BYTES     (22020096u)

/* Minimal MTD ABI (matches mtdwrite.c, avoids mtd/mtd-user.h dependency) */
struct ota_mtd_info_user {
    uint8_t  type;
    uint32_t flags;
    uint32_t size;
    uint32_t erasesize;
    uint32_t writesize;
    uint32_t oobsize;
    uint64_t padding;
};
struct ota_erase_info_user {
    uint32_t start;
    uint32_t length;
};
#define OTA_MEMGETINFO _IOR('M', 1, struct ota_mtd_info_user)
#define OTA_MEMERASE   _IOW('M', 2, struct ota_erase_info_user)

/* ---------- Pure C SHA-256 ---------- */
typedef struct {
    uint32_t h[8];
    uint64_t bits;
    uint8_t  buf[64];
    size_t   len;
} ota_sha256_ctx;

static const uint32_t g_ota_sha_k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static inline uint32_t ota_rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static void ota_sha256_block(ota_sha256_ctx *c, const uint8_t b[64])
{
    uint32_t w[64], a, bv, cv, d, e, f, g, h, t1, t2;
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)b[i*4] << 24) | ((uint32_t)b[i*4+1] << 16) |
               ((uint32_t)b[i*4+2] << 8) | (uint32_t)b[i*4+3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ota_rotr32(w[i-15], 7) ^ ota_rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = ota_rotr32(w[i-2], 17) ^ ota_rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a = c->h[0]; bv = c->h[1]; cv = c->h[2]; d = c->h[3];
    e = c->h[4]; f  = c->h[5]; g  = c->h[6]; h = c->h[7];
    for (i = 0; i < 64; i++) {
        uint32_t S1 = ota_rotr32(e, 6) ^ ota_rotr32(e, 11) ^ ota_rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        t1 = h + S1 + ch + g_ota_sha_k[i] + w[i];
        uint32_t S0 = ota_rotr32(a, 2) ^ ota_rotr32(a, 13) ^ ota_rotr32(a, 22);
        uint32_t maj = (a & bv) ^ (a & cv) ^ (bv & cv);
        t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = cv; cv = bv; bv = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += bv; c->h[2] += cv; c->h[3] += d;
    c->h[4] += e; c->h[5] += f;  c->h[6] += g;  c->h[7] += h;
}

static void ota_sha256_init(ota_sha256_ctx *c)
{
    c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u; c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu; c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
    c->bits = 0; c->len = 0;
}

static void ota_sha256_update(ota_sha256_ctx *c, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    c->bits += (uint64_t)n * 8u;
    if (c->len > 0) {
        size_t take = 64u - c->len;
        if (take > n) { take = n; }
        memcpy(c->buf + c->len, p, take);
        c->len += take; p += take; n -= take;
        if (c->len == 64u) { ota_sha256_block(c, c->buf); c->len = 0; }
    }
    while (n >= 64u) {
        ota_sha256_block(c, p);
        p += 64u; n -= 64u;
    }
    if (n > 0) {
        memcpy(c->buf, p, n);
        c->len = n;
    }
}

static void ota_sha256_hex(ota_sha256_ctx *c, char hex[65])
{
    static const char hd[] = "0123456789abcdef";
    uint64_t bits = c->bits;
    uint8_t pad = 0x80u;
    ota_sha256_update(c, &pad, 1);
    pad = 0;
    while (c->len != 56u) { ota_sha256_update(c, &pad, 1); }
    uint8_t be[8];
    int i;
    for (i = 7; i >= 0; i--) { be[i] = (uint8_t)(bits & 0xffu); bits >>= 8; }
    ota_sha256_update(c, be, 8);
    for (i = 0; i < 8; i++) {
        hex[i*8 + 0] = hd[(c->h[i] >> 28) & 0xf]; hex[i*8 + 1] = hd[(c->h[i] >> 24) & 0xf];
        hex[i*8 + 2] = hd[(c->h[i] >> 20) & 0xf]; hex[i*8 + 3] = hd[(c->h[i] >> 16) & 0xf];
        hex[i*8 + 4] = hd[(c->h[i] >> 12) & 0xf]; hex[i*8 + 5] = hd[(c->h[i] >> 8)  & 0xf];
        hex[i*8 + 6] = hd[(c->h[i] >> 4)  & 0xf]; hex[i*8 + 7] = hd[(c->h[i])       & 0xf];
    }
    hex[64] = '\0';
}

/* ---------- OTA Global State ---------- */
static pthread_mutex_t g_ota_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int    g_ota_busy = 0;
static char            g_ota_state[24] = "idle";
static int             g_ota_pct = 0;
static char            g_ota_msg[192] = "就绪";
static char            g_ota_sha256[65] = "";
static unsigned long   g_ota_size = 0;
static int             g_ota_auto_reboot = 1;

static void ota_set_state(const char *st, int pct, const char *msg)
{
    pthread_mutex_lock(&g_ota_lock);
    snprintf(g_ota_state, sizeof(g_ota_state), "%s", st);
    g_ota_pct = pct;
    snprintf(g_ota_msg, sizeof(g_ota_msg), "%s", msg);
    pthread_mutex_unlock(&g_ota_lock);
}

static uint16_t ota_le16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t ota_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t ota_le64(const uint8_t *p) {
    return (uint64_t)ota_le32(p) | ((uint64_t)ota_le32(p + 4) << 32);
}

/* Verify mtd5 partition identity & query geometry */
static int ota_check_mtd(struct ota_mtd_info_user *mi, char *err, size_t ecap)
{
    char name[32] = "";
    FILE *f = fopen(OTA_MTD_NAME_PATH, "r");
    if (f == NULL) {
        snprintf(err, ecap, "无法读取 %s", OTA_MTD_NAME_PATH);
        return -1;
    }
    if (fgets(name, sizeof(name), f) == NULL) { name[0] = '\0'; }
    fclose(f);
    while (strlen(name) > 0 && (name[strlen(name)-1] == '\n' || name[strlen(name)-1] == '\r')) {
        name[strlen(name)-1] = '\0';
    }
    if (strcmp(name, "user") != 0) {
        snprintf(err, ecap, "分区名校验失败: mtd5=\"%s\" (期望 \"user\")，拒绝刷写", name);
        return -1;
    }
    int fd = open(OTA_MTD_DEV, O_RDONLY);
    if (fd < 0) {
        snprintf(err, ecap, "无法打开 %s: %s", OTA_MTD_DEV, strerror(errno));
        return -1;
    }
    if (ioctl(fd, OTA_MEMGETINFO, mi) != 0) {
        snprintf(err, ecap, "MEMGETINFO 失败: %s", strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    if (mi->size == 0 || mi->erasesize == 0 || mi->size > OTA_MAX_BYTES) {
        snprintf(err, ecap, "mtd5 几何异常: size=%u erasesize=%u", mi->size, mi->erasesize);
        return -1;
    }
    return 0;
}

/* Validate SquashFS 4.0 image on disk + compute its SHA-256 */
static int ota_validate_image(const char *path, uint32_t max_mtd_sz, const char *expect_sha,
                              unsigned long *out_sz, char out_sha[65], char *err, size_t ecap)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        snprintf(err, ecap, "镜像文件不存在");
        return -1;
    }
    if (st.st_size < (off_t)OTA_MIN_BYTES) {
        snprintf(err, ecap, "固件文件过小 (%ld 字节，需 >= 1MB)", (long)st.st_size);
        return -1;
    }
    if ((uint64_t)st.st_size > (uint64_t)max_mtd_sz) {
        snprintf(err, ecap, "固件超过 mtd5 容量 (%ld > %u 字节)", (long)st.st_size, max_mtd_sz);
        return -1;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        snprintf(err, ecap, "打开镜像失败: %s", strerror(errno));
        return -1;
    }
    uint8_t hdr[96];
    ssize_t rn = read(fd, hdr, sizeof(hdr));
    if (rn < (ssize_t)sizeof(hdr)) {
        close(fd);
        snprintf(err, ecap, "读取 SquashFS 头部失败");
        return -1;
    }
    /* SquashFS 4.0 LE superblock:
     * 0..3: "hsqs" (0x73717368), 4..7: inodes, 12..15: block_size,
     * 20..21: compression_id (1=gzip,4=xz), 28..29: s_major(4), 30..31: s_minor(0),
     * 40..47: bytes_used */
    if (memcmp(hdr, "hsqs", 4) != 0) {
        close(fd);
        snprintf(err, ecap, "不是有效的 SquashFS 固件包 (魔数错误)");
        return -1;
    }
    uint32_t inodes = ota_le32(hdr + 4);
    uint32_t blksz  = ota_le32(hdr + 12);
    uint16_t comp   = ota_le16(hdr + 20);
    uint16_t major  = ota_le16(hdr + 28);
    uint16_t minor  = ota_le16(hdr + 30);
    uint64_t used   = ota_le64(hdr + 40);
    if (major != 4 || minor != 0) {
        close(fd);
        snprintf(err, ecap, "SquashFS 版本不匹配 (%u.%u，需 4.0)", major, minor);
        return -1;
    }
    if (inodes < 10 || blksz < 4096 || blksz > 1048576 || (blksz & (blksz - 1)) != 0) {
        close(fd);
        snprintf(err, ecap, "SquashFS 结构参数异常 (inodes=%u blk=%u)", inodes, blksz);
        return -1;
    }
    if (comp != 4 && comp != 1) {
        close(fd);
        snprintf(err, ecap, "不支持的 SquashFS 压缩格式 (id=%u，仅支持 xz/gzip)", comp);
        return -1;
    }
    if (used < 4096 || used > (uint64_t)st.st_size) {
        close(fd);
        snprintf(err, ecap, "SquashFS 文件可能被截断 (bytes_used=%llu > file=%ld)",
                 (unsigned long long)used, (long)st.st_size);
        return -1;
    }
    /* Compute full file SHA-256 */
    lseek(fd, 0, SEEK_SET);
    ota_sha256_ctx ctx;
    ota_sha256_init(&ctx);
    uint8_t *buf = (uint8_t *)malloc(65536);
    if (buf == NULL) { close(fd); snprintf(err, ecap, "内存不足"); return -1; }
    unsigned long tot = 0;
    while ((rn = read(fd, buf, 65536)) > 0) {
        ota_sha256_update(&ctx, buf, (size_t)rn);
        tot += (unsigned long)rn;
    }
    free(buf);
    close(fd);
    if (rn < 0 || tot != (unsigned long)st.st_size) {
        snprintf(err, ecap, "读取固件计算 SHA-256 失败");
        return -1;
    }
    ota_sha256_hex(&ctx, out_sha);
    if (expect_sha != NULL && expect_sha[0] != '\0') {
        if (strlen(expect_sha) != 64 || strcasecmp(expect_sha, out_sha) != 0) {
            snprintf(err, ecap, "SHA-256 校验失败 (收到 %.12s… != 期望 %.12s…)", out_sha, expect_sha);
            return -1;
        }
    }
    *out_sz = tot;
    return 0;
}

/* Pin all /opt/ mapped executable & shared library pages in RAM before erasing /dev/mtd5!
 * Prevents SquashFS page-fault SIGBUS while HTTP server keeps answering /otastatus. */
static void ota_lock_opt_vmas(void)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (f == NULL) { return; }
    char line[512];
    int cnt = 0;
    unsigned long kb = 0;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (strstr(line, " /opt/") == NULL) { continue; }
        unsigned long s = 0, e = 0;
        if (sscanf(line, "%lx-%lx", &s, &e) == 2 && e > s) {
            if (mlock((const void *)(uintptr_t)s, (size_t)(e - s)) == 0) {
                cnt++;
                kb += (e - s) / 1024ul;
            }
        }
    }
    fclose(f);
    printf("[ota] mlock pinned %d /opt VMAs (%lu KB)\n", cnt, kb);
    fflush(stdout);
}

static void *ota_reboot_thread(void *arg)
{
    int delay_ms = (int)(intptr_t)arg;
    if (delay_ms > 0) { usleep((useconds_t)delay_ms * 1000u); }
    sync();
    umount2("/tmp/sd", MNT_DETACH);
    sync();
    reboot(RB_AUTOBOOT);
    return NULL;
}

static void *ota_worker_thread(void *arg)
{
    (void)arg;
    struct ota_mtd_info_user mi;
    char err[160] = "";
    int fi = -1, fd = -1;
    uint8_t *buf = NULL;

    ota_lock_opt_vmas();
    if (ota_check_mtd(&mi, err, sizeof(err)) != 0) {
        ota_set_state("error", 0, err);
        g_ota_busy = 0;
        return NULL;
    }

    fi = open(OTA_TMP_PATH, O_RDONLY);
    if (fi < 0) {
        ota_set_state("error", 0, "打开临时镜像 /tmp/ota.sq 失败");
        g_ota_busy = 0;
        return NULL;
    }
    fd = open(OTA_MTD_DEV, O_RDWR);
    if (fd < 0) {
        close(fi);
        ota_set_state("error", 0, "打开 /dev/mtd5 失败");
        g_ota_busy = 0;
        return NULL;
    }
    buf = (uint8_t *)malloc(65536);
    if (buf == NULL) {
        close(fi); close(fd);
        ota_set_state("error", 0, "内存分配失败");
        g_ota_busy = 0;
        return NULL;
    }

    /* Phase 1: Erase whole /dev/mtd5 (0% -> 45%) */
    uint32_t total_blks = mi.size / mi.erasesize;
    struct ota_erase_info_user ei;
    ei.length = mi.erasesize;
    uint32_t blk = 0;
    printf("[ota] erasing %s (%u bytes, %u blocks)...\n", OTA_MTD_DEV, mi.size, total_blks);
    for (ei.start = 0; ei.start < mi.size; ei.start += mi.erasesize, blk++) {
        if (ioctl(fd, OTA_MEMERASE, &ei) != 0) {
            char em[160];
            snprintf(em, sizeof(em), "擦除 Flash @0x%x 失败: %s（请勿断电并重试）", ei.start, strerror(errno));
            ota_set_state("error", (int)(blk * 45u / (total_blks ? total_blks : 1)), em);
            goto out_fail;
        }
        if ((blk & 3u) == 0 || blk + 1u == total_blks) {
            char m[128];
            int pct = (int)((blk + 1u) * 45u / (total_blks ? total_blks : 1));
            snprintf(m, sizeof(m), "正在擦除 Flash (%u / %u 块)…", blk + 1u, total_blks);
            ota_set_state("erasing", pct, m);
        }
    }

    /* Phase 2: Write image from offset 0 (45% -> 88%) */
    lseek(fd, 0, SEEK_SET);
    lseek(fi, 0, SEEK_SET);
    unsigned long tot = 0, img_sz = g_ota_size;
    ssize_t n;
    printf("[ota] writing %lu bytes to %s...\n", img_sz, OTA_MTD_DEV);
    while ((n = read(fi, buf, 65536)) > 0) {
        uint8_t *p = buf;
        ssize_t left = n;
        while (left > 0) {
            ssize_t w = write(fd, p, (size_t)left);
            if (w <= 0) {
                char em[160];
                snprintf(em, sizeof(em), "写入 Flash 失败 @%lu: %s（请勿断电并重试）", tot, strerror(errno));
                ota_set_state("error", 45 + (int)(tot * 43ul / (img_sz ? img_sz : 1)), em);
                goto out_fail;
            }
            p += w; left -= w; tot += (unsigned long)w;
        }
        char m[128];
        int pct = 45 + (int)(tot * 43ul / (img_sz ? img_sz : 1));
        snprintf(m, sizeof(m), "正在写入固件 (%.1f / %.1f MB)…",
                 (double)tot / 1048576.0, (double)img_sz / 1048576.0);
        ota_set_state("writing", pct, m);
    }
    if (n < 0 || tot != img_sz) {
        ota_set_state("error", 88, "读取镜像不完整，写入中止（请勿断电并重试）");
        goto out_fail;
    }
    fsync(fd);

    /* Phase 3: Readback SHA-256 verification (88% -> 100%) */
    lseek(fd, 0, SEEK_SET);
    ota_sha256_ctx ctx;
    ota_sha256_init(&ctx);
    unsigned long rd = 0;
    printf("[ota] verifying readback SHA-256 (%lu bytes)...\n", img_sz);
    while (rd < img_sz) {
        size_t want = (img_sz - rd > 65536ul) ? 65536u : (size_t)(img_sz - rd);
        ssize_t r = read(fd, buf, want);
        if (r <= 0) {
            ota_set_state("error", 90, "回读 Flash 失败！请勿断电并重新上传固件刷写");
            goto out_fail;
        }
        ota_sha256_update(&ctx, buf, (size_t)r);
        rd += (unsigned long)r;
        char m[128];
        int pct = 88 + (int)(rd * 11ul / (img_sz ? img_sz : 1));
        snprintf(m, sizeof(m), "回读校验 SHA-256 (%.1f / %.1f MB)…",
                 (double)rd / 1048576.0, (double)img_sz / 1048576.0);
        ota_set_state("checking", pct, m);
    }
    char rb_sha[65];
    ota_sha256_hex(&ctx, rb_sha);
    printf("[ota] readback sha256=%s (expect %s)\n", rb_sha, g_ota_sha256);
    if (strcasecmp(rb_sha, g_ota_sha256) != 0) {
        char em[192];
        snprintf(em, sizeof(em), "回读校验失败 (%.12s != %.12s)！请勿断电，立刻重试刷写！", rb_sha, g_ota_sha256);
        ota_set_state("error", 99, em);
        goto out_fail;
    }

    free(buf);
    close(fi);
    close(fd);
    unlink(OTA_TMP_PATH);

    ota_set_state("done", 100, "固件校验 100% 通过！相机将在 2 秒后重启…");
    printf("[ota] FLASH + SHA256 READBACK 100%% OK! Rebooting in 2s...\n");
    fflush(stdout);
    if (g_ota_auto_reboot) {
        usleep(2000000);
        sync();
        umount2("/tmp/sd", MNT_DETACH);
        sync();
        reboot(RB_AUTOBOOT);
    }
    g_ota_busy = 0;
    return NULL;

out_fail:
    if (buf) { free(buf); }
    if (fi >= 0) { close(fi); }
    if (fd >= 0) { close(fd); }
    g_ota_busy = 0;
    return NULL;
}

static void ota_http_json_status(int fd, int code, const char *json)
{
    char hdr[256];
    int blen = (int)strlen(json);
    const char *st = (code == 200) ? "200 OK" : (code == 409 ? "409 Conflict" : "400 Bad Request");
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.0 %s\r\nContent-Type: application/json; charset=utf-8\r\n"
        "Content-Length: %d\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n",
        st, blen);
    if (write(fd, hdr, (size_t)hn) > 0) { (void)write(fd, json, (size_t)blen); }
}

/* Detect candidate OTA squashfs file on mounted SD card */
static void ota_find_sd_image(char *name_out, size_t ncap, unsigned long *sz_out)
{
    static const char *cands[] = { "user.squashfs", "tianyuan_ota.squashfs", "ota.squashfs" };
    size_t i;
    name_out[0] = '\0';
    *sz_out = 0;
    for (i = 0; i < sizeof(cands)/sizeof(cands[0]); i++) {
        char full[128];
        struct stat st;
        snprintf(full, sizeof(full), "/tmp/sd/%s", cands[i]);
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode) &&
            st.st_size >= (off_t)OTA_MIN_BYTES && st.st_size <= (off_t)OTA_MAX_BYTES) {
            snprintf(name_out, ncap, "%s", cands[i]);
            *sz_out = (unsigned long)st.st_size;
            return;
        }
    }
}

static void cam_http_ota_status(int fd)
{
    char body[768], st[24], msg[192], sha[65], sd_file[64];
    unsigned long sz, sd_sz = 0;
    int pct, busy;
    pthread_mutex_lock(&g_ota_lock);
    snprintf(st, sizeof(st), "%s", g_ota_state);
    pct = g_ota_pct;
    snprintf(msg, sizeof(msg), "%s", g_ota_msg);
    snprintf(sha, sizeof(sha), "%s", g_ota_sha256);
    sz = g_ota_size;
    busy = g_ota_busy;
    pthread_mutex_unlock(&g_ota_lock);
    ota_find_sd_image(sd_file, sizeof(sd_file), &sd_sz);
    snprintf(body, sizeof(body),
        "{\"busy\":%d,\"state\":\"%s\",\"pct\":%d,\"msg\":\"%s\",\"size\":%lu,"
        "\"sha256\":\"%s\",\"ver\":\"%s %s\",\"mtd_max\":%u,"
        "\"sd_file\":\"%s\",\"sd_size\":%lu}",
        busy, st, pct, msg, sz, sha, __DATE__, __TIME__, OTA_MAX_BYTES, sd_file, sd_sz);
    ota_http_json_status(fd, 200, body);
}

static int ota_check_camera_idle(char *err, size_t ecap)
{
    int tl_on = 0, tl_cnt = 0, tl_next = 0;
    tl_evf_snap(&tl_on, &tl_cnt, &tl_next);
    if (g_rec_on) {
        snprintf(err, ecap, "正在录像中，请先停止录像再升级固件");
        return -1;
    }
    if (tl_on) {
        snprintf(err, ecap, "正在延时摄影中，请先停止再升级固件");
        return -1;
    }
    return 0;
}

static int ota_start_from_tmp(const char *expect_sha, int dry, char *resp, size_t rcap)
{
    struct ota_mtd_info_user mi;
    char err[192] = "", sha[65] = "";
    unsigned long img_sz = 0;

    if (ota_check_mtd(&mi, err, sizeof(err)) != 0) {
        unlink(OTA_TMP_PATH);
        ota_set_state("error", 0, err);
        snprintf(resp, rcap, "{\"ok\":0,\"err\":\"%s\"}", err);
        return -1;
    }
    ota_set_state("verifying", 0, "正在校验 SquashFS 头部与 SHA-256…");
    if (ota_validate_image(OTA_TMP_PATH, mi.size, expect_sha, &img_sz, sha, err, sizeof(err)) != 0) {
        unlink(OTA_TMP_PATH);
        ota_set_state("error", 0, err);
        snprintf(resp, rcap, "{\"ok\":0,\"err\":\"%s\"}", err);
        return -1;
    }
    if (dry) {
        unlink(OTA_TMP_PATH);
        ota_set_state("idle", 0, "预检通过 (dry-run)");
        snprintf(resp, rcap,
            "{\"ok\":1,\"dry\":1,\"size\":%lu,\"sha256\":\"%s\",\"mtd_size\":%u,\"erasesize\":%u,\"msg\":\"校验全部通过 (演练模式未写入Flash)\"}",
            img_sz, sha, mi.size, mi.erasesize);
        return 0;
    }
    pthread_mutex_lock(&g_ota_lock);
    g_ota_size = img_sz;
    snprintf(g_ota_sha256, sizeof(g_ota_sha256), "%s", sha);
    g_ota_auto_reboot = 1;
    pthread_mutex_unlock(&g_ota_lock);
    ota_set_state("erasing", 1, "校验通过，准备擦写 Flash…");

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, ota_worker_thread, NULL) != 0) {
        pthread_attr_destroy(&attr);
        unlink(OTA_TMP_PATH);
        ota_set_state("error", 0, "创建刷写线程失败");
        snprintf(resp, rcap, "{\"ok\":0,\"err\":\"创建刷写线程失败\"}");
        return -1;
    }
    pthread_attr_destroy(&attr);
    snprintf(resp, rcap, "{\"ok\":1,\"size\":%lu,\"sha256\":\"%s\",\"msg\":\"校验通过，正在刷写 /dev/mtd5…\"}", img_sz, sha);
    return 0;
}

/* Parse Content-Length from HTTP header block */
static long ota_parse_content_length(const char *hdr, int hdr_len)
{
    const char *p = hdr;
    const char *end = hdr + hdr_len;
    while (p < end) {
        const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
        size_t l = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (l > 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
            return strtol(p + 15, NULL, 10);
        }
        if (!nl) { break; }
        p = nl + 1;
    }
    return -1;
}

/* POST /ota?sha256=<64hex>&dry=0|1  (raw binary body = user.squashfs) */
static void cam_http_ota_upload(int fd, const char *req, int req_len, int body_off)
{
    char expect_sha[80] = "", dry_s[8] = "", err[192] = "", resp[384] = "";
    int dry = 0;

    if (g_ota_busy) {
        ota_http_json_status(fd, 409, "{\"ok\":0,\"err\":\"已有固件升级正在进行中\"}");
        return;
    }
    if (ota_check_camera_idle(err, sizeof(err)) != 0) {
        snprintf(resp, sizeof(resp), "{\"ok\":0,\"err\":\"%s\"}", err);
        ota_http_json_status(fd, 409, resp);
        return;
    }
    cam_qparam(req, "sha256", expect_sha, sizeof(expect_sha));
    cam_qparam(req, "dry", dry_s, sizeof(dry_s));
    dry = (atoi(dry_s) == 1);

    long clen = ota_parse_content_length(req, body_off);
    if (clen < (long)OTA_MIN_BYTES || clen > (long)OTA_MAX_BYTES) {
        snprintf(resp, sizeof(resp),
            "{\"ok\":0,\"err\":\"固件大小无效 (%ld 字节，需在 1MB ~ %.1fMB 之间)\"}",
            clen, (double)OTA_MAX_BYTES / 1048576.0);
        ota_http_json_status(fd, 400, resp);
        return;
    }

    g_ota_busy = 1;
    ota_set_state("receiving", 0, "正在接收固件上传…");

    struct timeval tv;
    tv.tv_sec = 30; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    /* Support curl's "Expect: 100-continue" without a 1s stall */
    if (req_len == body_off && strstr(req, "100-continue") != NULL) {
        const char *c100 = "HTTP/1.1 100 Continue\r\n\r\n";
        (void)write(fd, c100, strlen(c100));
    }

    int fo = open(OTA_TMP_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fo < 0) {
        g_ota_busy = 0;
        ota_set_state("error", 0, "创建临时文件 /tmp/ota.sq 失败");
        ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"无法创建 /tmp/ota.sq\"}");
        return;
    }

    long got = 0;
    int init_body = req_len - body_off;
    if (init_body > 0) {
        if (init_body > clen) { init_body = (int)clen; }
        if (write(fo, req + body_off, (size_t)init_body) != init_body) {
            close(fo); unlink(OTA_TMP_PATH); g_ota_busy = 0;
            ota_set_state("error", 0, "写入临时文件失败");
            ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"写入临时文件失败\"}");
            return;
        }
        got += init_body;
    }

    uint8_t *buf = (uint8_t *)malloc(65536);
    if (buf == NULL) {
        close(fo); unlink(OTA_TMP_PATH); g_ota_busy = 0;
        ota_set_state("error", 0, "内存不足");
        ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"内存不足\"}");
        return;
    }
    while (got < clen) {
        long rem = clen - got;
        size_t want = (rem > 65536) ? 65536u : (size_t)rem;
        ssize_t r = read(fd, buf, want);
        if (r <= 0) {
            free(buf); close(fo); unlink(OTA_TMP_PATH); g_ota_busy = 0;
            ota_set_state("error", 0, "上传中断或超时");
            ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"上传中断或超时\"}");
            return;
        }
        uint8_t *p = buf;
        ssize_t left = r;
        while (left > 0) {
            ssize_t w = write(fo, p, (size_t)left);
            if (w <= 0) {
                free(buf); close(fo); unlink(OTA_TMP_PATH); g_ota_busy = 0;
                ota_set_state("error", 0, "写入临时文件失败");
                ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"写入临时文件失败\"}");
                return;
            }
            p += w; left -= w;
        }
        got += r;
    }
    free(buf);
    close(fo);

    int rc = ota_start_from_tmp(expect_sha, dry, resp, sizeof(resp));
    if (rc != 0 || dry) { g_ota_busy = 0; }
    ota_http_json_status(fd, (rc == 0) ? 200 : 400, resp);
}

/* GET /otasd?yes=1&dry=0|1 — copy firmware from SD card to /tmp/ota.sq and flash */
static void cam_http_ota_sd(int fd, const char *req)
{
    char yes_s[8] = "", dry_s[8] = "", sd_file[64] = "", err[192] = "", resp[384] = "";
    unsigned long sd_sz = 0;
    cam_qparam(req, "yes", yes_s, sizeof(yes_s));
    cam_qparam(req, "dry", dry_s, sizeof(dry_s));
    int dry = (atoi(dry_s) == 1);

    if (atoi(yes_s) != 1 && !dry) {
        ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"需要 yes=1 确认\"}");
        return;
    }
    if (g_ota_busy) {
        ota_http_json_status(fd, 409, "{\"ok\":0,\"err\":\"已有固件升级正在进行中\"}");
        return;
    }
    if (ota_check_camera_idle(err, sizeof(err)) != 0) {
        snprintf(resp, sizeof(resp), "{\"ok\":0,\"err\":\"%s\"}", err);
        ota_http_json_status(fd, 409, resp);
        return;
    }
    ota_find_sd_image(sd_file, sizeof(sd_file), &sd_sz);
    if (sd_file[0] == '\0') {
        ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"SD 卡根目录未发现 user.squashfs / tianyuan_ota.squashfs\"}");
        return;
    }

    g_ota_busy = 1;
    ota_set_state("receiving", 0, "正在从 SD 卡读取固件到内存…");
    char src_path[128];
    snprintf(src_path, sizeof(src_path), "/tmp/sd/%s", sd_file);
    int fi = open(src_path, O_RDONLY);
    int fo = open(OTA_TMP_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    uint8_t *buf = (uint8_t *)malloc(65536);
    if (fi < 0 || fo < 0 || buf == NULL) {
        if (fi >= 0) close(fi);
        if (fo >= 0) close(fo);
        if (buf) free(buf);
        unlink(OTA_TMP_PATH);
        g_ota_busy = 0;
        ota_set_state("error", 0, "从 SD 卡复制固件失败");
        ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"从 SD 卡复制固件失败\"}");
        return;
    }
    ssize_t n;
    while ((n = read(fi, buf, 65536)) > 0) {
        if (write(fo, buf, (size_t)n) != n) { n = -1; break; }
    }
    free(buf); close(fi); close(fo);
    if (n < 0) {
        unlink(OTA_TMP_PATH);
        g_ota_busy = 0;
        ota_set_state("error", 0, "从 SD 卡读取固件出错");
        ota_http_json_status(fd, 400, "{\"ok\":0,\"err\":\"从 SD 卡读取固件出错\"}");
        return;
    }

    int rc = ota_start_from_tmp("", dry, resp, sizeof(resp));
    if (rc != 0 || dry) { g_ota_busy = 0; }
    ota_http_json_status(fd, (rc == 0) ? 200 : 400, resp);
}

/* GET /reboot?yes=1 — clean sync + SD unmount + kernel hard reboot (RB_AUTOBOOT) */
static void cam_http_reboot(int fd, const char *req)
{
    char yes_s[8] = "";
    cam_qparam(req, "yes", yes_s, sizeof(yes_s));
    if (atoi(yes_s) != 1) {
        cam_http_text(fd, "需要 yes=1 确认");
        return;
    }
    if (g_ota_busy) {
        cam_http_text(fd, "正在升级固件，禁止重启");
        return;
    }
    cam_http_text(fd, "正在重启相机（预计 30~40 秒恢复）…");
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_create(&th, &attr, ota_reboot_thread, (void *)(intptr_t)600);
    pthread_attr_destroy(&attr);
}

#endif /* CAM_OTA_H */
