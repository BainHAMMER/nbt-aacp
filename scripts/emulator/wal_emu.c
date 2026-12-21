/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * wal_emu.c - emulator only: libwal_nvidia.so as nbt_remote uses it (src/remote/nbt_remote.cpp, screenOpen /
 * screenAsk: WalHmiInterface::createPtr() and screenshot(path), a PNG of iDrive's screen). The emulator's own
 * libwal_nvidia.so never answers screenshot() (its frames are drawn on the PC, emulator 2026-12-21), so this one fetches
 * the frame the emulator's window shows, as PNG, from the launcher on the PC (scripts/emulator.py, FRAME_PORT), through
 * QEMU's user network (10.0.2.2 is the PC). scripts/emulator.py builds it and links it where nbt_remote looks.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef FRAME_PORT
#define FRAME_PORT 8879
#endif

static int g_self;

/* wal::WalHmiInterface::createPtr() */
void* _ZN3wal15WalHmiInterface9createPtrEv(void)
{
    return &g_self;
}

/* one fetch of the PNG into path; 1 when it is there */
static int fetch(const char* path)
{
    int done = 0;
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return 0;
    struct timeval tv = {5, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(FRAME_PORT);
    inet_aton("10.0.2.2", &a.sin_addr);
    static const char req[] = "GET /frame.png HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n";
    if (connect(s, (struct sockaddr*)&a, sizeof a) != 0 || send(s, req, sizeof req - 1, 0) != (int)sizeof req - 1) {
        close(s);
        return 0;
    }
    size_t cap = 1 << 20, got = 0;
    char* buf = malloc(cap);
    int n;
    while (buf && (n = recv(s, buf + got, cap - got, 0)) > 0) {
        got += (size_t)n;
        if (got == cap) {
            char* nb = realloc(buf, cap * 2);
            if (!nb) break;
            buf = nb;
            cap *= 2;
        }
    }
    close(s);
    char* body = NULL;
    for (size_t i = 3; buf && i < got; i++)
        if (!memcmp(buf + i - 3, "\r\n\r\n", 4)) { body = buf + i + 1; break; }
    if (body && got > 12 && !memcmp(buf + 9, "200", 3)) {
        char tmp[300];
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            const size_t len = got - (size_t)(body - buf);
            const int ok = write(fd, body, len) == (ssize_t)len;
            close(fd);
            if (ok) done = rename(tmp, path) == 0;
            else unlink(tmp);
        }
    }
    free(buf);
    return done;
}

/* wal::WalHmiInterface::screenshot(const char* path): the PNG into path; nbt_remote waits up to 10 s for it and then
 * holds its pictures up, so a fetch that failed is tried again at once (a few in a hundred did, emulator 2026-12-21) */
void _ZN3wal15WalHmiInterface10screenshotEPKc(void* self, const char* path)
{
    (void)self;
    for (int attempt = 0; attempt < 3 && !fetch(path); attempt++)
        usleep(20000);
}
