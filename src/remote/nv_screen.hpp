// nv_screen.hpp - the screen straight from the GPU, without the window server (nbt_remote).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// glReadPixels in WalServer fetches the screen in 80 pieces of 6 lines (the driver's staging memory has 64 KB, half of it is
// used at a time) and waits for the GPU after each; the screen stands still for all of them, 107 to 139 ms (car 2026-12-16).
// But what is on the screen lies in the GPU's memory, in buffers with a handle, and the driver lets another process use such
// a buffer: the window server gets the programs' windows this way (NvGpuImageExport / Import, NvRmDupObject). So the GPU
// copies the buffer in front for us, in a channel of our own, all at once. WalServer is only read, and waits for nothing.
//
// Where the buffer is (WalServer, libEGL, libnvgpu of the car's firmware, read 2026-12-16):
//   WalServerInterface  +0x2f8 its EGLSurface: kind << 27 (6: a surface) | index
//   libEGL              GOT (base + 0x202c0) + 0x228: -> handles: +0xc -> the table of objects, +0x14 how many
//   surface             +0 its handle, +0x78 the images, +0xa8 how many, +0xac the one shown, +0xb0 the one being drawn,
//                       +0xd4 how it swaps (2: always shows image 0; 3, 4: the next one)
//   libEGL              GOT + 0x224: -> its state: +0x370 counts the swaps: nothing new on the screen while it stays
//   image               +0 device (+0x24 its client), +4 memory: +8 size, +0xc flags, +0x10 handle, +0x18 address; +0x34 format,
//                       +0x38 layout, +0x3a levels, +0x40 width, +0x42 height, +0x44 depth, +0x58 12 bytes more
// The libraries are compared with the ones this was read from (sum()); others: not this way. The first pictures are compared
// with the window server's (Match), which also tells the order of the colours and the lines.
#ifndef NBT_REMOTE_NV_SCREEN_HPP
#define NBT_REMOTE_NV_SCREEN_HPP

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "frame.hpp"
#ifdef __QNX__
#include <dlfcn.h>
#include <fcntl.h>
#include <sched.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#endif
#include "nv_read.h"

