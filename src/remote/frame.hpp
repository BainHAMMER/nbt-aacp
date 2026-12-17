// frame.hpp - nbt_remote's pictures: the window server's (raw pixels, or its PNG taken apart), what changed since the last
// one, and that part for the browser: as QOI (https://qoiformat.org, without its header), one quick pass over the pixels
// where a PNG took the car half a second; the whole picture as a PNG for /stream. Needs zlib only; host-tested
// (test_remote_host.cpp).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
#ifndef NBT_REMOTE_FRAME_HPP
#define NBT_REMOTE_FRAME_HPP
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <zlib.h>

namespace frame {

struct Rect {
    int x, y, w, h;
    Rect(int ax = 0, int ay = 0, int aw = 0, int ah = 0) : x(ax), y(ay), w(aw), h(ah) {}
    bool empty() const { return w <= 0 || h <= 0; }
    void add(const Rect& r) {
        if (r.empty()) return;
        if (empty()) { *this = r; return; }
        const int x2 = x + w > r.x + r.w ? x + w : r.x + r.w, y2 = y + h > r.y + r.h ? y + h : r.y + r.h;
        if (r.x < x) x = r.x;
        if (r.y < y) y = r.y;
        w = x2 - x;
        h = y2 - y;
    }
};
struct Image {   // from the top, a pixel 0xFFbbggrr: in memory R, G, B, FF
    int w, h;
    std::vector<uint32_t> px;
    Image() : w(0), h(0) {}
    Rect all() const { return Rect(0, 0, w, h); }
    void swap(Image& o) { std::swap(w, o.w); std::swap(h, o.h); px.swap(o.px); }
};

inline uint32_t be32(const char* p) { const uint8_t* b = (const uint8_t*)p; return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
inline void putBe32(std::string* s, uint32_t v) { for (int i = 3; i >= 0; --i) *s += (char)(v >> (8 * i) & 0xFF); }

// a PNG of 8 bit RGB or RGBA, not interlaced; false: something else, or broken
inline bool readPng(const std::string& s, Image* out) {
    if (s.size() < 45 || s.compare(0, 8, "\x89PNG\r\n\x1a\n") != 0) return false;
    int w = 0, h = 0, bpp = 0;
    std::vector<uint8_t> raw;
    z_stream z;
    memset(&z, 0, sizeof(z));
    if (inflateInit(&z) != Z_OK) return false;
    bool ok = true, end = false;
    for (size_t i = 8; ok && !end && i + 12 <= s.size();) {
        const size_t n = be32(&s[i]);
        if (n > s.size() - i - 12) { ok = false; break; }
        const char* const d = s.data() + i + 8;
        if (s.compare(i + 4, 4, "IHDR") == 0) {
            if (n != 13 || be32(d) > 4096 || be32(d + 4) > 4096 || d[8] != 8 || (d[9] != 2 && d[9] != 6) || d[12] != 0) { ok = false; break; }
            w = (int)be32(d);
            h = (int)be32(d + 4);
            bpp = d[9] == 2 ? 3 : 4;
            if (!w || !h) { ok = false; break; }
            raw.resize((size_t)(w * bpp + 1) * (size_t)h);
            z.next_out = &raw[0];
            z.avail_out = (uInt)raw.size();
        } else if (s.compare(i + 4, 4, "IDAT") == 0) {
            if (raw.empty()) { ok = false; break; }
            z.next_in = (Bytef*)d;
            z.avail_in = (uInt)n;
            while (ok && z.avail_in && z.avail_out) {
                const int r = inflate(&z, Z_NO_FLUSH);
                if (r == Z_STREAM_END) break;
                if (r != Z_OK) ok = false;
            }
        } else if (s.compare(i + 4, 4, "IEND") == 0) end = true;
        i += n + 12;
    }
    ok = ok && end && bpp && z.avail_out == 0;
    inflateEnd(&z);
    if (!ok) return false;
    const int stride = w * bpp;
    out->w = w;
    out->h = h;
    out->px.resize((size_t)w * (size_t)h);
    const std::vector<uint8_t> zero((size_t)stride, 0);
    const uint8_t* up = &zero[0];
    for (int y = 0; y < h; ++y) {
        uint8_t* const l = &raw[(size_t)(stride + 1) * (size_t)y + 1];
        const int f = l[-1];
        if (f > 4) return false;
        if (f) for (int x = 0; x < stride; ++x) {
            const int a = x >= bpp ? l[x - bpp] : 0, b = up[x], c = x >= bpp ? up[x - bpp] : 0;
            int p = f == 1 ? a : f == 2 ? b : (a + b) / 2;
            if (f == 4) { const int q = a + b - c, pa = abs(q - a), pb = abs(q - b), pc = abs(q - c); p = pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
            l[x] = (uint8_t)(l[x] + p);
        }
        uint32_t* const o = &out->px[(size_t)w * (size_t)y];
        for (int x = 0; x < w; ++x) o[x] = 0xFF000000u | (uint32_t)l[bpp * x + 2] << 16 | (uint32_t)l[bpp * x + 1] << 8 | l[bpp * x];
        up = l;
    }
    return true;
}
// glReadPixels' RGBA, from the bottom, into out (w x h set already)
inline void fromGl(const uint32_t* gl, Image* out) {
    out->px.resize((size_t)out->w * (size_t)out->h);
    for (int y = 0; y < out->h; ++y) {
        const uint32_t* const l = gl + (size_t)out->w * (size_t)(out->h - 1 - y);
        uint32_t* const o = &out->px[(size_t)out->w * (size_t)y];
        for (int x = 0; x < out->w; ++x) o[x] = l[x] | 0xFF000000u;
    }
}
// the box around everything that differs
inline Rect box(const uint32_t* a, const uint32_t* b, int width, int height) {
    const size_t w = (size_t)width, row = w * 4;
    int y1 = 0, y2 = height;
    while (y1 < y2 && !memcmp(a + w * (size_t)y1, b + w * (size_t)y1, row)) ++y1;
    if (y1 == y2) return Rect();
    while (!memcmp(a + w * (size_t)(y2 - 1), b + w * (size_t)(y2 - 1), row)) --y2;
    int x1 = width, x2 = 0;
    for (int y = y1; y < y2; ++y) {
        const uint32_t* const p = a + w * (size_t)y;
        const uint32_t* const q = b + w * (size_t)y;
        int x = 0;
        while (x < x1 && p[x] == q[x]) ++x;
        x1 = x;
        x = width;
        while (x > x2 && p[x - 1] == q[x - 1]) --x;
        x2 = x;
    }
    return Rect(x1, y1, x2 - x1, y2 - y1);
}
// ... of two pictures; all of it when the size changed
inline Rect changed(const Image& a, const Image& b) {
    return a.w != b.w || a.h != b.h || b.px.empty() ? b.all() : box(&a.px[0], &b.px[0], b.w, b.h);
}
// QOI's bytes (qoiformat.org), without header and end; and one more: FF, which QOI has for an alpha we have none of: pixels
// that stay as they are: FF v: v + 1 of them, v < 80; FF v u: ((v & 7F) << 8 | u) + 129
class Qoi {
public:
    explicit Qoi(uint8_t* to) : begin_(to), o_(to), last_(0xFF000000u), run_(0) { memset(seen_, 0, sizeof(seen_)); }
    void put(uint32_t c) {
        if (c == last_) { if (++run_ == 62) { *o_++ = (uint8_t)(0xC0 | 61); run_ = 0; } return; }
        flush();
        const int R = (int)(c & 0xFF), G = (int)(c >> 8 & 0xFF), B = (int)(c >> 16 & 0xFF);
        const unsigned at = (unsigned)(R * 3 + G * 5 + B * 7 + 255 * 11) & 63;
        if (seen_[at] == c) *o_++ = (uint8_t)at;
        else {
            seen_[at] = c;
            const int dr = (int8_t)(R - (int)(last_ & 0xFF)), dg = (int8_t)(G - (int)(last_ >> 8 & 0xFF)), db = (int8_t)(B - (int)(last_ >> 16 & 0xFF));
            const int rg = dr - dg, bg = db - dg;
            if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) *o_++ = (uint8_t)(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2));
            else if (dg >= -32 && dg <= 31 && rg >= -8 && rg <= 7 && bg >= -8 && bg <= 7) { *o_++ = (uint8_t)(0x80 | (dg + 32)); *o_++ = (uint8_t)((rg + 8) << 4 | (bg + 8)); }
            else { *o_++ = 0xFE; *o_++ = (uint8_t)R; *o_++ = (uint8_t)G; *o_++ = (uint8_t)B; }
        }
        last_ = c;
    }
    void stay(uint32_t n) {
        flush();
        while (n) {
            uint32_t k = n;
            *o_++ = 0xFF;
            if (k <= 128) *o_++ = (uint8_t)(k - 1);
            else { if (k > 129 + 0x7FFF) k = 129 + 0x7FFF; *o_++ = (uint8_t)(0x80 | (k - 129) >> 8); *o_++ = (uint8_t)(k - 129); }
            n -= k;
        }
    }
    void flush() { if (run_) { *o_++ = (uint8_t)(0xC0 | (run_ - 1)); run_ = 0; } }
    std::string text() { flush(); return std::string((const char*)begin_, (size_t)(o_ - begin_)); }
private:
    uint8_t *begin_, *o_;
    uint32_t seen_[64], last_;
    int run_;
};
// a part of the picture
inline std::string writeQoi(const Image& m, const Rect& r) {
    if (r.empty()) return "";
    std::vector<uint8_t> room((size_t)r.w * (size_t)r.h * 4);   // the most there can be (RGB: 1 + 3)
    Qoi q(&room[0]);
    for (int y = 0; y < r.h; ++y) {
        const uint32_t* l = &m.px[(size_t)m.w * (size_t)(r.y + y) + (size_t)r.x];
        for (const uint32_t* const end = l + r.w; l != end; ++l) q.put(*l);
    }
    return q.text();
}
inline void chunk(std::string* out, const char* type, const std::string& d) {
    putBe32(out, (uint32_t)d.size());
    const size_t at = out->size();
    out->append(type, 4);
    *out += d;
    putBe32(out, (uint32_t)crc32(0, (const Bytef*)out->data() + at, (uInt)(out->size() - at)));
}
// a part of the picture as a PNG, packed fast (zlib 1, each row as the difference to the one above it)
inline std::string writePng(const Image& m, const Rect& r) {
    const size_t stride = (size_t)(r.w * 3);
    std::vector<uint8_t> raw((stride + 1) * (size_t)r.h);
    for (int y = 0; y < r.h; ++y) {
        uint8_t* o = &raw[(stride + 1) * (size_t)y];
        const uint8_t* l = (const uint8_t*)&m.px[(size_t)m.w * (size_t)(r.y + y) + (size_t)r.x];
        const uint8_t* up = l - (y ? m.w * 4 : 0);
        *o++ = y ? 2 : 0;
        for (int x = 0; x < r.w; ++x, l += 4, up += 4) for (int k = 0; k < 3; ++k) *o++ = (uint8_t)(l[k] - (y ? up[k] : 0));
    }
    uLongf n = compressBound((uLong)raw.size());
    std::string z(n, '\0'), head, out("\x89PNG\r\n\x1a\n");
    if (compress2((Bytef*)&z[0], &n, &raw[0], (uLong)raw.size(), 1) != Z_OK) return "";
    z.resize(n);
    putBe32(&head, (uint32_t)r.w);
    putBe32(&head, (uint32_t)r.h);
    head.append("\x08\x02\x00\x00\x00", 5);
    chunk(&out, "IHDR", head);
    chunk(&out, "IDAT", z);
    chunk(&out, "IEND", "");
    return out;
}

// what changed with each of the last pictures: the part a page needs that has an older one
class History {
public:
    enum { kKept = 32 };
    void add(long long seq, const Rect& r) { seq_ = seq; rects_[seq % kKept] = r; if (count_ < kKept) ++count_; }
    void reset() { count_ = 0; }
    Rect since(long long have, const Image& now) const {
        if (have < 0 || have > seq_ || seq_ - have > count_) return now.all();
        Rect r;
        for (long long s = have + 1; s <= seq_; ++s) r.add(rects_[s % kKept]);
        return r;
    }
    History() : seq_(0), count_(0) {}
private:
    long long seq_;
    int count_;
    Rect rects_[kKept];
};

}   // namespace frame
#endif
