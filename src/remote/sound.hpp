// sound.hpp - the reader of sound_tap.h: what CarPlay / Android Auto play, as messages for the page. Host-tested.
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
#ifndef NBT_REMOTE_SOUND_HPP
#define NBT_REMOTE_SOUND_HPP

#include <string.h>
#include <string>
#include <vector>
#define NBT_SOUND_READER
#include "sound_tap.h"

namespace sound {

typedef std::string Str;

class Reader {
public:
    Reader() : s_(0) { stopped(); }
    ~Reader() { stop(); if (s_) munmap(s_, sizeof(*s_)); }
    // somebody listens: called at least every second. false: no memory for it
    bool listen() {
        if (!s_ && !open()) return false;
        s_->listen = nbt_sound_now();
        return true;
    }
    void stop() { if (s_) s_->listen = 0; stopped(); }
    // what has come since the last call: one message for each output with sound: its number, 3 zeros, its rate (4 bytes, low
    // first), then frames of left and right, 16 bits. Silence of more than a second is not sent.
    void read(std::vector<Str>* out) {
        for (int i = 0; s_ && i < NBT_SOUND_RINGS; ++i) {
            const struct nbt_sound_ring& r = s_->ring[i];
            const uint32_t w = r.wpos, rate = r.rate;
            __sync_synchronize();
            if (!on_[i]) { on_[i] = true; at_[i] = w; quiet_[i] = 0; continue; }
            uint32_t n = w - at_[i];
            if (n > NBT_SOUND_FRAMES / 2) { n = NBT_SOUND_FRAMES / 16; at_[i] = w - n; }   // we were away: the newest only
            if (!n || rate < 8000 || rate > 96000) continue;
            Str m(8 + n * 4, '\0');
            m[0] = (char)i;
            for (int k = 0; k < 4; ++k) m[4 + k] = (char)(rate >> (8 * k) & 255);
            const uint32_t from = at_[i] & (NBT_SOUND_FRAMES - 1), first = n < NBT_SOUND_FRAMES - from ? n : NBT_SOUND_FRAMES - from;
            memcpy(&m[8], r.pcm + from * 2, first * 4);
            if (n > first) memcpy(&m[8 + first * 4], r.pcm, (n - first) * 4);
            at_[i] = w;
            __sync_synchronize();
            if (r.wpos - (w - n) > NBT_SOUND_FRAMES) continue;                             // written over while we copied
            quiet_[i] = m.find_first_not_of('\0', 8) == Str::npos ? quiet_[i] + n : 0;
            if (quiet_[i] > rate) { quiet_[i] = rate + 1; continue; }
            out->push_back(m);
        }
    }

private:
    struct nbt_sound* s_;
    bool on_[NBT_SOUND_RINGS];
    uint32_t at_[NBT_SOUND_RINGS], quiet_[NBT_SOUND_RINGS];

    void stopped() { for (int i = 0; i < NBT_SOUND_RINGS; ++i) { on_[i] = false; at_[i] = quiet_[i] = 0; } }
    bool open() {
        const int fd = shm_open(NBT_SOUND_NAME, O_RDWR | O_CREAT, 0600);
        if (fd < 0) return false;
        struct stat st;
        void* p = MAP_FAILED;
        if (fstat(fd, &st) == 0 && (st.st_size >= (off_t)sizeof(*s_) || ftruncate(fd, sizeof(*s_)) == 0))   // it only ever grows
            p = mmap(0, sizeof(*s_), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        ::close(fd);
        if (p == MAP_FAILED) return false;
        s_ = (struct nbt_sound*)p;
        if (s_->magic != NBT_SOUND_MAGIC) {
            memset(p, 0, sizeof(*s_));
            __sync_synchronize();
            s_->magic = NBT_SOUND_MAGIC;
        }
        return true;
    }
    Reader(const Reader&);
    Reader& operator=(const Reader&);
};

}   // namespace sound
#endif
