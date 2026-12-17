// wal_fast.hpp - the window server's screenshot packed fast instead of small (nbt_remote --fast, fast=1).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// WalServer reads the screen back and then saves it itself, in its event loop with its lock held, so the screen stands
// still: Texture::savePng (0x805834c) packs the PNG with zlib's slowest setting, 9. Car 2026-12-16: read back after about
// 130 ms, the screen stood still for 1284 to 2065 ms.
// zlib takes what a setting means from a table (configuration_table, libz.so.2): for each of 0..9 four limits and the
// function that packs. Here entry 9 becomes a copy of entry 1, the fastest real one, 12 bytes. WalServer's own code and
// zlib, run on a PC with a picture of iDrive's main menu: 108 ms before, 10 ms after, the same pixels, the file a fifth
// larger. (Entry 0, "stored", does not do: _tr_flush_block still sees the setting 9 and loses the data.)
// The table is data the linker fills in at the start, so it lies in memory that may be written, the process's own copy; it
// is changed through /proc/<pid>/as. Code is not touched (the car refuses that: 2026-12-16, "could not be written").
// Nothing on the disk changes; nbt_remote puts the 12 bytes back when it ends, and a reboot of the head unit does in any
// case. Only done when all of it is what it is in the WalServer and libz.so.2 this was read from, and never while a
// picture is being taken.
#ifndef NBT_REMOTE_WAL_FAST_HPP
#define NBT_REMOTE_WAL_FAST_HPP
#include <stdint.h>
#include <string.h>
#include <string>

namespace walfast {

const uint32_t kCall = 0x805842f;       // savePng: push 9; push eax; call deflateInit_
const uint32_t kSlot = 0x80632e4;       // WalServer's pointer to deflateInit_, filled in at the first call
const uint32_t kStub = 0x804ad1a;       // ... and what is in it before
const uint32_t kInit = 0x41c2, kTable = 0x10b60;   // in libz.so.2: deflateInit_, configuration_table
struct Entry { uint16_t limit[4]; uint32_t function; };

class Memory {   // a process's memory
public:
    virtual ~Memory() {}
    virtual bool read(uint32_t at, void* p, int n) = 0;
    virtual bool write(uint32_t at, const void* p, int n) = 0;
};
enum State { kOther, kNotYet, kAsShipped, kFast };   // kOther: not what we know, hands off; kNotYet: no picture taken yet

inline const Entry& shipped(int i) {   // the functions as they are in the file: deflate_stored, _fast, _slow
    static const Entry t[10] = {
        { { 0, 0, 0, 0 }, 0x3b8f }, { { 4, 4, 8, 4 }, 0x382b }, { { 4, 5, 16, 8 }, 0x382b }, { { 4, 6, 32, 32 }, 0x382b },
        { { 4, 4, 16, 16 }, 0x33fc }, { { 8, 16, 32, 32 }, 0x33fc }, { { 8, 16, 128, 128 }, 0x33fc }, { { 8, 32, 128, 256 }, 0x33fc },
        { { 32, 128, 258, 1024 }, 0x33fc }, { { 32, 258, 258, 4096 }, 0x33fc } };
    return t[i];
}
inline Entry loaded(int i, uint32_t base) { Entry e = shipped(i); e.function += base; return e; }
inline bool same(const Entry& a, const Entry& b) { return !memcmp(a.limit, b.limit, sizeof(a.limit)) && a.function == b.function; }

inline State look(Memory* m, uint32_t* base) {
    uint8_t call[8];
    uint32_t init;
    Entry t[10];
    if (!m->read(kCall, call, 8) || memcmp(call, "\x6a\x09\x50\xe8\xdd\x28\xff\xff", 8) || !m->read(kSlot, &init, 4)) return kOther;
    if (init == kStub) return kNotYet;
    *base = init - kInit;
    if ((*base & 0xFFF) || !m->read(*base + kTable, t, sizeof(t))) return kOther;
    for (int i = 0; i < 9; ++i) if (!same(t[i], loaded(i, *base))) return kOther;
    return same(t[9], loaded(9, *base)) ? kAsShipped : same(t[9], loaded(1, *base)) ? kFast : kOther;
}
// to fast or back: "" or why not
inline std::string set(Memory* m, bool fast) {
    uint32_t base = 0;
    const State want = fast ? kFast : kAsShipped, s = look(m, &base);
    if (s == want || (s == kNotYet && !fast)) return "";
    if (s == kNotYet) return "not yet";
    if (s == kOther) return "another window server or zlib than the ones known";
    const uint32_t at = base + kTable + 9 * (uint32_t)sizeof(Entry);
    const Entry e = loaded(fast ? 1 : 9, base), was = loaded(fast ? 9 : 1, base);
    if (!m->write(at, &e, sizeof(e))) return "its memory could not be written";
    if (look(m, &base) == want) return "";
    m->write(at, &was, sizeof(was));
    return "its memory did not take the change";
}

}   // namespace walfast
#endif
