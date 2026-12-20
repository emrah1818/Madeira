// SPDX-License-Identifier: GPL-3.0-or-later
/* Host test of the shop hooks in shopmod.c on Linux x86-64: two functions with
 * the game's first bytes (Windows calling convention) serve files from a
 * folder; shopmod.c hooks them through its trampolines as in the game.
 * The output file holds the whole buffer the game got (table + zero padding).
 * usage: shopmod-hooktest <archive folder> <path in archive> <out file> */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

/* the few Windows bits shopmod.c needs */
typedef long long INT_PTR; typedef unsigned long DWORD; typedef void *HANDLE; typedef size_t SIZE_T;
typedef pthread_mutex_t CRITICAL_SECTION; typedef long LONG;
static volatile LONG log_force;
static LONG InterlockedIncrement(volatile LONG *p) { return __sync_add_and_fetch(p, 1); }
static LONG InterlockedDecrement(volatile LONG *p) { return __sync_sub_and_fetch(p, 1); }
#define MEM_COMMIT 0
#define MEM_RESERVE 0
#define PAGE_EXECUTE_READWRITE 0
static void InitializeCriticalSection(CRITICAL_SECTION *c)
{ pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(c, &a); }
static void EnterCriticalSection(CRITICAL_SECTION *c) { pthread_mutex_lock(c); }
static void LeaveCriticalSection(CRITICAL_SECTION *c) { pthread_mutex_unlock(c); }
static HANDLE GetProcessHeap(void) { return NULL; }
static void *HeapAlloc(HANDLE h, DWORD f, SIZE_T n) { return malloc(n); }
static int HeapFree(HANDLE h, DWORD f, void *p) { free(p); return 1; }
static HANDLE GetCurrentProcess(void) { return NULL; }
static int FlushInstructionCache(HANDLE h, const void *p, SIZE_T n) { __builtin___clear_cache((char *)p, (char *)p + n); return 1; }
static void *VirtualAlloc(void *a, SIZE_T n, DWORD t, DWORD p)
{ void *m = mmap(NULL, n, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); return m == MAP_FAILED ? NULL : m; }
static void write_bytes(unsigned char *at, const void *src, SIZE_T len)
{
    long pg = sysconf(_SC_PAGESIZE); unsigned char *s = (unsigned char *)((size_t)at & ~(pg - 1));
    mprotect(s, at + len - s, PROT_READ | PROT_WRITE | PROT_EXEC);
    memcpy(at, src, len); __builtin___clear_cache((char *)at, (char *)at + len);
}
static void hlog(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); }

#define SHOPMOD_HOSTTEST
#define SM_ABI __attribute__((ms_abi))
#include "../shopmod.c"

static const char *archive;
SM_ABI INT_PTR fake_size_impl(void *p1, const char *path, long long *size, void *p4);
SM_ABI unsigned char fake_read_impl(const char *path, void *buf, unsigned size);
SM_ABI INT_PTR game_getsize(void *p1, const char *path, long long *size, void *p4, int p5);
SM_ABI unsigned char game_readfile(const char *path, void *buf, unsigned size);
__asm__(
    ".text\n.globl game_readfile\ngame_readfile:\n"
    ".byte 0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x81,0xEC,0xB0,0x01,0x00,0x00\n"
    "call fake_read_impl\n"
    "add $0x1b0, %rsp\npop %r15\npop %r14\npop %r12\nret\n"
    ".globl game_getsize\ngame_getsize:\n"
    ".byte 0x48,0x89,0x5C,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57\n"
    ".byte 0x48,0x8D,0xAC,0x24,0x00,0xFF,0xFF,0xFF,0x48,0x81,0xEC,0xC0,0x02,0x00,0x00\n"
    "call fake_size_impl\n"
    "add $0x2c0, %rsp\npop %r15\npop %r14\npop %r13\npop %r12\npop %rdi\npop %rsi\npop %rbp\nmov 8(%rsp), %rbx\nret\n");

static void fname(char *out, const char *path)
{
    int i; sprintf(out, "%s/%s", archive, path);
    for (i = 0; out[i]; i++) if (out[i] == '\\') out[i] = '/';
}
SM_ABI INT_PTR fake_size_impl(void *p1, const char *path, long long *size, void *p4)
{
    char f[512]; FILE *fp; fname(f, path);
    if (p1 != (void *)0x1234) { puts("FAIL: argument 1 lost"); exit(1); }
    if (!(fp = fopen(f, "rb"))) return 0;
    fseek(fp, 0, SEEK_END); *size = ftell(fp); fclose(fp); return 1;
}
SM_ABI unsigned char fake_read_impl(const char *path, void *buf, unsigned size)
{
    char f[512]; FILE *fp; size_t n; fname(f, path);
    if (!(fp = fopen(f, "rb"))) return 0;
    n = fread(buf, 1, size, fp); fclose(fp);
    if (n != size) { printf("FAIL: game read asked for %u bytes, file has %zu\n", size, n); exit(1); }
    return 1;
}

int main(int argc, char **argv)
{
    long long size = 0; void *buf = NULL; FILE *fp; int round;
    if (argc < 4) return 2;
    archive = argv[1];
    InitializeCriticalSection(&sm_lock);
    sm_read_orig = (sm_readfile_fn)sm_hook((unsigned char *)game_readfile, 13, (void *)sm_read_hook);
    sm_size_orig = (sm_getsize_fn)sm_hook((unsigned char *)game_getsize, 16, (void *)sm_size_hook);
    for (round = 0; round < 2; round++)   /* the second time comes from the cache */
    {
        if (!game_getsize((void *)0x1234, argv[2], &size, NULL, 0)) { puts("no such file"); return 1; }
        free(buf); buf = malloc(size);
        if (!game_readfile(argv[2], buf, (unsigned)size)) { puts("read failed"); return 1; }
        printf("%s: %lld bytes\n", argv[2], size);
    }
    {   /* the table, then only zeros up to the reported size */
        const unsigned char *b = buf; long long end = size;
        while (end > 0 && !b[end - 1]) end--;
        end = (end + 7) & ~7ll;   /* the table ends 8-aligned or on its own last byte */
        fp = fopen(argv[3], "wb"); fwrite(buf, 1, size, fp); fclose(fp);
        printf("reported %lld bytes, data up to %lld\n", size, end);
    }
    return 0;
}
