// web.hpp - the pure parts of nbt_remote's web server: HTTP requests, Basic authentication, form fields, [[tokens]] in
// the templates, the language files (JSON), WebSocket frames. No sockets, no files; host-tested (test_remote_host.cpp).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
#ifndef NBT_REMOTE_WEB_HPP
#define NBT_REMOTE_WEB_HPP
#include <map>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

namespace web {

typedef std::map<std::string, std::string> Map;
enum { kMaxHeader = 16 * 1024, kMaxBody = 16 * 1024, kMaxFrame = 16 * 1024 };

inline std::string lower(std::string s) {
    for (size_t i = 0; i < s.size(); ++i) if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (char)(s[i] + 32);
    return s;
}
inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}
inline std::string num(long long v) { char b[32]; snprintf(b, sizeof(b), "%lld", v); return b; }

// ---- base64, SHA-1 (the login, the WebSocket's accept key) ----------------------------------------------------------
inline std::string base64(const std::string& in) {
    static const char* const t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        const size_t n = in.size() - i;
        const unsigned v = (unsigned)(uint8_t)in[i] << 16 | (n > 1 ? (unsigned)(uint8_t)in[i + 1] << 8 : 0) |
                           (n > 2 ? (unsigned)(uint8_t)in[i + 2] : 0);
        out += t[v >> 18 & 63];
        out += t[v >> 12 & 63];
        out += n > 1 ? t[v >> 6 & 63] : '=';
        out += n > 2 ? t[v & 63] : '=';
    }
    return out;
}
inline bool unbase64(const std::string& in, std::string* out) {
    unsigned v = 0;
    int bits = 0;
    out->clear();
    for (size_t i = 0; i < in.size() && in[i] != '='; ++i) {
        const char c = in[i];
        const int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
                      : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (d < 0) return false;
        v = v << 6 | (unsigned)d;
        if ((bits += 6) >= 8) { bits -= 8; *out += (char)(v >> bits & 0xFF); }
    }
    return true;
}
inline uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }
inline std::string sha1(std::string m) {
    uint32_t h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    const uint64_t bits = (uint64_t)m.size() * 8;
    m += (char)0x80;
    while (m.size() % 64 != 56) m += (char)0;
    for (int i = 7; i >= 0; --i) m += (char)(bits >> (8 * i) & 0xFF);
    for (size_t o = 0; o < m.size(); o += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t)(uint8_t)m[o + 4 * i] << 24 | (uint32_t)(uint8_t)m[o + 4 * i + 1] << 16 |
                   (uint32_t)(uint8_t)m[o + 4 * i + 2] << 8 | (uint32_t)(uint8_t)m[o + 4 * i + 3];
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            const uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
            const uint32_t k = i < 20 ? 0x5A827999u : i < 40 ? 0x6ED9EBA1u : i < 60 ? 0x8F1BBCDCu : 0xCA62C1D6u;
            const uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::string out;
    for (int i = 0; i < 5; ++i) for (int k = 3; k >= 0; --k) out += (char)(h[i] >> (8 * k) & 0xFF);
    return out;
}

// ---- requests -------------------------------------------------------------------------------------------------------
struct Request {
    std::string method, path, query, body;
    Map headers;   // names in lower case
    std::string header(const char* name) const { Map::const_iterator i = headers.find(name); return i == headers.end() ? "" : i->second; }
};
// the first request in buf: its length, 0 = not all there yet, -1 = not a request we take (the connection is closed)
// headOnly: without its body (an upload, which is not kept in memory)
inline long parseRequest(const std::string& buf, Request* r, bool headOnly = false) {
    const size_t end = buf.find("\r\n\r\n");
    if (end == std::string::npos) return buf.size() > kMaxHeader ? -1 : 0;
    if (end > kMaxHeader) return -1;
    *r = Request();
    size_t at = buf.find("\r\n");
    const std::string line = buf.substr(0, at);
    const size_t s1 = line.find(' '), s2 = line.rfind(' ');
    if (s1 == std::string::npos || s2 == s1 || line.compare(s2 + 1, 7, "HTTP/1.") != 0) return -1;
    r->method = line.substr(0, s1);
    const std::string url = line.substr(s1 + 1, s2 - s1 - 1);
    const size_t q = url.find('?');
    r->path = url.substr(0, q);
    if (q != std::string::npos) r->query = url.substr(q + 1);
    if (r->path.empty() || r->path[0] != '/') return -1;
    while (at < end) {
        const size_t from = at + 2, to = buf.find("\r\n", from);
        const std::string h = buf.substr(from, to - from);
        const size_t c = h.find(':');
        if (c == std::string::npos || !c) return -1;
        r->headers[lower(h.substr(0, c))] = trim(h.substr(c + 1));
        at = to;
    }
    if (!r->header("transfer-encoding").empty()) return -1;
    if (headOnly) return (long)(end + 4);
    const std::string n = r->header("content-length");
    const unsigned long body = n.empty() ? 0 : strtoul(n.c_str(), 0, 10);
    if (body > kMaxBody) return -1;
    if (buf.size() < end + 4 + body) return 0;
    r->body = buf.substr(end + 4, body);
    return (long)(end + 4 + body);
}

