// folder.hpp - a folder of the head unit for the Files page (nbt_remote): its names, kinds, sizes, dates. Host-tested.
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// Looked at in a thread of its own: a program that serves a path (a resource manager) may take its time, or not answer at all.
// What is in /dev is only listed, never looked at: that would ask the driver behind each name.
#ifndef NBT_REMOTE_FOLDER_HPP
#define NBT_REMOTE_FOLDER_HPP

#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <algorithm>
#include <string>
#include <vector>
#include "web.hpp"

namespace folder {

typedef std::string Str;
enum { kMost = 5000 };

// a full path without "//", "." and ".."; "": none
inline Str clean(const Str& path) {
    if (path.empty() || path[0] != '/' || path.size() > 900 || path.find('\0') != Str::npos) return "";
    std::vector<Str> parts;
    for (size_t from = 1; from <= path.size();) {
        size_t to = path.find('/', from);
        if (to == Str::npos) to = path.size();
        const Str n = path.substr(from, to - from);
        if (n == "..") { if (!parts.empty()) parts.pop_back(); }
        else if (!n.empty() && n != ".") parts.push_back(n);
        from = to + 1;
    }
    Str out;
    for (size_t i = 0; i < parts.size(); ++i) out += "/" + parts[i];
    return out.empty() ? "/" : out;
}
inline bool below(const Str& path, const char* top) { const size_t n = strlen(top); return path.compare(0, n, top) == 0 && (path.size() == n || path[n] == '/'); }
// reading a device's name may wait for ever or do something; /proc/<pid>/as is a program's memory
inline bool special(const Str& path) { return below(path, "/dev") || below(path, "/proc"); }

// {"path":, "free":, "entries":[[name, kind, size, date (s), mode], ...]}, or {"path":, "error":}; kinds: d folder, f file, l a link
// to nothing, s anything else
inline Str json(const Str& path) {
    const Str head = "{\"path\":" + web::Json::quote(path);
    DIR* const d = opendir(path.c_str());
    if (!d) return head + ",\"error\":" + web::Json::quote(strerror(errno)) + "}";
    const bool look = !below(path, "/dev");
    std::vector<Str> all;
    for (struct dirent* e; (e = readdir(d)) != 0 && all.size() < kMost;) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) all.push_back(e->d_name);
    closedir(d);
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());   // QNX: a path served twice is listed twice
    Str o;
    for (size_t i = 0; i < all.size(); ++i) {
        struct stat st;
        memset(&st, 0, sizeof(st));
        const Str full = (path == "/" ? Str() : path) + "/" + all[i];
        const bool dev = path == "/" && all[i] == "dev";
        const bool ok = dev || (look && stat(full.c_str(), &st) == 0);
        const char kind = dev ? 'd' : !look ? 's' : !ok ? 'l' : S_ISDIR(st.st_mode) ? 'd' : S_ISREG(st.st_mode) ? 'f' : 's';
        o += (o.empty() ? "[" : ",[") + web::Json::quote(all[i]) + ",\"" + kind + "\"," + web::num(kind == 'f' ? (long long)st.st_size : 0) + "," + web::num((long long)st.st_mtime) + "," + web::num((long long)(st.st_mode & 0777)) + "]";
    }
    struct statvfs v;
    const long long room = look && statvfs(path.c_str(), &v) == 0 ? (long long)((double)v.f_bavail * (double)v.f_frsize) : -1;
    return head + ",\"free\":" + web::num(room) + ",\"entries\":[" + o + "]}";
}

// begins like a program or a script
inline bool program(const char* b, size_t n) { return (n >= 4 && !memcmp(b, "\x7f" "ELF", 4)) || (n >= 3 && b[0] == '#' && b[1] == '!'); }

}   // namespace folder
#endif
