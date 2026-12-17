// tls.hpp - https for the web server (nbt_remote): Mbed TLS around the connections, on the same port as http (a TLS connection
// begins with 0x16). The certificate is the car's own, made once with --make-cert (web-server.sh, when the server is enabled; deleted
// when it is disabled): a key on P-256, self-signed, so the browser asks once whether to trust it.
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
#ifndef NBT_REMOTE_TLS_HPP
#define NBT_REMOTE_TLS_HPP

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <string>
#ifdef NBT_TLS
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/x509_csr.h"
#include "psa/crypto.h"
#endif

namespace tls {

typedef std::string Str;

#ifdef NBT_TLS
inline Str error(int r) { char b[120]; mbedtls_strerror(r, b, sizeof(b)); char n[160]; snprintf(n, sizeof(n), "-0x%04x %s", (unsigned)-r, b); return n; }

class Random {
public:
    Random() : ok_(false) {
        mbedtls_entropy_init(&e_);
        mbedtls_ctr_drbg_init(&d_);
        ok_ = mbedtls_ctr_drbg_seed(&d_, mbedtls_entropy_func, &e_, (const unsigned char*)"nbt_remote", 10) == 0;
    }
    ~Random() { mbedtls_ctr_drbg_free(&d_); mbedtls_entropy_free(&e_); }
    bool ok() const { return ok_; }
    mbedtls_ctr_drbg_context* get() { return &d_; }
private:
    mbedtls_entropy_context e_;
    mbedtls_ctr_drbg_context d_;
    bool ok_;
};

// a new key and certificate into path (key, then certificate, PEM, mode 600); "" or what failed
inline Str makeCert(const Str& path) {
    psa_crypto_init();
    Random rnd;
    if (!rnd.ok()) return "no random numbers";
    mbedtls_pk_context key;
    mbedtls_x509write_cert crt;
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&crt);
    Str err;
    unsigned char serial[16], keyPem[1024], crtPem[2048];
    int r = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (!r) r = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), mbedtls_ctr_drbg_random, rnd.get());
    if (!r) r = mbedtls_ctr_drbg_random(rnd.get(), serial, sizeof(serial));
    serial[0] &= 0x7f;   // a positive number
    if (!r) {
        mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&crt, &key);
        mbedtls_x509write_crt_set_issuer_key(&crt, &key);
        r = mbedtls_x509write_crt_set_subject_name(&crt, "CN=iDrive NBT,O=NBT Android Auto");
    }
    if (!r) r = mbedtls_x509write_crt_set_issuer_name(&crt, "CN=iDrive NBT,O=NBT Android Auto");
    if (!r) r = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial));
    if (!r) r = mbedtls_x509write_crt_set_validity(&crt, "20250101000000", "20491231235959");   // the car's clock may be off
    if (!r) r = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
    if (!r) {
        static const unsigned char ip[4] = { 169, 254, 199, 99 };   // the ENET cable's address; others: the browser's warning only
        mbedtls_x509_san_list dns, addr;
        memset(&dns, 0, sizeof(dns));
        memset(&addr, 0, sizeof(addr));
        addr.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
        addr.node.san.unstructured_name.p = (unsigned char*)ip;
        addr.node.san.unstructured_name.len = 4;
        dns.node.type = MBEDTLS_X509_SAN_DNS_NAME;
        dns.node.san.unstructured_name.p = (unsigned char*)"nbt";
        dns.node.san.unstructured_name.len = 3;
        dns.next = &addr;
        r = mbedtls_x509write_crt_set_subject_alternative_name(&crt, &dns);
    }
    if (!r) r = mbedtls_pk_write_key_pem(&key, keyPem, sizeof(keyPem));
    if (!r) r = mbedtls_x509write_crt_pem(&crt, crtPem, sizeof(crtPem), mbedtls_ctr_drbg_random, rnd.get());
    if (r) err = error(r);
    else {
        const Str tmp = path + ".tmp";
        FILE* f = fopen(tmp.c_str(), "w");
        if (f) chmod(tmp.c_str(), 0600);
        const bool ok = f && fputs((const char*)keyPem, f) >= 0 && fputs((const char*)crtPem, f) >= 0;
        if (f && fclose(f) != 0) err = strerror(errno);
        if (!ok || !err.empty() || rename(tmp.c_str(), path.c_str()) != 0) { if (err.empty()) err = strerror(errno); unlink(tmp.c_str()); }
    }
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&key);
    return err;
}

