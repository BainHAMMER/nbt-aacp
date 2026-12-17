// term.hpp - a shell in a pseudo-terminal, for the Terminal page (nbt_remote).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// The shell is started through this program itself (--shell): that new process has one thread, so it can make the terminal its
// own and become the shell. (QNX has no fork() for a program with threads.)
#ifndef NBT_REMOTE_TERM_HPP
#define NBT_REMOTE_TERM_HPP

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#ifdef __QNX__
#include <spawn.h>
#endif

extern char** environ;

namespace term {

class Terminal {
public:
    Terminal() : fd_(-1), pid_(-1) {}
    ~Terminal() { end(); }
    int fd() const { return fd_; }
    bool wants() const { return !in_.empty(); }          // has something for the shell
    // "" or why not; exe: this program
    std::string start(const std::string& exe, int cols, int rows) {
        int slave = -1;
#ifdef __QNX__
        for (const char* a = "pqrstuvwxyz"; *a && fd_ < 0; ++a) for (const char* b = "0123456789abcdef"; *b; ++b) {   // devc-pty's
            char name[16];
            snprintf(name, sizeof(name), "/dev/pty%c%c", *a, *b);
            if ((fd_ = open(name, O_RDWR | O_NOCTTY)) < 0) { if (errno == ENOENT) break; continue; }
            name[5] = 't';
            if ((slave = open(name, O_RDWR | O_NOCTTY)) >= 0) break;
            close(fd_);
            fd_ = -1;
        }
#else
        fd_ = posix_openpt(O_RDWR | O_NOCTTY);
        if (fd_ >= 0 && grantpt(fd_) == 0 && unlockpt(fd_) == 0) slave = open(ptsname(fd_), O_RDWR | O_NOCTTY);
#endif
        if (fd_ < 0 || slave < 0) { const std::string why = fd_ < 0 ? "no free pseudo-terminal" : strerror(errno); end(); return why; }
        size(cols, rows);
        char* const argv[] = { (char*)exe.c_str(), (char*)"--shell", 0 };
#ifdef __QNX__
        int map[3] = { slave, slave, slave };
        struct inheritance inh;
        memset(&inh, 0, sizeof(inh));
        inh.flags = SPAWN_SETSIGDEF | SPAWN_SETSIGMASK;   // no group of its own: then it could not begin a session (shell())
        sigfillset(&inh.sigdefault);
        sigemptyset(&inh.sigmask);
        pid_ = spawn(exe.c_str(), 3, map, &inh, argv, environ);
#else
        pid_ = fork();
        if (pid_ == 0) { dup2(slave, 0); dup2(slave, 1); dup2(slave, 2); for (int i = 3; i < 64; ++i) close(i); execv(argv[0], argv); _exit(127); }
#endif
        const std::string why = pid_ < 0 ? strerror(errno) : "";
        close(slave);
        fcntl(fd_, F_SETFL, fcntl(fd_, F_GETFL) | O_NONBLOCK);
        fcntl(fd_, F_SETFD, FD_CLOEXEC);
        if (pid_ < 0) end();
        return why;
    }
    void size(int cols, int rows) {
        struct winsize w;
        memset(&w, 0, sizeof(w));
        w.ws_col = (unsigned short)(cols < 2 ? 2 : cols > 500 ? 500 : cols);
        w.ws_row = (unsigned short)(rows < 2 ? 2 : rows > 300 ? 300 : rows);
        if (fd_ >= 0 && ioctl(fd_, TIOCSWINSZ, &w) != 0) {}
#ifdef __QNX__
        if (pid_ > 0) kill(-pid_, SIGWINCH);
#endif
    }
    void type(const std::string& s) { if (in_.size() < 256 * 1024) in_ += s; send(); }
    void send() {
        while (fd_ >= 0 && !in_.empty()) {
            const ssize_t n = write(fd_, in_.data(), in_.size() > 1024 ? 1024 : in_.size());
            if (n <= 0) return;
            in_.erase(0, (size_t)n);
        }
    }
    // what the shell has written; false: it is gone
    bool read(std::string* out) {
        char b[8192];
        const ssize_t n = ::read(fd_, b, sizeof(b));
        if (n > 0) { out->assign(b, (size_t)n); return true; }
        return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
    }
    void end() {
        if (fd_ >= 0) close(fd_);      // the programs in it get a SIGHUP
        fd_ = -1;
        if (pid_ <= 0) return;
        kill(-pid_, SIGHUP);
        for (int i = 0; i < 20; ++i) { if (waitpid(pid_, 0, WNOHANG) != 0) { pid_ = -1; return; } usleep(5000); }
        kill(-pid_, SIGKILL);
        waitpid(pid_, 0, 0);
        pid_ = -1;
    }
private:
    Terminal(const Terminal&);
    Terminal& operator=(const Terminal&);
    int fd_;
    pid_t pid_;
    std::string in_;
};

// --shell: our input is the terminal; becomes the shell
inline int shell() {
    // a session of its own with this terminal as its controlling one: without it Ctrl+C reaches nobody (car 2026-12-16: "won't
    // have full job control", as the leader of a process group cannot begin a session)
    if (setsid() < 0) printf("setsid: %s\r\n", strerror(errno));
#ifdef __QNX__
    if (tcsetsid(0, getpid()) != 0) printf("tcsetsid: %s\r\n", strerror(errno));
    setenv("LD_LIBRARY_PATH", "/lib:/usr/lib:/opt/sys/lib", 1);
    setenv("PATH", "/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin:/opt/bin:/opt/mm/bin", 1);
    const char* const home = "/fs/ram3";
#else
    if (ioctl(0, TIOCSCTTY, 0) != 0) {}
    const char* const home = "/tmp";
#endif
    tcsetpgrp(0, getpid());
    struct termios t;
    if (tcgetattr(0, &t) == 0) {
        t.c_iflag |= ICRNL | IXON;
        t.c_oflag |= OPOST | ONLCR;
        t.c_lflag |= ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN;
        t.c_cc[VERASE] = 0x7F;
        t.c_cc[VINTR] = 3;
        t.c_cc[VEOF] = 4;
        t.c_cc[VSUSP] = 26;
        tcsetattr(0, TCSANOW, &t);
    }
    setenv("TERM", "xterm", 1);
    setenv("HOME", home, 1);
    setenv("PS1", "# ", 0);
    if (chdir(home) != 0 && chdir("/") != 0) {}
    fflush(stdout);
    execl("/bin/sh", "sh", (char*)0);
    printf("/bin/sh: %s\r\n", strerror(errno));
    return 1;
}

}   // namespace term
#endif
