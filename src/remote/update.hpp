// update.hpp - a new version of NBT Android Auto / CarPlay from the web page, out of the Windows installer itself, installed as
// installer/nbt_aa_installer.py does over SSH.
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// The installer (PyInstaller, one file) ends with a list of what is in it; the package's files are in there one by one, each
// packed with zlib, with the manifest that names their targets, modes and SHA-256. The page reads the list and the manifest
// (static/files_*.js) and sends only those: "NBTUPDATE2\n", "version <text>\n", a line "<mode> <size> <SHA-256> <packed size>
// <target>\n" for each file, an empty line, then the packed files one after the other. A target is {slot}/<name> or a path in
// one of our two folders.
//
// Nothing is written before all of it has been unpacked and checked. The version that runs is not touched: the files go into
// the other slot (unless the running one is asked for), with the mark "unproven" first, which keeps the loader off it until it is complete, then the slot file
// names it, and the next start of the head unit takes it (and goes back to the old one when it does not get through:
// src/idrive/aa_loader.c). A file that is the same already is not written again.
#ifndef NBT_REMOTE_UPDATE_HPP
#define NBT_REMOTE_UPDATE_HPP

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <zlib.h>
#include <string>
#include <vector>
#include "sha256.hpp"

namespace update {

typedef std::string Str;
#define NBT_RT "/var/opt/hmi/data/rw/NbtAndroidAutoRT"
#define NBT_PLUGIN "/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto"
enum { kMaxPacked = 48 * 1024 * 1024, kMaxFile = 32 * 1024 * 1024, kMaxFiles = 200, kMaxHead = 64 * 1024, kSpare = 4 * 1024 * 1024 };

struct File { Str target, sum, data; int mode; size_t size; };
struct Package { Str version; std::vector<File> files; };

inline bool goodName(const Str& s) {   // a relative path of plain names
    if (s.empty() || s[0] == '/' || s[s.size() - 1] == '/') return false;
    for (size_t from = 0; from <= s.size();) {
        size_t to = s.find('/', from);
        if (to == Str::npos) to = s.size();
        const Str n = s.substr(from, to - from);
        if (n.empty() || n == "." || n == "..") return false;
        for (size_t i = 0; i < n.size(); ++i) { const char c = n[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("._-+", c)) || !c) return false; }
        from = to + 1;
    }
    return true;
}
inline bool goodTarget(const Str& t) {
    if (t.compare(0, 7, "{slot}/") == 0) return t.find('/', 7) == Str::npos && goodName(t.substr(7));
    if (t.compare(0, sizeof(NBT_RT), NBT_RT "/") == 0) return goodName(t.substr(sizeof(NBT_RT))) && t.compare(sizeof(NBT_RT), 5, "slot-") != 0 && t != NBT_RT "/slot";
    if (t.compare(0, sizeof(NBT_PLUGIN), NBT_PLUGIN "/") == 0) return t.find('/', sizeof(NBT_PLUGIN)) == Str::npos && goodName(t.substr(sizeof(NBT_PLUGIN)));
    return false;
}
inline bool readAll(const Str& path, Str* out) {
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    struct stat st;
    out->clear();
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
    if (ok) out->resize((size_t)st.st_size);
    for (size_t at = 0; ok && at < out->size();) { const ssize_t n = read(fd, &(*out)[at], out->size() - at); if (n <= 0) ok = false; else at += (size_t)n; }
    close(fd);
    return ok;
}
// "" or what is wrong with it
inline Str readPackage(const Str& path, Package* p) {
    static const char* const other = "This is not an installer of NBT Android Auto / CarPlay.";
    struct In { FILE* f; ~In() { if (f) fclose(f); } } in = { fopen(path.c_str(), "rb") };
    if (!in.f) return "The file cannot be read.";
    char line[1024];
    if (!fgets(line, sizeof(line), in.f) || strcmp(line, "NBTUPDATE2\n")) return other;
    if (!fgets(line, sizeof(line), in.f) || strncmp(line, "version ", 8)) return other;
    p->version = Str(line + 8);
    p->version.erase(p->version.find_last_not_of("\r\n") + 1);
    if (p->version.empty() || p->version.size() > 80) return other;
    for (size_t i = 0; i < p->version.size(); ++i) if (p->version[i] < ' ' || p->version[i] > '~') return other;
    std::vector<size_t> packed;
    for (;;) {
        if (!fgets(line, sizeof(line), in.f)) return other;
        if (!strcmp(line, "\n")) break;
        char mode[8], sum[65], target[600];
        unsigned long size = 0, small = 0;
        if (sscanf(line, "%7s %lu %64s %lu %599s", mode, &size, sum, &small, target) != 5 || p->files.size() >= kMaxFiles) return other;
        File f;
        f.mode = (int)strtol(mode, 0, 8);
        f.size = size;
        f.sum = sum;
        f.target = target;
        if ((f.mode & ~0755) || !(f.mode & 0400) || size > kMaxFile || small > kMaxFile || f.sum.size() != 64 || !goodTarget(f.target)) return "The installer names a file this program does not install: " + f.target;
        p->files.push_back(f);
        packed.push_back(small);
    }
    bool plugin = false, boot = false;
    Str z;
    for (size_t i = 0; i < p->files.size(); ++i) {
        File& f = p->files[i];
        z.resize(packed[i]);
        if (packed[i] && fread(&z[0], 1, z.size(), in.f) != z.size()) return "The file is not complete.";
        f.data.resize(f.size + 1);        // one more: longer than it says is wrong too
        uLongf n = (uLongf)f.data.size();
        if (uncompress((Bytef*)&f.data[0], &n, (const Bytef*)z.data(), (uLong)z.size()) != Z_OK || n != f.size) return "The file is damaged: " + f.target;
        f.data.resize(f.size);
        if (web::sha256(f.data) != f.sum) return "The file is damaged: " + f.target;
        boot = boot || f.target == "{slot}/boot.sh";
        plugin = plugin || f.target == "{slot}/libNbtAndroidAutoMain.so";
    }
    if (fgetc(in.f) != EOF) return "The file is damaged.";
    return boot && plugin ? "" : other;
}

