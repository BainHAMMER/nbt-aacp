/* nbt_keygen: makes the two RSA-2048 keys of the pair record before an iPhone needs them (docs/CARPLAY.md, "Pairing keys").
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 * (license and the section 7 permission for the head unit's libraries: NOTICE.md, "GPLv3 parts")
 *
 * The keys are the car's and do not depend on the iPhone. nbt_carplay makes a missing one itself (cp_lockdown.c,
 * stored_key), but with the phone already on the line: about a minute, in which some iPhones drop off USB. So the plugin
 * starts this when a key is missing (aa_entry_plugin.cpp, keysStart), and nbt_carplay waits for it before it opens the
 * iPhone (nbt_carplay.c, wait_for_keys). The idea of making them ahead: simex31 (pull request 19).
 *
 * A thread a key, at normal priority: 11 s for both (car 2026-12-17; with a higher one for the first key 13 s). The fast
 * prime search is linked into this program only (scripts/mbedtls_fast_primes.py).
 *
 * A key that is there is never touched. Each is written whole or not at all. KEYGEN_PID is there while it runs.
 *
 * usage: nbt_keygen [--state DIR]        exit status 0: both are there
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/rsa.h"
#include "nbt_keygen.h"

#define LIMIT_S 300   /* 99.9 % are done in 45 s; by then something is wrong: ended, so that nobody waits for good */

static const char* g_dir = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/carplay";

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* the system's random numbers (at the start of the car /dev/urandom may come up after us) and, as it has had little to
 * collect from by then, the jitter of 256 short sleeps on top */
static int random_init(mbedtls_entropy_context* e, mbedtls_ctr_drbg_context* d, const char* name)
{
    unsigned long long c[32];
    int i, k, r = -1;
    for (i = 0; i < 8; ++i) {
        for (k = 0; k < 32; ++k) {
            usleep(1000);
            c[k] = ClockCycles();
        }
        if (mbedtls_entropy_update_manual(e, (const unsigned char*)c, sizeof(c)))
            return -1;
    }
    for (i = 0; i < 60; ++i) {
        r = mbedtls_ctr_drbg_seed(d, mbedtls_entropy_func, e, (const unsigned char*)name, strlen(name));
        if (!r)
            break;
        sleep(1);
    }
    return r;
}

static int save(const char* path, const char* pem)
{
    char tmp[320];
    const size_t n = strlen(pem);
    int fd, ok;
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return -1;
    ok = write(fd, pem, n) == (ssize_t)n && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if (ok && keygen_have(g_dir, strrchr(path, '/') + 1)) {   /* nbt_carplay was quicker: its key stays */
        unlink(tmp);
        return 0;
    }
    if (ok && rename(tmp, path) == 0)
        return 0;
    unlink(tmp);
    return -1;
}

static void* make(void* name)
{
    const long long t0 = now_ms();
    char path[300], pem[4096];
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_pk_context key;
    int r;
    if (keygen_have(g_dir, (const char*)name))
        return 0;
    snprintf(path, sizeof(path), "%s/%s", g_dir, (const char*)name);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_pk_init(&key);
    r = random_init(&entropy, &drbg, (const char*)name);
    if (!r)
        r = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
    if (!r)
        r = mbedtls_rsa_gen_key(mbedtls_pk_rsa(key), mbedtls_ctr_drbg_random, &drbg, 2048, 65537);
    if (!r)
        r = mbedtls_pk_write_key_pem(&key, (unsigned char*)pem, sizeof(pem));
    if (r)
        printf("%s: not made (-0x%04x)\n", (const char*)name, (unsigned)-r);
    else if ((r = save(path, pem)))
        printf("%s: not written: %s\n", path, strerror(errno));
    else
        printf("%s: made in %lld ms\n", (const char*)name, now_ms() - t0);
    mbedtls_platform_zeroize(pem, sizeof(pem));
    mbedtls_pk_free(&key);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return 0;
}

int main(int argc, char** argv)
{
    static char* const names[2] = {KEYGEN_ROOT, KEYGEN_HOST};
    pthread_t t[2];
    pthread_attr_t attr;
    FILE* f;
    int i, n = 0, all;
    if (argc == 3 && !strcmp(argv[1], "--state"))
        g_dir = argv[2];
    else if (argc != 1) {
        fprintf(stderr, "usage: nbt_keygen [--state DIR]\n");
        return 2;
    }
    setvbuf(stdout, 0, _IOLBF, 0);
    if (keygen_running()) {
        printf("one is running already\n");
        return 0;
    }
    f = fopen(KEYGEN_PID ".new", "w");
    if (f) {
        fprintf(f, "%d\n", (int)getpid());
        if (fclose(f) || rename(KEYGEN_PID ".new", KEYGEN_PID))
            unlink(KEYGEN_PID ".new");
    }
    alarm(LIMIT_S);
    mkdir(g_dir, 0700);
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    for (i = 0; i < 2; ++i)
        if (pthread_create(&t[n], &attr, make, names[i]) == 0)
            ++n;
    while (n)
        pthread_join(t[--n], 0);
    all = keygen_have(g_dir, KEYGEN_ROOT) && keygen_have(g_dir, KEYGEN_HOST);
    unlink(KEYGEN_PID);
    return all ? 0 : 1;
}
