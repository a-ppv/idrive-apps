// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* A JSON value as Node's JSON.parse gives it and JSON.stringify writes it:
 * objects keep their keys in insertion order (a key set again keeps its
 * place), a value that is absent (undefined) is left out of an object, and
 * strings are written with only the escapes JSON.stringify makes. The files
 * boot recovery shares with every release's JavaScript are read and written
 * through it, so each keeps the fields it does not know. */
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace wocr {

struct Json {
    enum Type { Undef, Null, Bool, Num, Str, Arr, Obj };
    Type t = Undef;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    Json() {}
    static Json null() { Json j; j.t = Null; return j; }
    static Json boolean(bool v) { Json j; j.t = Bool; j.b = v; return j; }
    static Json num(double v) { Json j; j.t = Num; j.n = v; return j; }
    static Json str(const std::string &v) { Json j; j.t = Str; j.s = v; return j; }
    static Json array() { Json j; j.t = Arr; return j; }
    static Json object() { Json j; j.t = Obj; return j; }

    /* JSON.parse: false on a syntax error. */
    static bool parse(const std::string &text, Json &out);
    /* JSON.stringify of the value (no spaces); an absent value gives "". */
    std::string dump() const;

    bool undef() const { return t == Undef; }
    bool isObj() const { return t == Obj; }
    bool isNum() const { return t == Num; }
    bool isStr() const { return t == Str; }
    /* typeof v === 'object' && v (arrays too) */
    bool objectLike() const { return t == Obj || t == Arr; }
    /* JavaScript truthiness */
    bool truthy() const;
    /* the key's value, absent when there is none (or this is no object) */
    const Json &operator[](const std::string &k) const;
    bool has(const std::string &k) const;
    /* obj[k] = v: in place, or appended */
    void set(const std::string &k, const Json &v);
    /* v === true */
    bool isTrue() const { return t == Bool && b; }
    /* a string equal to v (===) */
    bool strIs(const std::string &v) const { return t == Str && s == v; }
    /* the value as String(v) gives it, for the few places that concatenate one */
    std::string jsString() const;
};

/* JSON.stringify of a string */
std::string jsonQuote(const std::string &s);

}  // namespace wocr