// whole or not at all: next to it, read back, renamed
inline Str put(const Str& path, const Str& data, int mode) {
    const Str tmp = path + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    bool ok = fd >= 0;
    for (size_t at = 0; ok && at < data.size();) { const ssize_t n = write(fd, data.data() + at, data.size() - at); if (n <= 0) ok = false; else at += (size_t)n; }
    if (fd >= 0) { ok = fsync(fd) == 0 && ok; ok = close(fd) == 0 && ok; }
    Str back;
    ok = ok && readAll(tmp, &back) && back == data && chmod(tmp.c_str(), (mode_t)mode) == 0 && rename(tmp.c_str(), path.c_str()) == 0;
    if (ok) return "";
    const Str why = "Cannot write " + path + ": " + strerror(errno);
    unlink(tmp.c_str());
    return why;
}
inline bool folder(const Str& path) {   // with those above it
    for (size_t at = 1; at != Str::npos;) {
        at = path.find('/', at + 1);
        if (mkdir(path.substr(0, at).c_str(), 0755) != 0 && errno != EEXIST && errno != EROFS && errno != EACCES) return false;
    }
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
inline std::vector<Str> names(const Str& path) {
    std::vector<Str> r;
    DIR* const d = opendir(path.c_str());
    for (struct dirent* e; d && (e = readdir(d)) != 0;) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) r.push_back(e->d_name);
    if (d) closedir(d);
    return r;
}
inline void removeFolder(const Str& path) {   // ours: files only, one level below at the most
    const std::vector<Str> n = names(path);
    for (size_t i = 0; i < n.size(); ++i) if (unlink((path + "/" + n[i]).c_str()) != 0) {
        const std::vector<Str> m = names(path + "/" + n[i]);
        for (size_t k = 0; k < m.size(); ++k) unlink((path + "/" + n[i] + "/" + m[k]).c_str());
        rmdir((path + "/" + n[i]).c_str());
    }
    rmdir(path.c_str());
}

