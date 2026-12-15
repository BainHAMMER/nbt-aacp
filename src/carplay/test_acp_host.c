/* nbt_carplay host test: the authentication chip's certificate is read when the iPhone asks for it (cp_acp.c).
 * SPDX-License-Identifier: GPL-3.0-only
 *
 *   gcc -std=gnu99 -Wall -Wextra -Isrc/carplay src/carplay/test_acp_host.c -lpthread -o test_acp
 *   ./test_acp        (exit 0 = every check passed)
 *
 * A fake chip behind open / read / write. While "BMW's iPod driver" uses it, each of our register reads gets the
 * register BMW just read (its version, 0x00) instead of ours: what slog.txt showed at 00:06:24 in JayJay #165's log
 * (car 2026-12-15), where nbt_carplay started while io-fs-media read the chip and sent the iPhone a wrong certificate
 * (aa04). The driver is gone once usb_open has ended it, before the iPhone's aa00.
 */
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int fake_open(const char* path, int flags, ...);
static ssize_t fake_read(int fd, void* buf, size_t n);
static ssize_t fake_write(int fd, const void* buf, size_t n);
static int fake_close(int fd);
#define open fake_open
#define read fake_read
#define write fake_write
#define close fake_close
#include "cp_acp.c"
#undef open
#undef read
#undef write
#undef close

static unsigned char g_chip_cert[908];
static unsigned g_ptr;        /* the chip's register pointer */
static int g_bmw;             /* BMW's iPod driver reads the chip between our pointer write and our read */
static unsigned g_cert_reads; /* our pointer writes to registers 0x30 and up: certificate reads */

static int fake_open(const char* path, int flags, ...)
{
    (void)path;
    (void)flags;
    return 3;
}

static int fake_close(int fd)
{
    (void)fd;
    return 0;
}

static ssize_t fake_write(int fd, const void* buf, size_t n)
{
    (void)fd;
    g_ptr = ((const unsigned char*)buf)[0];
    if (g_ptr >= 0x30)
        ++g_cert_reads;
    if (g_bmw)
        g_ptr = 0x00;
    return (ssize_t)n;
}

static ssize_t fake_read(int fd, void* buf, size_t n)
{
    static const unsigned char version[4] = {0x03, 0x00, 0x02, 0x00};
    unsigned char* out = buf;
    (void)fd;
    memset(out, 0, n);
    if (g_ptr == 0x00)
        memcpy(out, version, n < 4 ? n : 4);
    else if (g_ptr == 0x30)
        put16(out, sizeof(g_chip_cert));
    else if (g_ptr >= 0x31 && (g_ptr - 0x31) * 128 < sizeof(g_chip_cert))
        memcpy(out, g_chip_cert + (g_ptr - 0x31) * 128, n);
    return (ssize_t)n;
}

void say(const char* fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    putchar('\n');
}

long long ms_now(void)
{
    return 0;
}

void put16(unsigned char* p, unsigned v)
{
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

unsigned get16(const unsigned char* p)
{
    return (unsigned)p[0] << 8 | p[1];
}

static int g_fail;

static void check(int ok, const char* what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    g_fail += !ok;
}

int main(void)
{
    const unsigned char* cert = 0;
    unsigned i, n = 0, reads;
    for (i = 0; i < sizeof(g_chip_cert); ++i)
        g_chip_cert[i] = (unsigned char)(i * 7 + 3);

    g_bmw = 1;   /* nbt_carplay starts while BMW's driver authenticates the iPhone in configuration 2 */
    check(acp_open() == 0, "the chip answers at the start");
    check(g_cert_reads == 0, "no certificate register read at the start");
    g_bmw = 0;   /* usb_open ended BMW's driver; the iPhone sends aa00 */
    check(acp_cert(&cert, &n) == 0 && n == sizeof(g_chip_cert) && !memcmp(cert, g_chip_cert, n),
          "the certificate sent is the chip's");
    reads = g_cert_reads;
    check(acp_cert(&cert, &n) == 0 && g_cert_reads == reads && !memcmp(cert, g_chip_cert, n),
          "read once, then kept (AirPlay's auth-setup gets the same)");
    printf("%s\n", g_fail ? "FAILED" : "all passed");
    return g_fail != 0;
}
