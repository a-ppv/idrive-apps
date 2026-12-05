// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* SHA-256 (FIPS 180-4), as lowercase hex. */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace wocr {

class Sha256 {
public:
    Sha256();
    void update(const void *data, size_t len);
    std::string hex();

private:
    void block(const uint8_t *p);
    uint32_t h_[8];
    uint8_t buf_[64];
    size_t used_ = 0;
    uint64_t bits_ = 0;
};

std::string sha256Hex(const std::string &data);

}  // namespace wocr
