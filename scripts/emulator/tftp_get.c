/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * tftp_get.c - emulator only: fetches one file from QEMU's user network TFTP server (10.0.2.2, the -netdev user
 * tftp= folder, scripts/emulator.py) into the guest. The emulator's image cannot hold nbt_remote (it stopped at the
 * kernel's start 2.9 MB larger, emulator 2026-12-21), so it comes over the network at boot. Built and started by
 * scripts/emulator.py (QNX toolchain).
 *
 *   tftp_get SERVER NAME OUT     RFC 1350, octet mode, 512-byte blocks; 0 on success
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#define TRIES 5

int main(int argc, char** argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: tftp_get SERVER NAME OUT\n");
        return 2;
    }
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(69);
    if (s < 0 || inet_aton(argv[1], &to.sin_addr) == 0) {
        perror("tftp_get: socket");
        return 1;
    }
    unsigned char req[300];
    const size_t nl = strlen(argv[2]);
    if (nl > 200) return 2;
    req[0] = 0;
    req[1] = 1;   /* RRQ */
    memcpy(req + 2, argv[2], nl + 1);
    memcpy(req + 3 + nl, "octet", 6);
    const size_t rl = 9 + nl;
    const int out = open(argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (out < 0) {
        perror(argv[3]);
        return 1;
    }
    unsigned char last[4];   /* the packet to send again on a timeout: the request, then the last ACK */
    const unsigned char* again = req;
    size_t again_len = rl;
    unsigned expect = 1;
    long total = 0;
    struct sockaddr_in from;
    int tries = 0;
    sendto(s, req, rl, 0, (struct sockaddr*)&to, sizeof to);
    for (;;) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(s, &r);
        struct timeval tv = {2, 0};
        if (select(s + 1, &r, 0, 0, &tv) <= 0) {
            if (++tries > TRIES) {
                fprintf(stderr, "tftp_get: no answer from %s\n", argv[1]);
                return 1;
            }
            sendto(s, again, again_len, 0, (struct sockaddr*)&to, sizeof to);
            continue;
        }
        unsigned char pkt[4 + 512];
        socklen_t fl = sizeof from;
        const int n = recvfrom(s, pkt, sizeof pkt, 0, (struct sockaddr*)&from, &fl);
        if (n < 4) continue;
        const unsigned op = pkt[0] << 8 | pkt[1], block = pkt[2] << 8 | pkt[3];
        if (op == 5) {
            fprintf(stderr, "tftp_get: %s: %.*s\n", argv[2], n - 4, (const char*)pkt + 4);
            return 1;
        }
        if (op != 3) continue;
        to.sin_port = from.sin_port;   /* the server's transfer port */
        if (block == (expect & 0xFFFF)) {
            if (write(out, pkt + 4, (size_t)(n - 4)) != n - 4) {
                perror(argv[3]);
                return 1;
            }
            total += n - 4;
            ++expect;
        }
        last[0] = 0;
        last[1] = 4;   /* ACK */
        last[2] = pkt[2];
        last[3] = pkt[3];
        sendto(s, last, 4, 0, (struct sockaddr*)&to, sizeof to);
        again = last;
        again_len = 4;
        tries = 0;
        if (n - 4 < 512 && block == ((expect - 1) & 0xFFFF)) break;
    }
    close(out);
    printf("tftp_get: %s: %ld bytes\n", argv[2], total);
    return 0;
}
