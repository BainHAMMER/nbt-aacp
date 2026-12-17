# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Valentin Radu (NOTICE.md, "GPLv3 parts")
"""Copies of three Mbed TLS files for nbt_keygen only (src/carplay/nbt_keygen.c): the same RSA keys, 5 times sooner.

Car 2026-12-17 (Atom, 1.3 GHz), both pairing keys: 59 s with the library as it is, 11 s with these and a thread a key.
  bignum.c       mpi_check_small_factors(): is a candidate divisible by a prime up to 997? The library asks with a
                 constant-time GCD, which took 60 % of the whole time. Here: remainders by products of the same primes, so
                 the same candidates are refused and the same keys come out (src/carplay/test_keygen_host.c).
  bignum_core.c  the library's SSE2 multiplication. Only that: gcc 4.4 cannot compile its other assembly, so
                 MBEDTLS_HAVE_ASM stays off everywhere else (build_all.py, MBEDTLS_DISABLED).
  bn_mul.h       its i386 assembly writes memory and the flags without saying so; here it does.
The library itself stays as it is: every other program links the unchanged files.
"""

NAMES = {"bignum.c": "keygen_bignum.c", "bignum_core.c": "keygen_bignum_core.c", "bn_mul.h": "keygen_bn_mul.h"}


def _once(source, old, new, what):
    if source.count(old) != 1:
        raise ValueError("Mbed TLS %s changed" % what)
    return source.replace(old, new)


def _groups():
    """The primes 3 .. 997 in groups whose product fits 32 bits: [(product, [primes])]."""
    groups, product, group = [], 1, []
    for n in range(3, 998):
        if any(n % d == 0 for d in range(2, int(n ** 0.5) + 1)):
            continue
        if product * n >= 2 ** 32:
            groups.append((product, group))
            product, group = 1, []
        product *= n
        group.append(n)
    return groups + [(product, group)]


def patch_bignum(source):
    start = "    /* We can't directly use mbedtls_mpi_gcd_modinv_odd() because we don't know\n"
    end = "cleanup:\n    mbedtls_mpi_free(&g);\n    return ret;\n}\n"
    if source.count(start) != 1 or source.count("small_primes_limit = 997;") != 1:
        raise ValueError("Mbed TLS bignum.c, mpi_check_small_factors() changed")
    a = source.index(start)
    b = source.index(end, a)
    groups = _groups()
    return source[:a] + """    /* nbt_keygen: X's remainder by each product, then by the product's primes. Not constant-time: the keys are made once,
     * in the car, and what is refused here is thrown away */
    {
        static const struct { uint32_t product; int n; } groups[] = {
            %s };
        static const uint16_t primes[] = {
            %s };
        const uint16_t *p = primes;
        for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); p += groups[i++].n) {
            uint32_t quotient, rest = 0;
            for (size_t k = X->n; k-- > 0;) {
                __asm__ ("divl %%4" : "=a" (quotient), "=d" (rest) : "0" (X->p[k]), "1" (rest), "r" (groups[i].product)
                         : "cc");
            }
            for (int k = 0; k < groups[i].n; k++) {
                if (rest %% p[k] == 0) {
                    ret = MBEDTLS_ERR_MPI_NOT_ACCEPTABLE;
                    goto cleanup;
                }
            }
        }
    }

""" % (",\n            ".join("{ %uU, %d }" % (product, len(group)) for product, group in groups),
       ",\n            ".join(", ".join(map(str, group)) for _, group in groups)) + source[b:]


def patch_core(source):
    return _once(source, '#include "bn_mul.h"\n',
                 '#include "constant_time_internal.h"   /* before MBEDTLS_HAVE_ASM: without its assembly */\n'
                 '#define MBEDTLS_HAVE_ASM\n#define MBEDTLS_HAVE_SSE2\n#include "keygen_bn_mul.h"\n'
                 '#undef MBEDTLS_HAVE_ASM\n', "bignum_core.c")


def patch_bn_mul(source):
    a = source.index("#if defined(__i386__) && defined(__OPTIMIZE__)")
    b = source.index("#endif /* i386 */", a)
    clobbers = ': "eax", "ebx", "ecx", "edx", "esi", "edi"      \\\n'
    if source[a:b].count(clobbers) != 2:
        raise ValueError("Mbed TLS bn_mul.h, the i386 part changed")
    return source[:a] + source[a:b].replace(
        clobbers, ': "eax", "ebx", "ecx", "edx", "esi", "edi", "memory", "cc" \\\n') + source[b:]


PATCHES = {"bignum.c": patch_bignum, "bignum_core.c": patch_core, "bn_mul.h": patch_bn_mul}
