/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * Host test of nbt_devices.h (the USB ids, the per-device files, the car's phone list):
 *   gcc -std=gnu99 -Wall -Wextra src/android_auto/test_nbt_devices_host.c -o /tmp/test_nbt_devices && /tmp/test_nbt_devices
 * (exit 0 = every check passed; it writes into /tmp/nbt-tests/devices) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "nbt_devices.h"

static int g_checks, g_failed;
static void check(const char* what, int ok)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        printf("FAIL %s\n", what);
    }
}

static void touch(const char* path)
{
    FILE* f = fopen(path, "w");
    if (f)
        fclose(f);
}

/* one record of the car's list: [enc] name 0, address 02 11 22 33 44 <last>, class, 01, support, state, 01 */
static size_t record(unsigned char* d, int enc, const char* name, unsigned char last, unsigned support)
{
    size_t n = 0;
    const unsigned char tail[15] = {0x02, 0x11, 0x22, 0x33, 0x44, last, 0x7a, 0x02, 0x0c, 0x01, (unsigned char)(support >> 8),
                                    (unsigned char)support, 0x00, 0x99, 0x01};
    if (enc >= 0)
        d[n++] = (unsigned char)enc;
    memcpy(d + n, name, strlen(name) + 1);
    n += strlen(name) + 1;
    memcpy(d + n, tail, 15);
    return n + 15;
}

