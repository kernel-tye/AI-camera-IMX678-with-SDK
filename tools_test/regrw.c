/* regrw: 读写 32 位物理寄存器(板上没有 devmem/bspmm). 用法: regrw <地址> [值] */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
int main(int argc, char **argv)
{
    unsigned long a, pg; volatile unsigned int *p; void *m; int fd;
    if (argc < 2) { fprintf(stderr, "用法: regrw <addr> [val]\n"); return 2; }
    a = strtoul(argv[1], 0, 0); pg = a & ~0xFFFUL;
    fd = open("/dev/mem", O_RDWR | O_SYNC); if (fd < 0) { perror("/dev/mem"); return 1; }
    m = mmap(0, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pg); if (m == MAP_FAILED) { perror("mmap"); return 1; }
    p = (volatile unsigned int *)((char *)m + (a - pg));
    if (argc > 2) { *p = (unsigned int)strtoul(argv[2], 0, 0); }
    printf("0x%08lx = 0x%08x\n", a, *p);
    return 0;
}