namespace nv {

typedef int (*read_fn)(void* user, unsigned at, void* to, unsigned n);   // 1: n bytes read
enum { kMaxImages = 12, kEglSwap = 0xc4e0, kEglGot = 0x202c0, kSwapSlot = 0x80633c4 };

inline uint32_t sum(const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u;
    return h;
}
struct Part { uint32_t at, n, sum; };
inline const Part* eglParts() { static const Part p[] = { { 0x7b50, 0x46, 0x471f66ce }, { 0xc7b8, 0x88, 0x414fb820 }, { 0xc841, 0x51, 0x12bfe25a }, { 0xcad7, 0x35, 0xb28271f8 }, { 0x11010, 0x88, 0xe65cf296 }, { 0, 0, 0 } }; return p; }
inline const Part* gpuParts() { static const Part p[] = { { 0x6970, 0x9b, 0xdbb9a854 }, { 0x6af0, 0x169, 0x899a7d82 }, { 0xbc20, 0x36, 0xf1b338d5 }, { 0xbf00, 0x21d, 0x9998ca34 }, { 0xc640, 0x2f5, 0x4ad92f92 }, { 0x8790, 0x29d, 0xad388091 }, { 0, 0, 0 } }; return p; }
inline const Part* bltParts() { static const Part p[] = { { 0xdd0, 0x1f8, 0xf5d097af }, { 0x1440, 0xc0, 0x8080563b }, { 0x1880, 0x4f0, 0x99dc2e03 }, { 0x2620, 0x7d, 0x4e697a6b }, { 0x2790, 0x570, 0xdf41cb21 }, { 0x2e00, 0x5f9, 0xfb3bd90e }, { 0, 0, 0 } }; return p; }
inline bool same(read_fn read, void* user, uint32_t base, const Part* p) {
    std::vector<char> b;
    for (; p->n; ++p) {
        b.resize(p->n);
        if (!read(user, base + p->at, &b[0], p->n) || sum(&b[0], p->n) != p->sum) return false;
    }
    return true;
}

// what NvGpuImageImport takes, as NvGpuImageExport fills it
struct Desc {
    uint32_t flags, client, memory, size, address[2], format;
    uint16_t layout, levels, w, h, depth, zero;
    uint32_t shown;        // 1: also for the display; we only copy
    uint32_t more[3];
    uint32_t spare[2];
};
inline const char* exportImage(read_fn read, void* user, uint32_t image, Desc* d) {
    uint32_t i[0x88 / 4];
    memset(d, 0, sizeof(*d));
    if (!image || (image & 3) || !read(user, image, i, sizeof(i)) || !i[0] || !read(user, i[0] + 0x24, &d->client, 4)) return "an image of its surface cannot be read";
    d->flags = i[4] & 1;
    d->size = i[3];
    d->memory = i[5];
    d->address[0] = i[7];
    d->address[1] = i[8];
    d->format = i[13];
    d->layout = (uint16_t)i[14];
    d->levels = (uint16_t)(i[14] >> 16);
    d->w = (uint16_t)i[16];
    d->h = (uint16_t)(i[16] >> 16);
    d->depth = (uint16_t)i[17];
    memcpy(d->more, i + 22, 12);
    if (!d->client || !d->memory || d->w < 16 || d->w > 4096 || d->h < 16 || d->h > 4096 || d->format >> 24 != 31 || d->size < (uint32_t)d->w * d->h * 4) return "an image of its surface is another kind";
    return 0;
}
// the window server's surface, once; then its image in front, for every picture
class Surface {
public:
    Surface() : at_(0), kind_(0), count_(0), state_(0) {}
    std::string text() const { char b[60]; snprintf(b, sizeof(b), "%u buffers, kind %u", (unsigned)count_, (unsigned)kind_); return b; }
    const char* open(read_fn read, void* user, uint32_t server) {
        uint32_t swap, handle, table, head[6], object, own;
        at_ = 0;
        if (!read(user, kSwapSlot, &swap, 4) || !read(user, server + 0x2f8, &handle, 4)) return "its surface cannot be read";
        const uint32_t egl = swap - kEglSwap;
        if ((egl & 0xFFF) || !same(read, user, egl, eglParts())) return "its libEGL is another one";
        if (handle >> 27 != 6) return "it has no surface";
        if (!read(user, egl + kEglGot + 0x228, &table, 4) || !read(user, table, head, sizeof(head)) || (handle & 0x3FFF) >= head[5] ||
            !read(user, head[3] + 4 * (handle & 0x3FFF), &object, 4) || (object & 1) || !read(user, object, &own, 4) || own != handle) return "its surface is not where expected";
        if (!read(user, egl + kEglGot + 0x224, &state_, 4) || !read(user, state_ + 0x370, &own, 4)) return "its count of frames is not where expected";
        at_ = object;
        return 0;
    }
    const char* front(read_fn read, void* user, uint32_t* image) {
        uint32_t s[(0xd8 - 0x78) / 4];   // from +0x78
        if (!at_ || !read(user, at_ + 0x78, s, sizeof(s))) return "its surface cannot be read";
        const uint32_t count = s[12], shown = s[13], drawn = s[14], kind = s[23];
        kind_ = kind;
        count_ = count;
        if (kind < 2 || kind > 4 || (kind != 2 && (count < 1 || count > kMaxImages || shown >= count || drawn >= count))) return "its surface is another kind";
        *image = s[kind == 2 ? 0 : shown];
        return *image ? 0 : "its surface has no image";
    }
    bool frames(read_fn read, void* user, uint32_t* n) const { return at_ && read(user, state_ + 0x370, n, 4); }   // how many it has shown
private:
    uint32_t at_, kind_, count_, state_;
};

// a pixel of the copied buffer -> frame::Image's, in one of 4 ways: bit 0: red and blue the other way round, bit 1: from the bottom
// r: the part, in the buffer's lines; back: where it is in the picture
inline frame::Rect convert(const uint32_t* raw, int way, const frame::Rect& r, frame::Image* out) {
    const size_t w = (size_t)out->w;
    const int top = way & 2 ? out->h - r.y - r.h : r.y;
    for (int y = 0; y < r.h; ++y) {
        const uint32_t* const l = raw + w * (size_t)(r.y + y) + r.x;
        uint32_t* const o = &out->px[w * (size_t)(way & 2 ? out->h - 1 - r.y - y : r.y + y) + (size_t)r.x];
        if (way & 1) for (int x = 0; x < r.w; ++x) { const uint32_t p = l[x]; o[x] = 0xFF000000u | (p & 0xFF00u) | (p >> 16 & 0xFFu) | (p & 0xFFu) << 16; }
        else for (int x = 0; x < r.w; ++x) o[x] = l[x] | 0xFF000000u;
    }
    return frame::Rect(r.x, top, r.w, r.h);
}
inline void convert(const uint32_t* raw, int way, frame::Image* out) {
    out->px.resize((size_t)out->w * (size_t)out->h);
    convert(raw, way, out->all(), out);
}
// The next picture (now, in the buffer's order) against the one before: as QOI, all of the screen from the top, what is the same
// as pixels that stay; before becomes now. One pass over both: reading the memory is what takes the time (car 2026-12-16:
// 45 ms for copying, comparing, converting, copying and packing one after the other). Nothing new: "".
inline std::string difference(std::vector<uint32_t>* before, const uint32_t* now, int way, int w, int h, frame::Rect* changed, std::vector<uint8_t>* room) {
    const size_t n = (size_t)w * (size_t)h;
    if (before->size() != n) {   // none yet: all of it is another
        before->resize(n);
        for (size_t i = 0; i < n; ++i) (*before)[i] = ~now[i];
    }
    if (room->size() < n * 4 + 16) room->resize(n * 4 + 16);
    frame::Qoi q(&(*room)[0]);
    uint32_t same = 0;
    int x1 = w, x2 = 0, y1 = h, y2 = 0;
    for (int y = 0; y < h; ++y) {
        const size_t row = (size_t)w * (size_t)(way & 2 ? h - 1 - y : y);
        const uint32_t* const a = now + row;
        uint32_t* const b = &(*before)[row];
        for (int x = 0; x < w;) {
            const int from = x;
            if (w - x >= 16) x += 16 * (int)nv_same64(a + x, b + x, (unsigned long)(w - x) / 16);
            while (x < w && a[x] == b[x]) ++x;
            same += (uint32_t)(x - from);
            if (x == w) break;
            if (same) { q.stay(same); same = 0; }
            if (x < x1) x1 = x;
            if (y < y1) y1 = y;
            y2 = y + 1;
            do {
                const uint32_t p = b[x] = a[x];
                q.put(way & 1 ? 0xFF000000u | (p & 0xFF00u) | (p >> 16 & 0xFFu) | (p & 0xFFu) << 16 : p | 0xFF000000u);
                ++x;
            } while (x < w && a[x] != b[x]);
            if (x > x2) x2 = x;
        }
    }
    *changed = x2 ? frame::Rect(x1, y1, x2 - x1, y2 - y1) : frame::Rect();
    return x2 ? q.text() : "";
}
// which of the 4 ways makes the window server's own picture out of it; -1: none does, or it cannot be told on this one
inline int match(const uint32_t* raw, const frame::Image& own, int* best) {
    int way = -1, most = 0, next = 0, n = 0;
    *best = 0;
    if (own.px.empty()) return -1;
    for (int k = 0; k < 4; ++k) {
        frame::Image m;
        m.w = own.w;
        m.h = own.h;
        convert(raw, k, &m);
        int good = 0;
        n = 0;
        for (size_t i = 0; i < m.px.size(); i += 3, ++n) good += m.px[i] == own.px[i];
        if (good > most) { next = most; most = good; way = k; }
        else if (good > next) next = good;
    }
    *best = (int)(100LL * most / n);
    return *best >= 97 && most - next > n / 200 ? way : -1;
}

#ifdef __QNX__
inline int ms() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int)(t.tv_sec % 100000 * 1000 + t.tv_nsec / 1000000); }
// The copier's memory seen a second time, cached: the driver maps it uncached whatever it is asked for, and the CPU then reads
// it at 25 MB/s, 98 of a picture's 133 ms (car 2026-12-16). 0: not possible. What is there: nv_forget() first.
inline const char* cachedView(uint32_t cpu, uint32_t size) {
    if ((cpu | size) & 0xFFF) return 0;
    char* const base = (char*)mmap64(0, size, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_LAZY | MAP_NOINIT, NOFD, 0);
    if (base == (char*)MAP_FAILED) return 0;
    bool ok = true;
    for (uint32_t at = 0; ok && at < size;) {
        off64_t phys = 0;
        size_t n = 0;
        ok = mem_offset64((const void*)(cpu + at), NOFD, size - at, &phys, &n) == 0 && !(phys & 0xFFF) && n >= 0x1000;
        n &= ~(size_t)0xFFF;
        if (n > size - at) n = size - at;
        ok = ok && mmap64(base + at, n, PROT_READ, MAP_SHARED | MAP_PHYS | MAP_FIXED, NOFD, phys) == (void*)(base + at);
        at += (uint32_t)n;
    }
    // is it the same memory? a number of its own in every page
    for (uint32_t at = 0; ok && at < size; at += 0x1000) *(volatile uint32_t*)(cpu + at) = 0x5A000000u + at;
    if (ok) nv_forget(base, size);
    for (uint32_t at = 0; ok && at < size; at += 0x1000) ok = *(volatile uint32_t*)(base + at) == 0x5A000000u + at;
    if (ok) return base;
    munmap(base, size);
    return 0;
}
// The GPU's side, with the car's libnvgpu and libnvblt. One thread only. take(): 0 or what failed.
class Copier {
public:
    Copier() : code_(0), view_(0), device_(0), channel_(0), blt_(0) { memset(&staging_, 0, sizeof(staging_)); }
    int code() const { return code_; }   // the driver's, of what failed
    const std::string& note() const { return note_; }        // how fast its memory is read
    const char* open(read_fn read, void* user) {   // read: of our own memory
        void* const gpu = dlopen("libnvgpu.so", RTLD_NOW | RTLD_GLOBAL);
        void* const blt = gpu ? dlopen("libnvblt.so", RTLD_NOW | RTLD_GLOBAL) : 0;
        if (!blt) return "libnvgpu and libnvblt cannot be loaded";
        clientAccess_ = (int (*)(void**))dlsym(gpu, "NvGpuClientAccess");
        deviceAccess_ = (int (*)(void**, void*, int))dlsym(gpu, "NvGpuDeviceAccess");
        channelCreate_ = (int (*)(void**, void*, int, int, int, int, int))dlsym(gpu, "NvGpuChannelCreate");
        import_ = (int (*)(void**, void*, const Desc*))dlsym(gpu, "NvGpuImageImport");
        decRef_ = (void (*)(void**))dlsym(gpu, "NvGpuImageDecRef");
        alloc_ = (int (*)(void*, int, int, int, uint32_t, int, int, int, uint32_t, void*, int))dlsym(gpu, "NvGpuMemoryAlloc");
        map_ = (int (*)(void*, void*))dlsym(gpu, "NvGpuMemoryMap");
        bltCreate_ = (int (*)(void**, void*))dlsym(blt, "NvBltCreate");
        toUser_ = (int (*)(void*, uint32_t, uint32_t, void*, uint32_t, uint32_t, void*, uint32_t, uint32_t))dlsym(blt, "NvBltHardwareToUser2D");
        if (!clientAccess_ || !deviceAccess_ || !channelCreate_ || !import_ || !decRef_ || !alloc_ || !map_ || !bltCreate_ || !toUser_) return "libnvgpu or libnvblt lacks a function";
        if (!same(read, user, (uint32_t)import_ - 0x6af0, gpuParts()) || !same(read, user, (uint32_t)bltCreate_ - 0x1440, bltParts())) return "libnvgpu or libnvblt is another one";
        void* client = 0;
        if ((code_ = clientAccess_(&client)) != 0 || !client) return "no access to the GPU";
        if ((code_ = deviceAccess_(&device_, client, 0)) != 0 || !device_) return "no access to the GPU's device";
        if ((code_ = channelCreate_(&channel_, device_, 3, 0, 0x1000, 0x100, 0x40)) != 0 || !channel_) return "no GPU channel";   // as libEGL's
        if ((code_ = bltCreate_(&blt_, channel_)) != 0 || !blt_) return "no GPU copier";
        return 0;
    }
    // px: the pixels, until the next time with the same half (0, 1), so one can be looked at while the other is filled; raw: room
    // for them, one for each half, not always used
    const char* take(const Desc& d, int half, std::vector<uint32_t>* raw, const uint32_t** px) {
        if (const char* err = room((uint32_t)d.w * d.h * 8)) return err;
        void* image = 0;
        for (size_t i = 0; i < images_.size() && !image; ++i) if (!memcmp(&images_[i].d, &d, sizeof(d))) image = images_[i].image;
        if (!image) {
            if (images_.size() >= kMaxImages) { for (size_t i = 0; i < images_.size(); ++i) decRef_(&images_[i].image); images_.clear(); }
            if ((code_ = import_(&image, device_, &d)) != 0 || !image) return "the driver does not let us use its image";
            const Known k = { d, image };
            images_.push_back(k);
        }
        raw->resize((size_t)d.w * d.h);
        const uint32_t n = (uint32_t)raw->size() * 4;
        const uint32_t at = half ? staging_.size / 2 : 0;
        const char* const view = view_ ? view_ + at : 0;
        if (view) nv_forget(view, n);
        // the copier begins with the first half of its memory and needs no more of it: for the second one its memory begins there
        Memory* const own = (Memory*)(((uint32_t**)blt_)[2] + 1);
        own->address[0] = staging_.address[0] + at;
        own->address[1] = staging_.address[1] + (own->address[0] < at);
        hook(true);   // the copier would fetch it from there once more when the GPU is done
        code_ = toUser_(blt_, d.w, d.h, image, 0, 0, &(*raw)[0], d.format, (uint32_t)d.w * 4);
        hook(false);
        own->address[0] = staging_.address[0];
        own->address[1] = staging_.address[1];
        if (code_) return "the GPU's copy failed";
        if (!view) nv_read16(&(*raw)[0], (const void*)(staging_.cpu + at), n);
        *px = view ? (const uint32_t*)view : &(*raw)[0];
        return 0;
    }
private:
    struct Memory { uint32_t cpu, pad, size, flags, handle, dma, address[2], whole[2]; };   // libnvgpu's, 0x28 bytes
    struct Known { Desc d; void* image; };
    const char* room(uint32_t size) {   // the copier's staging memory: the whole picture twice, as it uses one half at a time
        size = (size + 0xFFFF) & ~0xFFFFu;
        if (staging_.size >= size) return 0;
        Memory m;
        memset(&m, 0, sizeof(m));
        if ((code_ = alloc_(device_, 0, 0x3b01, 0, size, 0, 0, 0, ((uint32_t*)device_)[0x58 / 4], &m, 0)) != 0) return "no memory for the GPU's copy";   // as NvBltCreate, with a size of its own
        if ((code_ = map_(device_, &m)) != 0 || !m.cpu || m.size < size) return "the memory for the GPU's copy cannot be used";
        Memory* const own = (Memory*)(((uint32_t**)blt_)[2] + 1);
        if (own->size != 0x10000 && own->size != staging_.size) return "the GPU copier is another one";
        *own = staging_ = m;   // the 64 KB it had stay allocated
        // the fastest way to read it
        const uint32_t half = size / 2 & ~63u;
        std::vector<uint32_t> to(half / 4);
        view_ = cachedView(m.cpu, size);
        int t = ms();
        nv_read16(&to[0], (const void*)m.cpu, half);
        const int wide = ms() - t;
        int cached = -1;
        if (view_) {
            nv_forget(view_, half);
            t = ms();
            memcpy(&to[0], view_, half);
            cached = ms() - t;
        }
        if (cached >= wide) { munmap((void*)view_, size); view_ = 0; }
        char b[120];
        snprintf(b, sizeof(b), cached < 0 ? "%u KB of it are read in %d ms, 16 bytes at a time (no cached view)" : "%u KB of it are read in %d ms, 16 bytes at a time, or in %d ms, cached", (unsigned)(half >> 10), wide, cached);
        note_ = b;
        return 0;
    }
    int code_;
    const char* view_;       // staging_, cached; 0: none, or a slower one
    std::string note_;
    void *device_, *channel_, *blt_;
    // libnvblt's own calls in our process, through its GOT (at 0x6608): NvSysMemcpy (+0x5c), and NvSysThreadYield (+0x58), which
    // it calls over and over until the GPU is done, 20 ms of the CPU for nothing
    static bool& skip() { static bool s = false; return s; }
    static void* copy(void* to, const void* from, size_t n) { return skip() ? to : memcpy(to, from, n); }
    static void rest() { if (skip()) usleep(1000); else sched_yield(); }
    void hook(bool on) {
        void* volatile* const got = (void* volatile*)((uint32_t)bltCreate_ - 0x1440 + 0x6608);
        skip() = on;
        got[0x5c / 4] = (void*)copy;
        got[0x58 / 4] = (void*)rest;
    }
    Memory staging_;
    std::vector<Known> images_;
    int (*clientAccess_)(void**);
    int (*deviceAccess_)(void**, void*, int);
    int (*channelCreate_)(void**, void*, int, int, int, int, int);
    int (*import_)(void**, void*, const Desc*);
    void (*decRef_)(void**);
    int (*alloc_)(void*, int, int, int, uint32_t, int, int, int, uint32_t, void*, int);
    int (*map_)(void*, void*);
    int (*bltCreate_)(void**, void*);
    int (*toUser_)(void*, uint32_t, uint32_t, void*, uint32_t, uint32_t, void*, uint32_t, uint32_t);
};
#endif

}   // namespace nv
#endif
