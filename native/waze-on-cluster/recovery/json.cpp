// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace wocr {

namespace {

struct Parser {
    const std::string &s;
    size_t i = 0;
    int depth = 0;
    explicit Parser(const std::string &text) : s(text) {}

    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++; }
    bool lit(const char *w) {
        size_t n = strlen(w);
        if (s.compare(i, n, w) != 0) return false;
        i += n;
        return true;
    }
    static void utf8(std::string &out, unsigned cp) {
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xc0 | (cp >> 6)); out += char(0x80 | (cp & 0x3f)); }
        else if (cp < 0x10000) { out += char(0xe0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3f)); out += char(0x80 | (cp & 0x3f)); }
        else { out += char(0xf0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3f)); out += char(0x80 | ((cp >> 6) & 0x3f)); out += char(0x80 | (cp & 0x3f)); }
    }
    bool hex4(unsigned &v) {
        if (i + 4 > s.size()) return false;
        v = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') v |= unsigned(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= unsigned(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string &out) {
        if (i >= s.size() || s[i] != '"') return false;
        i++;
        for (;;) {
            if (i >= s.size()) return false;
            unsigned char c = (unsigned char)s[i++];
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') { out += char(c); continue; }
            if (i >= s.size()) return false;
            char e = s[i++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned v;
                if (!hex4(v)) return false;
                if (v >= 0xd800 && v < 0xdc00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    size_t save = i;
                    i += 2;
                    unsigned lo;
                    if (hex4(lo) && lo >= 0xdc00 && lo < 0xe000) { utf8(out, 0x10000 + ((v - 0xd800) << 10) + (lo - 0xdc00)); break; }
                    i = save;
                }
                utf8(out, v);
                break;
            }
            default: return false;
            }
        }
    }
    bool number(Json &out) {
        size_t b = i;
        if (i < s.size() && s[i] == '-') i++;
        if (i >= s.size()) return false;
        if (s[i] == '0') i++;
        else if (s[i] >= '1' && s[i] <= '9') { while (i < s.size() && isdigit((unsigned char)s[i])) i++; }
        else return false;
        if (i < s.size() && s[i] == '.') {
            i++;
            if (i >= s.size() || !isdigit((unsigned char)s[i])) return false;
            while (i < s.size() && isdigit((unsigned char)s[i])) i++;
        }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            i++;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
            if (i >= s.size() || !isdigit((unsigned char)s[i])) return false;
            while (i < s.size() && isdigit((unsigned char)s[i])) i++;
        }
        out = Json::num(strtod(s.substr(b, i - b).c_str(), nullptr));
        return true;
    }
    bool value(Json &out) {
        if (++depth > 512) return false;
        ws();
        if (i >= s.size()) return false;
        bool ok = true;
        char c = s[i];
        if (c == '{') {
            i++;
            out = Json::object();
            ws();
            if (i < s.size() && s[i] == '}') { i++; }
            else {
                for (;;) {
                    ws();
                    std::string k;
                    if (!string(k)) { ok = false; break; }
                    ws();
                    if (i >= s.size() || s[i] != ':') { ok = false; break; }
                    i++;
                    Json v;
                    if (!value(v)) { ok = false; break; }
                    out.set(k, v);
                    ws();
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == '}') { i++; break; }
                    ok = false;
                    break;
                }
            }
        } else if (c == '[') {
            i++;
            out = Json::array();
            ws();
            if (i < s.size() && s[i] == ']') { i++; }
            else {
                for (;;) {
                    Json v;
                    if (!value(v)) { ok = false; break; }
                    out.a.push_back(v);
                    ws();
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == ']') { i++; break; }
                    ok = false;
                    break;
                }
            }
        } else if (c == '"') {
            out = Json::str("");
            ok = string(out.s);
        } else if (lit("true")) out = Json::boolean(true);
        else if (lit("false")) out = Json::boolean(false);
        else if (lit("null")) out = Json::null();
        else ok = number(out);
        depth--;
        return ok;
    }
};

