/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * prio_floor.c - emulator only, preloaded (LD_PRELOAD) into nbt_remote and nbt_cluster: no thread of theirs goes below
 * FLOOR. In the emulator iDrive (HmiMain3D, priority 12) keeps the one CPU busy, so nbt_remote's picture thread, which
 * puts itself at 8 below iDrive as in the car (src/remote/nbt_remote.cpp, priority()), never ran and no picture came
 * (emulator 2026-12-21, pidin: READY for good). FLOOR is iDrive's own 12, not above it: at 13 the pictures (a PNG taken
 * apart and packed again for each) took the CPU from iDrive, which drew about half as many frames.
 */
#include <pthread.h>
#include <sched.h>
#include <sys/neutrino.h>

#ifndef FLOOR
#define FLOOR 12
#endif

int pthread_setschedparam(pthread_t thread, int policy, const struct sched_param* param)
{
    struct sched_param p = *param;
    if (p.sched_priority < FLOOR)
        p.sched_priority = FLOOR;
    const int r = SchedSet_r(0, (int)thread, policy, &p);
    return r < 0 ? -r : 0;
}