inline std::string urlDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') o += ' ';
        else if (s[i] == '%' && i + 2 < s.size() && strchr("0123456789abcdefABCDEF", s[i + 1]) && strchr("0123456789abcdefABCDEF", s[i + 2])) {
            o += (char)strtoul(s.substr(i + 1, 2).c_str(), 0, 16);
            i += 2;
        } else o += s[i];
    }
    return o;
}
inline std::string urlEncode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        const uint8_t c = (uint8_t)s[i];
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || strchr("-_.~", c)) { if (c) o += (char)c; }
        else { char b[4]; snprintf(b, sizeof(b), "%%%02X", c); o += b; }
    }
    return o;
}
inline std::string escape(const std::string& s) {   // into HTML
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) o += s[i] == '&' ? "&amp;" : s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;" : s[i] == '"' ? "&quot;" : std::string(1, s[i]);
    return o;
}
inline Map fields(const std::string& s) {   // a=b&c=d: the query, a form
    Map m;
    for (size_t i = 0; i < s.size();) {
        size_t e = s.find('&', i);
        if (e == std::string::npos) e = s.size();
        const std::string p = s.substr(i, e - i);
        const size_t q = p.find('=');
        if (!p.empty()) m[urlDecode(p.substr(0, q))] = q == std::string::npos ? "" : urlDecode(p.substr(q + 1));
        i = e + 1;
    }
    return m;
}
// the Authorization header against "user:password"; as long for a wrong password as for a right one
inline bool authorized(const std::string& header, const std::string& login) {
    std::string d;
    if (lower(header.substr(0, 6)) != "basic " || !unbase64(trim(header.substr(6)), &d)) return false;
    unsigned diff = (unsigned)(d.size() ^ login.size());
    for (size_t i = 0; i < login.size(); ++i) diff |= (unsigned)(uint8_t)login[i] ^ (i < d.size() ? (uint8_t)d[i] : 0x100u);
    return !diff;
}
// a page of another site must not press keys with the browser's saved login: its Origin is not our own address
inline bool sameOrigin(const Request& r) {
    const std::string o = r.header("origin");
    if (o.empty()) return true;
    const size_t p = o.find("://");
    return p != std::string::npos && lower(o.substr(p + 3)) == lower(r.header("host"));
}
// a path inside the folder: no "..", no "\"
inline bool safePath(const std::string& p) { return p.find("..") == std::string::npos && p.find('\\') == std::string::npos && p.find('\0') == std::string::npos; }
inline const char* mime(const std::string& path) {
    static const char* const t[][2] = { { ".html", "text/html; charset=utf-8" }, { ".js", "text/javascript; charset=utf-8" },
        { ".css", "text/css; charset=utf-8" }, { ".png", "image/png" }, { ".svg", "image/svg+xml" }, { ".woff2", "font/woff2" },
        { ".json", "application/json" }, { ".txt", "text/plain; charset=utf-8" } };
    const size_t d = path.rfind('.');
    if (d != std::string::npos) for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); ++i) if (path.substr(d) == t[i][0]) return t[i][1];
    return "application/octet-stream";
}

// ---- templates: [[token]] -> its value; one without a value stays as its own text (the English one) -----------------
inline std::string replaceTokens(const std::string& in, const Map& tokens) {
    std::string out;
    size_t i = 0;
    for (;;) {
        size_t a = in.find("[[", i);
        const size_t b = a == std::string::npos ? a : in.find("]]", a);
        if (b == std::string::npos) return out + in.substr(i);
        a = in.rfind("[[", b);   // the nearest one before the ]]
        const std::string key = in.substr(a + 2, b - a - 2);
        Map::const_iterator t = tokens.find(key);
        out += in.substr(i, a - i);
        out += key.empty() ? "[[]]" : t == tokens.end() ? key : t->second;
        i = b + 2;
    }
}