int main(void)
{
    char id[NBT_USB_ID_MAX + 1], name[NBT_NAME_MAX + 1], kind[16], a[13], text[512], long_name[200];
    const char* dir = "/tmp/nbt-tests/devices";
    const char* bt = "/tmp/nbt-tests/devices/bt";
    struct nbt_bt_phone ph[4];
    unsigned char d[256];
    size_t n;
    int layout = 0;

    mkdir("/tmp/nbt-tests", 0755);
    if (system("rm -rf /tmp/nbt-tests/devices") != 0)
        return 2;

    nbt_usb_id("0123456789ABCDEF01234567", 0x05ac, 0x12a8, id);
    check("id: a serial as it is", !strcmp(id, "0123456789ABCDEF01234567"));
    nbt_usb_id("  ab/cd ef:g\n", 1, 2, id);
    check("id: other characters as _", !strcmp(id, "ab_cd_ef_g"));
    nbt_usb_id("N/A", 0x18d1, 0x4ee1, id);
    check("id: no serial: vendor and product", !strcmp(id, "v18d1p4ee1"));
    nbt_usb_id("", 0x18d1, 0x2d00, id);
    check("id: empty serial: vendor and product", !strcmp(id, "v18d1p2d00"));
    memset(long_name, 'x', 100);
    long_name[100] = 0;
    nbt_usb_id(long_name, 1, 2, id);
    check("id: 64 characters at most", strlen(id) == 64);
    nbt_usb_id("phone.on", 1, 2, id);
    check("id: never ends in .on", !strcmp(id, "phone_on"));
    nbt_usb_id("phone.tmp", 1, 2, id);
    check("id: never ends in .tmp", !strcmp(id, "phone_tmp"));

    check("usb: not learned yet", nbt_usb_read(dir, "abc", name, kind) < 0 && !nbt_usb_on(dir, "abc"));
    check("usb: learned", nbt_usb_write(dir, "abc", " Phone A\t", "iphone") == 1 && !nbt_usb_read(dir, "abc", name, kind) &&
                              !strcmp(name, "Phone A") && !strcmp(kind, "iphone"));
    check("usb: the same again writes nothing", nbt_usb_write(dir, "abc", "Phone A", "iphone") == 0);
    check("usb: a new name", nbt_usb_write(dir, "abc", "Phone B", "iphone") == 1 && !nbt_usb_read(dir, "abc", name, kind) &&
                                 !strcmp(name, "Phone B"));
    check("usb: an unknown kind is none", nbt_usb_write(dir, "def", "", "tablet") == 1 &&
                                              !nbt_usb_read(dir, "def", name, kind) && !name[0] && !kind[0]);
    check("usb: no tmp file left", access("/tmp/nbt-tests/devices/abc.tmp", F_OK) != 0);
    touch("/tmp/nbt-tests/devices/abc.on");
    check("usb: ticked", nbt_usb_on(dir, "abc") && !nbt_usb_on(dir, "def"));

    memset(long_name, 0, sizeof(long_name));
    for (n = 0; n < 40; ++n)
        memcpy(long_name + 2 * n, "\xc3\xa9", 2);   /* 40 two-byte characters: 80 bytes */
    nbt_name_clean(long_name);
    check("name: cut between characters", strlen(long_name) == 64 && (unsigned char)long_name[63] == 0xa9);
    memset(long_name, 0, sizeof(long_name));
    long_name[0] = 'a';
    for (n = 0; n < 40; ++n)
        memcpy(long_name + 1 + 2 * n, "\xc3\xa9", 2);
    nbt_name_clean(long_name);
    check("name: never half a character", strlen(long_name) == 63);

    check("bt: with colons", !nbt_bt_hex("02:11:22:AA:bb:0C", a) && !strcmp(a, "021122aabb0c"));
    check("bt: plain", !nbt_bt_hex("021122AABB0C\n", a) && !strcmp(a, "021122aabb0c"));
    check("bt: not an address", nbt_bt_hex("02:11:22:AA:bb", a) < 0 && nbt_bt_hex("02:11:22:AA:bb:0C:0D", a) < 0 &&
                                    nbt_bt_hex("no address at all", a) < 0);
    check("bt: nothing ticked (no folder)", !nbt_bt_any(bt) && !nbt_bt_on(bt, "021122aabb0c"));
    mkdir(bt, 0755);
    touch("/tmp/nbt-tests/devices/bt/readme.on");
    check("bt: another file is no tick", !nbt_bt_any(bt));
    touch("/tmp/nbt-tests/devices/bt/021122aabb0c.on");
    check("bt: ticked", nbt_bt_any(bt) && nbt_bt_on(bt, "021122aabb0c") && !nbt_bt_on(bt, "021122aabb0d"));

    check("xml: name and serial", !nbt_xml_text("<info><media><name>Tom &amp; Co&apos;s</name></media><usb><serno>00AB</serno>"
                                                "</usb></info>", "name", text, sizeof(text)) && !strcmp(text, "Tom & Co's") &&
                                      !nbt_xml_text("<a><serno>00AB</serno></a>", "serno", text, sizeof(text)) &&
                                      !strcmp(text, "00AB"));
    check("xml: not there", nbt_xml_text("<a><name>x</a>", "name", text, sizeof(text)) < 0 &&
                                nbt_xml_text("", "serno", text, sizeof(text)) < 0);

    /* the car's list: one phone, as seen in the car (name and address made up) */
    d[0] = d[1] = 0;
    n = 2 + record(d + 2, 1, "Phone A", 0x01, 0x0003);
    check("list: one phone", n == 26 && nbt_bt_list_parse(d, n, ph, 4, &layout) == 1 && !strcmp(ph[0].addr, "021122334401") &&
                                 ph[0].support == 3 && !strcmp(ph[0].name, "Phone A"));
    n += record(d + n, 2, "T\xc3\xa9l\xc3\xa9phone B", 0x02, 0x0001);
    check("list: two phones, names with their encoding", nbt_bt_list_parse(d, n, ph, 4, &layout) == 2 && layout == 1 &&
                                                              !strcmp(ph[1].addr, "021122334402") && ph[1].support == 1 &&
                                                              !strcmp(ph[1].name, "T\xc3\xa9l\xc3\xa9phone B"));
    check("list: more phones than room", nbt_bt_list_parse(d, n, ph, 1, 0) == 2);
    d[2] = 2;   /* the other layout: a count, then plain names */
    n = 3 + record(d + 3, -1, "Phone A", 0x01, 0x0003);
    n += record(d + n, -1, "Phone B", 0x02, 0x0013);
    check("list: two phones after a count", nbt_bt_list_parse(d, n, ph, 4, &layout) == 2 && layout == 2 &&
                                                !strcmp(ph[1].name, "Phone B") && ph[1].support == 0x13);
    n = nbt_bt_list_text(ph, 2, text, sizeof(text));
    check("list: its text", n == strlen(text) && !strcmp(text, "021122334401\t0003\tPhone A\n021122334402\t0013\tPhone B\n"));
    check("list: who, without the selections", nbt_bt_list_who(text, long_name, sizeof(long_name)) ==
                                                   strlen("021122334401\tPhone A\n021122334402\tPhone B\n") &&
                                                   !strcmp(long_name, "021122334401\tPhone A\n021122334402\tPhone B\n") &&
                                                   nbt_bt_list_who("", long_name, sizeof(long_name)) == 0 &&
                                                   nbt_bt_list_who("no tabs\n", long_name, sizeof(long_name)) == 0);
    d[0] = d[1] = 0;
    n = 2 + record(d + 2, 1, "Caf\xe9 \xa4", 0x03, 2);   /* ISO 8859-15 */
    check("list: an 8-bit name becomes UTF-8", nbt_bt_list_parse(d, n, ph, 4, 0) == 1 &&
                                                   !strcmp(ph[0].name, "Caf\xc3\xa9 \xe2\x82\xac"));
    {
        static const unsigned char utf16[] = {0, 0, 0, 0, 'P', 0x00, 0xe9, 0, 0};   /* enc 0: "P", e acute, 00 00 */
        memcpy(d, utf16, sizeof(utf16));
        n = sizeof(utf16);
        memcpy(d + n, "\x02\x11\x22\x33\x44\x05\x7a\x02\x0c\x01\x00\x03\x00\x99\x01", 15);
        n += 15;
        check("list: a UTF-16 name", nbt_bt_list_parse(d, n, ph, 4, 0) == 1 && !strcmp(ph[0].name, "P\xc3\xa9") &&
                                         !strcmp(ph[0].addr, "021122334405"));
    }
    check("list: empty", nbt_bt_list_parse(d, 2, ph, 4, 0) == 0);
    memset(d, 0x55, 40);
    check("list: something else", nbt_bt_list_parse(d, 40, ph, 4, 0) < 0 && nbt_bt_list_parse(d, 1, ph, 4, 0) < 0);
    check("list: no phone, no text", nbt_bt_list_text(ph, 0, text, sizeof(text)) == 0 && !text[0]);

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
