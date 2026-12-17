/* wal_grab.h - the screen out of the window server's memory while it waits in open() (nbt_remote).
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * WalServerInterface::screenshot (0x8051d2a) reads the screen back with glReadPixels, turns a copy of it over, opens the
 * file it was asked to write, packs and writes the PNG, and tells who asked. The screen stands still for all of it, most of
 * it for the PNG (car 2026-12-16: the file appeared after 110 ms, the rest took 230 ms with zlib's fastest setting, 1.2 to
 * 1.9 s with its own). So nbt_remote gives it a path that it serves itself (a QNX resource manager): WalServer waits in
 * open() for our answer, and what it has read back lies in its memory. Found here from its stack:
 *
 *   [L]      0x80586f1   where open() returns to, in the function that opens and saves (0x80586d0)
 *   [L+4]    path, 0x101, 0666, (a word)
 *   [L+20]   saved ebx, esi = the picture, ebp = screenshot's frame
 *   [L+32]   0x8051e9c   where that returns to, in screenshot(); the picture again, the path again
 *   frame    +8 the WalServerInterface (nv_screen.hpp goes on from there)
 *   picture  +4 width, +8 height; the frame - 0x20: its buffer: +4 size, +8 the pixels, RGBA, from the bottom
 *
 * Then the picture's height is set to 1, in that variable on its stack, which is gone a moment later, and open() gets an
 * error: WalServer's PNG has one row and takes no time. (Not 0: then it packs from a pointer it never set, and crashes.)
 * Nothing else in it is changed. Every value is checked first.
 * Plain C without any library: the test runs it inside WalServer's own code on a PC.
 */
#ifndef NBT_REMOTE_WAL_GRAB_H
#define NBT_REMOTE_WAL_GRAB_H

typedef int (*wal_read_fn)(void* user, unsigned at, void* to, unsigned n);   /* 1: n bytes read */
struct wal_picture { unsigned width, height, pixels, height_at, server; };   /* server: the WalServerInterface */
enum { WAL_STACK = 4096 };   /* as far as open() may have gone */

/* sp: the waiting thread's stack pointer, stack: the WAL_STACK bytes (or fewer, n) there; 0, or what was not as expected */
static const char* wal_find(wal_read_fn read, void* user, const unsigned* stack, unsigned n, unsigned path_at, struct wal_picture* out)
{
    unsigned i, buffer[3], size[2], ref;
    for (i = 0; i + 11 <= n / 4; ++i) {
        const unsigned* const l = stack + i;
        if (l[0] != 0x80586f1 || l[2] != 0x101 || l[3] != 0666 || l[8] != 0x8051e9c)
            continue;
        if (l[6] != l[9] || l[7] - 0x58 != l[9] || l[1] != l[10] || (path_at && l[1] != path_at))
            return "its stack is another one";
        if (!read(user, l[9] + 4, size, 8) || !read(user, l[7] - 0x20, &ref, 4) || !read(user, ref, buffer, 12) || !read(user, l[7] + 8, &out->server, 4))
            return "its picture cannot be read";
        if (size[0] < 16 || size[0] > 4096 || size[1] < 16 || size[1] > 4096 || buffer[1] != size[0] * size[1] * 4 || !buffer[2])
            return "its picture is another one";
        out->width = size[0];
        out->height = size[1];
        out->pixels = buffer[2];
        out->height_at = l[9] + 8;
        return 0;
    }
    return "it does not wait where expected";
}

#endif