// ---- JSON: an object's values, those of inner objects under "outer/inner"; arrays are not used here -----------------
class Json {
public:
    static bool parse(const std::string& s, Map* out) { Json j(s); return j.object("", out) && (j.space(), j.i_ == s.size()); }
    static std::string quote(const std::string& s) {
        std::string o = "\"";
        for (size_t i = 0; i < s.size(); ++i) {
            const uint8_t c = (uint8_t)s[i];
            if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
            else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
            else o += (char)c;
        }
        return o + "\"";
    }
private:
    explicit Json(const std::string& s) : s_(s), i_(0), depth_(0) {}
    void space() { while (i_ < s_.size() && strchr(" \t\r\n", s_[i_]) && s_[i_]) ++i_; }
    bool take(char c) { space(); if (i_ >= s_.size() || s_[i_] != c) return false; ++i_; return true; }
    static void utf8(unsigned c, std::string* o) {
        if (c < 0x80) *o += (char)c;
        else if (c < 0x800) { *o += (char)(0xC0 | c >> 6); *o += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { *o += (char)(0xE0 | c >> 12); *o += (char)(0x80 | (c >> 6 & 63)); *o += (char)(0x80 | (c & 63)); }
        else { *o += (char)(0xF0 | c >> 18); *o += (char)(0x80 | (c >> 12 & 63)); *o += (char)(0x80 | (c >> 6 & 63)); *o += (char)(0x80 | (c & 63)); }
    }
    bool hex4(unsigned* v) {
        if (i_ + 4 > s_.size()) return false;
        *v = (unsigned)strtoul(s_.substr(i_, 4).c_str(), 0, 16);
        i_ += 4;
        return true;
    }
    bool string(std::string* o) {
        if (!take('"')) return false;
        o->clear();
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"') return true;
            if (c != '\\') { *o += c; continue; }
            if (i_ >= s_.size()) return false;
            const char e = s_[i_++];
            unsigned v, w;
            switch (e) {
                case 'n': *o += '\n'; break;
                case 't': *o += '\t'; break;
                case 'r': *o += '\r'; break;
                case 'b': *o += '\b'; break;
                case 'f': *o += '\f'; break;
                case 'u':
                    if (!hex4(&v)) return false;
                    if (v >= 0xD800 && v < 0xDC00 && s_.compare(i_, 2, "\\u") == 0) {
                        i_ += 2;
                        if (!hex4(&w)) return false;
                        v = 0x10000 + ((v - 0xD800) << 10) + (w - 0xDC00);
                    }
                    utf8(v, o);
                    break;
                default: *o += e;
            }
        }
        return false;
    }
    bool object(const std::string& prefix, Map* out) {
        if (++depth_ > 4 || !take('{')) return false;
        if (take('}')) { --depth_; return true; }
        do {
            std::string k, v;
            if (!string(&k) || !take(':')) return false;
            space();
            if (i_ >= s_.size()) return false;
            if (s_[i_] == '"') { if (!string(&v)) return false; (*out)[prefix + k] = v; }
            else if (s_[i_] == '{') { if (!object(prefix + k + "/", out)) return false; }
            else {
                while (i_ < s_.size() && !strchr(",} \t\r\n[", s_[i_])) v += s_[i_++];
                if (v.empty()) return false;
                (*out)[prefix + k] = v;
            }
        } while (take(','));
        --depth_;
        return take('}');
    }
    const std::string& s_;
    size_t i_;
    int depth_;
};

// ---- WebSocket ------------------------------------------------------------------------------------------------------
inline std::string wsAccept(const std::string& key) { return base64(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")); }
enum { kWsText = 1, kWsBinary = 2, kWsClose = 8, kWsPing = 9, kWsPong = 10 };
inline std::string wsFrame(int op, const std::string& d) {
    std::string f(1, (char)(0x80 | op));
    if (d.size() < 126) f += (char)d.size();
    else if (d.size() < 65536) { f += (char)126; f += (char)(d.size() >> 8); f += (char)(d.size() & 0xFF); }
    else { f += (char)127; for (int i = 7; i >= 0; --i) f += (char)((uint64_t)d.size() >> (8 * i) & 0xFF); }
    return f + d;
}
// the first frame in buf: its length, 0 = not all there yet, -1 = not one we take (unmasked, in pieces, too long)
inline long wsParse(const std::string& buf, int* op, std::string* d) {
    if (buf.size() < 2) return 0;
    const uint8_t b0 = (uint8_t)buf[0], b1 = (uint8_t)buf[1];
    if (!(b0 & 0x80) || (b0 & 0x70) || !(b1 & 0x80)) return -1;
    size_t n = b1 & 127, h = 2;
    if (n == 127) return -1;
    if (n == 126) { if (buf.size() < 4) return 0; n = (size_t)(uint8_t)buf[2] << 8 | (uint8_t)buf[3]; h = 4; }
    if (n > kMaxFrame) return -1;
    if (buf.size() < h + 4 + n) return 0;
    *op = b0 & 15;
    d->resize(n);
    for (size_t i = 0; i < n; ++i) (*d)[i] = (char)(buf[h + 4 + i] ^ buf[h + (i & 3)]);
    return (long)(h + 4 + n);
}

}   // namespace web
#endif
