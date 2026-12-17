// pipeline.hpp - pictures from the GPU, two steps at the same time: while one is packed (what changed, as QOI), the next one is
// copied (nbt_remote). Host-tested with a pretended GPU (test_remote_host.cpp).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// next() runs in the thread that owns the GPU and returns when the copy is there; a thread of its own packs it, at a low
// priority, and gives it to the sink. Two places for copies: the one that is being packed is never written to. Nothing is lost
// or overtaken, as every picture is only what changed since the one before: a slow sink holds up the packing, and that the copying.
//   Source: bool frames(uint32_t* n)                                     how many frames the screen has shown; false: cannot tell
//           const char* copy(const uint32_t** px, int* w, int* h)        a copy of the newest, in the place not used last; or why not
//   Sink:   void picture(Picture*)                                       may wait; void nothing(): asked for, and nothing is new
#ifndef NBT_REMOTE_PIPELINE_HPP
#define NBT_REMOTE_PIPELINE_HPP

#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <string>
#include <vector>
#include "nv_screen.hpp"

struct Picture {
    int w, h;
    std::string part;         // what changed, as nv::difference(); "": nothing did
    frame::Rect changed;
    int waited, copied, queued, packed, all;   // ms: for the new frame, by the GPU, between the two, packing; from the frame on
    unsigned frames;          // how many frames since the picture before
};

template <class Source, class Sink> class Pipeline {
public:
    Pipeline(Source* from, Sink* to, void (*low)()) : from_(from), to_(to), low_(low), way_(0), frame_(0), last_(0), packs_(false), packer_(false) {
        pthread_mutex_init(&mx_, NULL);
        pthread_mutex_init(&workMx_, NULL);
        pthread_cond_init(&workCv_, NULL);
    }
    void order(int way) { way_ = way; }
    // The next picture. asked: the sink is told when there is nothing new; waitMs: how long to wait for a new frame when there is
    // none yet. 0, or why there are no more pictures this way; everything before it has been given to the sink then.
    const char* next(bool asked, int waitMs) {
        const long long from = now();
        uint32_t frame = 0;
        const char* err = 0;
        for (;; usleep(2000)) {
            if (!from_->frames(&frame)) { err = "its count of frames cannot be read"; break; }
            if (!last_ || frame != frame_ || now() - from >= waitMs) break;
        }
        if (!err && last_ && frame == frame_) {
            if (asked) { idle(); to_->nothing(); }
            return 0;
        }
        Work w;
        w.found = now();
        w.waited = (int)(w.found - (last_ && waitMs ? last_ : from));
        w.frames = last_ ? frame - frame_ : 0;
        if (!err) err = from_->copy(&w.px, &w.w, &w.h);
        idle();                 // the one before is packed: its place is free for the next copy
        if (err) { last_ = 0; return err; }
        frame_ = frame;         // of before the copy: one that came meanwhile, over the one being copied, makes the next picture
        last_ = w.copied = now();
        if (!packer_) {
            pthread_t t;
            packer_ = pthread_create(&t, NULL, packThread, this) == 0;
            if (!packer_) { last_ = 0; return "no thread"; }
            pthread_detach(t);
        }
        pthread_mutex_lock(&workMx_);
        work_ = w;
        packs_ = true;
        pthread_cond_broadcast(&workCv_);
        pthread_mutex_unlock(&workMx_);
        return 0;
    }
    void idle() {               // until everything copied has been given to the sink
        pthread_mutex_lock(&workMx_);
        while (packs_) pthread_cond_wait(&workCv_, &workMx_);
        pthread_mutex_unlock(&workMx_);
    }
    // any thread: a part of the last picture, or of one newer than the pages have been told of: what they get then is right too
    void show(const frame::Rect& r, frame::Image* out) {
        pthread_mutex_lock(&mx_);
        if (before_.size() == (size_t)out->w * (size_t)out->h && !r.empty()) {
            out->px.resize(before_.size(), 0xFF000000u);
            nv::convert(&before_[0], way_, frame::Rect(r.x, way_ & 2 ? out->h - r.y - r.h : r.y, r.w, r.h), out);
        }
        pthread_mutex_unlock(&mx_);
    }
private:
    struct Work { const uint32_t* px; int w, h, waited; unsigned frames; long long found, copied; };
    static long long now() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
    static void* packThread(void* self) { ((Pipeline*)self)->pack(); return 0; }
    void pack() {
        low_();
        for (;;) {
            pthread_mutex_lock(&workMx_);
            while (!packs_) pthread_cond_wait(&workCv_, &workMx_);
            const Work w = work_;
            pthread_mutex_unlock(&workMx_);
            Picture p;
            const long long t0 = now();
            pthread_mutex_lock(&mx_);
            p.part = nv::difference(&before_, w.px, way_, w.w, w.h, &p.changed, &room_);
            pthread_mutex_unlock(&mx_);
            const long long t1 = now();
            p.w = w.w;
            p.h = w.h;
            p.waited = w.waited;
            p.copied = (int)(w.copied - w.found);
            p.queued = (int)(t0 - w.copied);
            p.packed = (int)(t1 - t0);
            p.all = (int)(t1 - w.found);
            p.frames = w.frames;
            to_->picture(&p);
            pthread_mutex_lock(&workMx_);
            packs_ = false;
            pthread_cond_broadcast(&workCv_);
            pthread_mutex_unlock(&workMx_);
        }
    }
    Source* const from_;
    Sink* const to_;
    void (*const low_)();
    int way_;
    uint32_t frame_;
    long long last_;            // when the last copy ended; 0: none yet
    pthread_mutex_t mx_;        // before_
    std::vector<uint32_t> before_;
    std::vector<uint8_t> room_;
    pthread_mutex_t workMx_;    // work_, packs_
    pthread_cond_t workCv_;
    Work work_;
    bool packs_, packer_;
};

#endif