/* Number.prototype.toString for a finite double: integers below 1e21 in
 * full, else the shortest digits that read back as the same value, with
 * JavaScript's exponent form. */
std::string jsNumber(double v) {
    if (!std::isfinite(v)) return "null";
    if (v == 0) return "0";
    char buf[64];
    if (std::fabs(v) < 1e21 && v == std::floor(v)) {
        snprintf(buf, sizeof buf, "%.0f", v);
        return buf;
    }
    for (int p = 1; p <= 17; p++) {
        snprintf(buf, sizeof buf, "%.*g", p, v);
        if (strtod(buf, nullptr) == v) break;
    }
    std::string r = buf;
    size_t e = r.find('e');
    if (e != std::string::npos) {
        std::string mant = r.substr(0, e), ex = r.substr(e + 1);
        char sign = ex[0] == '-' ? '-' : '+';
        size_t k = (ex[0] == '-' || ex[0] == '+') ? 1 : 0;
        while (k + 1 < ex.size() && ex[k] == '0') k++;
        r = mant + "e" + sign + ex.substr(k);
    }
    return r;
}

void dumpTo(const Json &j, std::string &out) {
    switch (j.t) {
    case Json::Undef:
    case Json::Null: out += "null"; break;
    case Json::Bool: out += j.b ? "true" : "false"; break;
    case Json::Num: out += jsNumber(j.n); break;
    case Json::Str: out += jsonQuote(j.s); break;
    case Json::Arr:
        out += '[';
        for (size_t k = 0; k < j.a.size(); k++) {
            if (k) out += ',';
            dumpTo(j.a[k], out);
        }
        out += ']';
        break;
    case Json::Obj: {
        out += '{';
        bool first = true;
        for (const auto &kv : j.o) {
            if (kv.second.t == Json::Undef) continue;
            if (!first) out += ',';
            first = false;
            out += jsonQuote(kv.first);
            out += ':';
            dumpTo(kv.second, out);
        }
        out += '}';
        break;
    }
    }
}

}  // namespace

std::string jsonQuote(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                snprintf(b, sizeof b, "\\u%04x", c);
                out += b;
            } else out += char(c);
        }
    }
    return out + "\"";
}

bool Json::parse(const std::string &text, Json &out) {
    Parser p(text);
    Json v;
    if (!p.value(v)) return false;
    p.ws();
    if (p.i != text.size()) return false;
    out = v;
    return true;
}

std::string Json::dump() const {
    if (t == Undef) return "";
    std::string out;
    dumpTo(*this, out);
    return out;
}

bool Json::truthy() const {
    switch (t) {
    case Undef:
    case Null: return false;
    case Bool: return b;
    case Num: return n != 0 && !std::isnan(n);
    case Str: return !s.empty();
    default: return true;
    }
}

const Json &Json::operator[](const std::string &k) const {
    static const Json none;
    if (t != Obj) return none;
    for (const auto &kv : o)
        if (kv.first == k) return kv.second;
    return none;
}

bool Json::has(const std::string &k) const {
    if (t != Obj) return false;
    for (const auto &kv : o)
        if (kv.first == k) return true;
    return false;
}

void Json::set(const std::string &k, const Json &v) {
    for (auto &kv : o)
        if (kv.first == k) { kv.second = v; return; }
    o.emplace_back(k, v);
}

std::string Json::jsString() const {
    switch (t) {
    case Undef: return "undefined";
    case Null: return "null";
    case Bool: return b ? "true" : "false";
    case Num: return jsNumber(n);
    case Str: return s;
    case Arr: {
        std::string r;
        for (size_t k = 0; k < a.size(); k++) {
            if (k) r += ',';
            if (a[k].t != Undef && a[k].t != Null) r += a[k].jsString();
        }
        return r;
    }
    default: return "[object Object]";
    }
}

}  // namespace wocr