struct Log { virtual ~Log() {} virtual void line(const Str& s) = 0; };
// the slot the loader started at this boot: 'a', 'b' or 0; root: "" (a folder in the tests); info: the loader's file
inline char runningSlot(const Str& info) {
    Str s;
    if (!readAll(info, &s)) return 0;
    const size_t at = s.find("running=");
    return at != Str::npos && (s[at + 8] == 'a' || s[at + 8] == 'b') ? s[at + 8] : (char)0;
}
inline char otherSlot(const Str& root, char running) {   // without a choice: the one that does not run
    Str s;
    if (running) return running == 'a' ? 'b' : 'a';
    return readAll(root + NBT_RT "/slot", &s) && !s.empty() && (s[0] == 'b' || s[0] == 'B') ? 'b' : 'a';
}
inline Str fileLine(const char* what, const Str& path, size_t size) {
    char b[200];
    snprintf(b, sizeof(b), "  %-5s %-34s %9lu bytes", what, path.substr(path.rfind('/') + 1).substr(0, 60).c_str(), (unsigned long)size);
    return b;
}
// "" or why not; wanted: 'a', 'b' or 0 (the one that does not run); slot: where it went
inline Str install(const Package& p, const Str& root, const Str& info, char wanted, Log* log, char* slot) {
    const char running = runningSlot(info);
    *slot = wanted ? wanted : otherSlot(root, running);
    const Str rt = root + NBT_RT, dir = rt + "/slot-" + *slot, plugin = root + NBT_PLUGIN;
    std::vector<size_t> todo;
    size_t need = 0;
    char b[300];
    snprintf(b, sizeof(b), "Package %s, %lu files", p.version.c_str(), (unsigned long)p.files.size());
    log->line(b);
    snprintf(b, sizeof(b), "Installing into slot %c (running now: %s)", *slot - 'a' + 'A', running ? running == 'a' ? "A" : "B" : "none");
    log->line(b);
    if (!folder(rt) || !folder(dir) || !folder(plugin)) return "Cannot make the folder " + dir + ": " + strerror(errno);
    std::vector<Str> path(p.files.size());
    bool loader = false;
    for (size_t i = 0; i < p.files.size(); ++i) {
        const File& f = p.files[i];
        const bool inSlot = f.target.compare(0, 7, "{slot}/") == 0, inPlugin = f.target.compare(0, sizeof(NBT_PLUGIN) - 1, NBT_PLUGIN) == 0;
        path[i] = inSlot ? dir + f.target.substr(6) : root + f.target;
        Str now;
        if (readAll(path[i], &now) && now == f.data) { if (!inPlugin) chmod(path[i].c_str(), (mode_t)f.mode); log->line(fileLine("same", path[i], f.size)); continue; }
        need += f.size;
        if (inPlugin) loader = true; else todo.push_back(i);
    }
    struct statvfs vfs;
    if (statvfs(rt.c_str(), &vfs) == 0 && (double)vfs.f_bavail * vfs.f_frsize < (double)need + kSpare) {
        snprintf(b, sizeof(b), "Not enough space: %lu KB needed, %lu KB free.", (unsigned long)((need + kSpare) >> 10), (unsigned long)((double)vfs.f_bavail * vfs.f_frsize / 1024));
        return b;
    }
    snprintf(b, sizeof(b), "  %lu of %lu files to write, %lu KB", (unsigned long)todo.size() + loader, (unsigned long)p.files.size(), (unsigned long)(need >> 10));
    log->line(b);
    Str err = put(dir + "/unproven", "", 0644);      // first: not started until complete
    if (!err.empty()) return err;
    unlink((dir + "/proven").c_str());
    for (size_t k = 0; k < todo.size(); ++k) {
        const File& f = p.files[todo[k]];
        const Str& to = path[todo[k]];
        if (!folder(to.substr(0, to.rfind('/')))) return "Cannot make a folder for " + to;
        log->line(fileLine("write", to, f.size));
        if (!(err = put(to, f.data, f.mode)).empty()) return err;
    }
    const std::vector<Str> old = names(dir);         // of an older version: boot.sh would start a program it finds
    for (size_t i = 0; i < old.size(); ++i) {
        bool keep = old[i] == "unproven" || old[i] == "version";
        for (size_t k = 0; k < p.files.size(); ++k) keep = keep || path[k] == dir + "/" + old[i];
        if (keep) continue;
        log->line("  remove " + old[i] + " (not in this package)");
        if (unlink((dir + "/" + old[i]).c_str()) != 0) removeFolder(dir + "/" + old[i]);
    }
    if (!(err = put(dir + "/version", p.version + "\n", 0644)).empty()) return err;
    const std::vector<Str> there = names(plugin);
    size_t own = 0;
    for (size_t i = 0; i < p.files.size(); ++i) own += p.files[i].target.compare(0, sizeof(NBT_PLUGIN) - 1, NBT_PLUGIN) == 0;
    if (own && (loader || there.size() != own)) {    // the loader and its manifest: both new or both old, never one of each
        const Str fresh = rt + "/plugin.new", before = rt + "/plugin.old";
        removeFolder(fresh);
        removeFolder(before);
        if (!folder(fresh)) return "Cannot make the folder " + fresh;
        for (size_t i = 0; i < p.files.size(); ++i)
            if (p.files[i].target.compare(0, sizeof(NBT_PLUGIN) - 1, NBT_PLUGIN) == 0 && !(err = put(fresh + p.files[i].target.substr(sizeof(NBT_PLUGIN) - 1), p.files[i].data, p.files[i].mode)).empty()) return err;
        if (rename(plugin.c_str(), before.c_str()) != 0) return "Cannot replace " + plugin + ": " + strerror(errno);
        if (rename(fresh.c_str(), plugin.c_str()) != 0) { const Str why = strerror(errno); rename(before.c_str(), plugin.c_str()); return "Cannot replace " + plugin + ": " + why; }
        removeFolder(before);
        log->line("  the loader and the manifest swapped in");
    }
    if (unlink((dir + "/unproven").c_str()) != 0) return "Cannot remove the mark in " + dir;
    if (!(err = put(rt + "/slot", Str(1, *slot) + "\n", 0644)).empty()) return err;
    sync();
    snprintf(b, sizeof(b), "Slot %c is complete and is used from the next start on.", *slot - 'a' + 'A');
    log->line(b);
    return "";
}

}   // namespace update
#endif