class Server {
public:
    Server() : ready_(false) { mbedtls_ssl_config_init(&conf_); mbedtls_x509_crt_init(&crt_); mbedtls_pk_init(&key_); }
    ~Server() { mbedtls_ssl_config_free(&conf_); mbedtls_x509_crt_free(&crt_); mbedtls_pk_free(&key_); }
    Str load(const Str& path) {   // "" or why not
        psa_crypto_init();
        if (!rnd_.ok()) return "no random numbers";
        int r = mbedtls_x509_crt_parse_file(&crt_, path.c_str());
        if (!r) r = mbedtls_pk_parse_keyfile(&key_, path.c_str(), 0, mbedtls_ctr_drbg_random, rnd_.get());
        if (!r) r = mbedtls_ssl_config_defaults(&conf_, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
        if (!r) {
            mbedtls_ssl_conf_rng(&conf_, mbedtls_ctr_drbg_random, rnd_.get());
            mbedtls_ssl_conf_max_tls_version(&conf_, MBEDTLS_SSL_VERSION_TLS1_2);
            r = mbedtls_ssl_conf_own_cert(&conf_, &crt_, &key_);
        }
        ready_ = !r;
        return r ? error(r) : Str();
    }
    bool ready() const { return ready_; }
    mbedtls_ssl_config* conf() { return &conf_; }
private:
    Random rnd_;
    mbedtls_ssl_config conf_;
    mbedtls_x509_crt crt_;
    mbedtls_pk_context key_;
    bool ready_;
};

// one connection; read and write as recv / send: > 0 bytes, 0 the end, -1 with errno (EAGAIN: not yet)
class Session {
public:
    Session(Server& s, int fd) : fd_(fd), done_(false), failed_(false), wantWrite_(false), why_(0) {
        mbedtls_ssl_init(&ssl_);
        if (mbedtls_ssl_setup(&ssl_, s.conf()) != 0) failed_ = true;
        mbedtls_ssl_set_bio(&ssl_, this, sendCb, recvCb, 0);
    }
    ~Session() { mbedtls_ssl_free(&ssl_); }
    bool done() const { return done_; }
    bool failed() const { return failed_; }
    int why() const { return why_; }
    bool wantsWrite() const { return !done_ && wantWrite_; }   // the handshake waits to write; after it, what is to be sent says so
    bool pending() { return done_ && mbedtls_ssl_check_pending(&ssl_); }   // read already, from the socket: it will not say so again
    bool step() {   // the handshake: true when it is over
        if (done_ || failed_) return done_;
        wantWrite_ = false;
        const int r = mbedtls_ssl_handshake(&ssl_);
        if (!r) done_ = true;
        else if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) { failed_ = true; why_ = r; }
        return done_;
    }
    ssize_t read(char* b, size_t n) {
        wantWrite_ = false;   // only what the last call said (car 2026-12-17: left set, it kept poll() from waiting: a busy loop)
        if (!ready()) return -1;
        const int r = mbedtls_ssl_read(&ssl_, (unsigned char*)b, n);
        return r > 0 ? r : result(r);
    }
    ssize_t write(const char* b, size_t n) {
        wantWrite_ = false;
        if (!ready()) return -1;
        const int r = mbedtls_ssl_write(&ssl_, (const unsigned char*)b, n);
        return r > 0 ? r : result(r);
    }
private:
    mbedtls_ssl_context ssl_;
    int fd_;
    bool done_, failed_, wantWrite_;
    int why_;
    bool ready() {
        if (!done_) step();
        if (failed_) { errno = ECONNRESET; return false; }
        if (!done_) { errno = EAGAIN; return false; }
        return true;
    }
    ssize_t result(int r) {
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) { errno = EAGAIN; return -1; }
        if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == MBEDTLS_ERR_SSL_CONN_EOF) return 0;
        why_ = r;
        errno = ECONNRESET;
        return -1;
    }
    static int sendCb(void* p, const unsigned char* b, size_t n) {
        Session* const s = (Session*)p;
        const ssize_t k = ::send(s->fd_, b, n, 0);
        if (k >= 0) return (int)k;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) { s->wantWrite_ = true; return MBEDTLS_ERR_SSL_WANT_WRITE; }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    static int recvCb(void* p, unsigned char* b, size_t n) {
        const ssize_t k = ::recv(((Session*)p)->fd_, b, n, 0);
        if (k >= 0) return (int)k;
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    Session(const Session&);
    Session& operator=(const Session&);
};
#else   // built without Mbed TLS: http only
inline Str error(int) { return ""; }
inline Str makeCert(const Str&) { return "built without TLS"; }
class Server { public: Str load(const Str&) { return "built without TLS"; } bool ready() const { return false; } };
class Session {
public:
    Session(Server&, int) {}
    bool done() const { return false; } bool failed() const { return true; } int why() const { return 0; } bool wantsWrite() const { return false; }
    bool pending() { return false; } bool step() { return false; }
    ssize_t read(char*, size_t) { errno = ECONNRESET; return -1; } ssize_t write(const char*, size_t) { errno = ECONNRESET; return -1; }
};
#endif

}   // namespace tls
#endif
