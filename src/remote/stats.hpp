// stats.hpp - what the head unit's CPU does, for the Statistics page (nbt_remote), read from the kernel itself: no program is
// started for it.
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// QNX: each program's running time from /proc/<pid>/as (DCMD_PROC_INFO), the idle threads of procnto (thread 1 .. the number of
// CPUs) for the total, the adaptive partitions ("aps show -v") from SchedCtl(). A program's private memory is the sum of its
// private mappings, which takes a while to list: a few programs each time. On a PC /proc/<pid>/stat, for the tests.
#ifndef NBT_REMOTE_STATS_HPP
#define NBT_REMOTE_STATS_HPP

#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <map>
#include <string>
#include <vector>
#ifdef __QNX__
#include <devctl.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/sched_aps.h>
#include <sys/syspage.h>
#endif
#include "web.hpp"

namespace stats {

struct Program { std::string name; uint64_t started, ran; double cpu; int prio, threads; long long memory; bool seen; Program() : started(0), ran(0), cpu(0), prio(0), threads(0), memory(-1), seen(false) {} };
struct Group { std::string name; int budget; double now, second, ten; };
struct Sample {
    int cpus;
    double total;                  // percent of all CPUs; < 0: not known yet
    long long memoryFree, memoryAll;
    std::vector<Group> groups;
    std::map<int, Program> programs;
    Sample() : cpus(1), total(-1), memoryFree(0), memoryAll(0) {}
};

class Reader {
public:
    Reader() : at_(0), idle_(0), memoryNext_(0) {}
    const Sample& read() {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        const uint64_t now = (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec, dt = at_ ? now - at_ : 0;
        for (std::map<int, Program>::iterator i = s_.programs.begin(); i != s_.programs.end(); ++i) i->second.seen = false;
        system();
        const double all = (double)dt * s_.cpus;
        DIR* const d = opendir("/proc");
        for (struct dirent* e; d && (e = readdir(d)) != 0;) {
            const int pid = atoi(e->d_name);
            if (pid <= 0) continue;
            Program p;
            if (!program(pid, &p)) continue;
            Program& q = s_.programs[pid];
            const bool same = q.started == p.started && !q.name.empty();
            p.cpu = same && dt && p.ran >= q.ran ? 100.0 * (double)(p.ran - q.ran) / all : 0;
            p.name = same ? q.name : name(pid);
            p.memory = same ? q.memory : -1;
            p.seen = true;
            q = p;
        }
        if (d) closedir(d);
        for (std::map<int, Program>::iterator i = s_.programs.begin(); i != s_.programs.end();) { if (i->second.seen) ++i; else s_.programs.erase(i++); }
        const uint64_t idle = idleTime();
        s_.total = dt && idle >= idle_ ? 100.0 - 100.0 * (double)(idle - idle_) / all : -1;
        if (s_.total > 100) s_.total = 100;
        if (dt && s_.total < 0) s_.total = 0;
        idle_ = idle;
        at_ = now;
#ifdef __QNX__
        if (s_.programs.count(1)) {   // procnto without its idle threads
            Program& k = s_.programs[1];
            double used = s_.total;
            for (std::map<int, Program>::const_iterator i = s_.programs.begin(); i != s_.programs.end(); ++i) if (i->first != 1) used -= i->second.cpu;
            k.cpu = used > 0 ? used : 0;
        }
#endif
        for (int n = 0; n < 8 && !s_.programs.empty(); ++n) {
            std::map<int, Program>::iterator i = s_.programs.upper_bound(memoryNext_);
            if (i == s_.programs.end()) i = s_.programs.begin();
            memoryNext_ = i->first;
            i->second.memory = memory(i->first);
        }
        return s_;
    }
    static std::string json(const Sample& s) {
        char b[200];
        snprintf(b, sizeof(b), "{\"cpus\":%d,\"total\":%.1f,\"free\":%lld,\"all\":%lld,\"groups\":[", s.cpus, s.total, s.memoryFree, s.memoryAll);
        std::string o = b;
        for (size_t i = 0; i < s.groups.size(); ++i) {
            const Group& g = s.groups[i];
            snprintf(b, sizeof(b), ",\"budget\":%d,\"now\":%.1f,\"second\":%.1f,\"ten\":%.1f}", g.budget, g.now, g.second, g.ten);
            o += (i ? ",{\"name\":" : "{\"name\":") + web::Json::quote(g.name) + b;
        }
        o += "],\"programs\":[";
        bool first = true;
        for (std::map<int, Program>::const_iterator i = s.programs.begin(); i != s.programs.end(); ++i, first = false) {
            const Program& p = i->second;
            snprintf(b, sizeof(b), ",%.1f,%d,%d,%lld]", p.cpu, p.prio, p.threads, p.memory);
            o += (first ? "[" : ",[") + web::num(i->first) + "," + web::Json::quote(p.name) + b;   // pid, name, CPU, priority, threads, memory
        }
        return o + "]}";
    }
private:
#ifdef __QNX__
    static int openAs(int pid) { char p[40]; snprintf(p, sizeof(p), "/proc/%d/as", pid); return open(p, O_RDONLY); }
    static bool program(int pid, Program* p) {
        const int fd = openAs(pid);
        if (fd < 0) return false;
        procfs_info i;
        const bool ok = devctl(fd, DCMD_PROC_INFO, &i, sizeof(i), 0) == EOK;
        close(fd);
        if (!ok) return false;
        p->started = i.start_time;
        p->ran = i.utime + i.stime;
        p->prio = i.priority;
        p->threads = (int)i.num_threads;
        return true;
    }
    static std::string name(int pid) {
        if (pid == 1) return "procnto";
        const int fd = openAs(pid);
        if (fd < 0) return "?";
        struct { procfs_debuginfo info; char room[512]; } m;
        memset(&m, 0, sizeof(m));
        const bool ok = devctl(fd, DCMD_PROC_MAPDEBUG_BASE, &m, sizeof(m), 0) == EOK;
        close(fd);
        m.room[sizeof(m.room) - 1] = 0;
        const char* const slash = strrchr(m.info.path, '/');
        return ok && m.info.path[0] ? Str(slash && slash[1] ? slash + 1 : m.info.path) : Str("?");
    }
    static long long memory(int pid) {
        const int fd = pid == 1 ? -1 : openAs(pid);
        if (fd < 0) return -1;
        int n = 0;
        long long sum = -1;
        if (devctl(fd, DCMD_PROC_MAPINFO, 0, 0, &n) == EOK && n > 0 && n < 20000) {
            std::vector<procfs_mapinfo> m((size_t)n + 16);
            int got = 0;
            if (devctl(fd, DCMD_PROC_MAPINFO, &m[0], m.size() * sizeof(m[0]), &got) == EOK) {
                sum = 0;
                for (int i = 0; i < got && i < (int)m.size(); ++i)
                    if ((m[(size_t)i].flags & MAP_TYPE) == MAP_PRIVATE && !(m[(size_t)i].flags & (MAP_PHYS | MAP_STACK))) sum += (long long)m[(size_t)i].size;
            }
        }
        close(fd);
        return sum;
    }
    uint64_t idleTime() const {
        const int fd = openAs(1);
        uint64_t sum = 0;
        for (int t = 1; fd >= 0 && t <= s_.cpus; ++t) {
            procfs_status st;
            memset(&st, 0, sizeof(st));
            st.tid = t;
            if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof(st), 0) == EOK && (int)st.tid == t) sum += st.sutime;
        }
        if (fd >= 0) close(fd);
        return sum;
    }
    void system() {
        struct stat st;
        s_.cpus = _syspage_ptr->num_cpu > 0 ? (int)_syspage_ptr->num_cpu : 1;
        s_.memoryFree = stat("/proc", &st) == 0 ? (long long)st.st_size : 0;
        if (!s_.memoryAll) {
            const char* const names = SYSPAGE_ENTRY(strings)->data;
            const struct asinfo_entry* const a = SYSPAGE_ENTRY(asinfo);
            for (unsigned i = 0; i < _syspage_ptr->asinfo.entry_size / sizeof(*a); ++i) if (!strcmp(names + a[i].name, "ram")) s_.memoryAll += (long long)(a[i].end - a[i].start + 1);
        }
        sched_aps_info info;
        APS_INIT_DATA(&info);
        s_.groups.clear();
        if (SchedCtl(SCHED_APS_QUERY_PARMS, &info, sizeof(info)) == -1 || !info.num_partitions || info.num_partitions > 32) return;
        sched_aps_partition_stats p[32];
        memset(p, 0, sizeof(p));
        if (SchedCtl(SCHED_APS_PARTITION_STATS, p, info.num_partitions * sizeof(p[0])) == -1) return;
        for (int i = 0; i < info.num_partitions; ++i) {
            if (p[i].id < 0) continue;
            sched_aps_partition_info q;
            APS_INIT_DATA(&q);
            q.id = p[i].id;
            if (SchedCtl(SCHED_APS_QUERY_PARTITION, &q, sizeof(q)) == -1) continue;
            Group g;
            g.name = q.name;
            g.budget = q.budget_percent;
            g.now = part(p[i].run_time_cycles, info.windowsize_cycles);
            g.second = part(p[i].run_time_cycles_w2, info.windowsize2_cycles);
            g.ten = part(p[i].run_time_cycles_w3, info.windowsize3_cycles);
            s_.groups.push_back(g);
        }
    }
    static double part(uint64_t run, uint64_t window) { return window ? 100.0 * (double)run / (double)window : 0; }
    typedef std::string Str;
#else
    static bool program(int pid, Program* p) {
        char path[40], b[600];
        snprintf(path, sizeof(path), "/proc/%d/stat", pid);
        FILE* const f = fopen(path, "r");
        if (!f) return false;
        const size_t n = fread(b, 1, sizeof(b) - 1, f);
        fclose(f);
        b[n] = 0;
        const char* const r = strrchr(b, ')');
        unsigned long long u = 0, k = 0, start = 0;
        long prio = 0, threads = 0;
        if (!r || sscanf(r + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %ld %*d %ld %*d %llu", &u, &k, &prio, &threads, &start) != 5) return false;
        p->ran = (u + k) * (1000000000u / (unsigned)sysconf(_SC_CLK_TCK));
        p->started = start + 1;
        p->prio = (int)prio;
        p->threads = (int)threads;
        return true;
    }
    static std::string name(int pid) {
        char path[40], b[100] = "";
        snprintf(path, sizeof(path), "/proc/%d/comm", pid);
        FILE* const f = fopen(path, "r");
        if (f) { if (!fgets(b, sizeof(b), f)) b[0] = 0; fclose(f); }
        return web::trim(b).empty() ? "?" : web::trim(b);
    }
    static long long memory(int pid) {
        char path[40];
        long long all = 0, res = -1;
        snprintf(path, sizeof(path), "/proc/%d/statm", pid);
        FILE* const f = fopen(path, "r");
        if (f) { if (fscanf(f, "%lld %lld", &all, &res) != 2) res = -1; fclose(f); }
        return res < 0 ? -1 : res * sysconf(_SC_PAGESIZE);
    }
    uint64_t idleTime() const {
        unsigned long long v[4] = { 0, 0, 0, 0 };
        FILE* const f = fopen("/proc/stat", "r");
        if (f) { if (fscanf(f, "cpu %llu %llu %llu %llu", v, v + 1, v + 2, v + 3) != 4) v[3] = 0; fclose(f); }
        return v[3] * (1000000000u / (unsigned)sysconf(_SC_CLK_TCK));
    }
    void system() {
        s_.cpus = (int)sysconf(_SC_NPROCESSORS_ONLN);
        s_.memoryAll = (long long)sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE);
        s_.memoryFree = (long long)sysconf(_SC_AVPHYS_PAGES) * sysconf(_SC_PAGESIZE);
        Group g = { "System", 100, 0, 0, 0 };
        s_.groups.assign(1, g);
    }
#endif
    uint64_t at_, idle_;
    int memoryNext_;
    Sample s_;
};

}   // namespace stats
#endif
