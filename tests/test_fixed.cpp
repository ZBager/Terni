// SPDX-License-Identifier: LGPL-2.1-only WITH AdditionRef-Terni-linking-exception
// Copyright (C) 2026 Rafał Zając
// CPU unit tests for the fixed-point and rng primitives.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <unordered_map>

#include "terni/fixed.hpp"
#include "terni/rng.hpp"

using namespace terni;

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

// Do whole patterns of rolls come back, shifted? pattern(i) gives a pattern's `size` rolls and
// other(i, k) those of pattern k. Unrelated rolls are equal now and then; three of a few
// samples equal at the same shift mean that the pattern repeats. Returns how many patterns do.
template <class Pattern, class Other>
static uint32_t shifted_repeats(uint32_t size, uint32_t others, uint32_t samples, Pattern pattern, Other other) {
    std::unordered_multimap<uint32_t, uint32_t> at;  // roll -> index
    at.reserve(size);
    for (uint32_t i = 0; i < size; ++i) at.emplace(pattern(i), i);
    uint32_t repeats = 0;
    for (uint32_t k = 0; k < others; ++k) {
        std::map<int64_t, int> shifts;
        bool repeated = false;
        for (uint32_t j = 0; j < samples; ++j) {
            const uint32_t i = rng::hash32(j + 1) % size;
            const auto [begin, end] = at.equal_range(other(i, k));
            for (auto it = begin; it != end; ++it) repeated |= ++shifts[int64_t(it->second) - i] >= 3;
        }
        repeats += repeated;
    }
    return repeats;
}

int main() {
    // mul == exact floor((x * r) / 2^16) for in-range values
    uint32_t s = 1;
    for (int k = 0; k < 1000000; ++k) {
        s = rng::hash32(s + k);
        const fx::fixed x = static_cast<fx::fixed>(s) >> 8;  // ~24-bit values
        const fx::fixed r = static_cast<fx::fixed>(rng::hash32(s)) >> 12;
        const int64_t exact = static_cast<int64_t>(x) * r;
        const int64_t floor_div = exact >= 0 ? exact / 65536 : -((-exact + 65535) / 65536);
        CHECK(fx::mul(x, r) == static_cast<fx::fixed>(floor_div));
        if (failures > 10) break;
    }
    // div: exactly floor(a * 2^16 / b) for every divisor size
    for (int k = 0; k < 1000000; ++k) {
        s = rng::hash32(s + k);
        const fx::fixed b = 1 + static_cast<fx::fixed>(s % 0x3FFFFFFF);
        const int64_t a64 = int64_t(rng::hash32(s) % static_cast<uint32_t>(b)) * 3;  // a/b < 3
        if (a64 > INT32_MAX) continue;
        const fx::fixed a = static_cast<fx::fixed>(a64);
        const int64_t exact = (static_cast<int64_t>(a) << 16) / b;
        const int64_t got = fx::div(a, b);
        CHECK(got == exact);
        if (failures > 10) break;
    }
    // rng: below() hits roughly the requested probability
    int hits = 0;
    for (uint32_t e = 0; e < 100000; ++e) hits += rng::below(rng::roll(e, 42, 1), fx::rate(1, 4));
    CHECK(hits > 24000 && hits < 26000);
    // rng: no pattern over a million rows returns at another row, in 4096 ticks and 4 salts
    CHECK(shifted_repeats(1u << 20, 4u * 4096u, 32, [](uint32_t row) { return rng::roll(row, 0, 1); },
                          [](uint32_t row, uint32_t k) { return rng::roll(row, 1 + k / 4, 1 + k % 4); }) == 0);
    // rng: no row repeats another row's rolls some ticks earlier or later (65,536 ticks, 262,144 rows)
    CHECK(shifted_repeats(1u << 16, 1u << 18, 12, [](uint32_t tick) { return rng::roll(0, tick, 1); },
                          [](uint32_t tick, uint32_t k) { return rng::roll(1 + k, tick, 1); }) == 0);
    // rng: the same over salts, for rules that take the salt from a row or a loop
    CHECK(shifted_repeats(1u << 16, 1u << 18, 12, [](uint32_t salt) { return rng::roll(0, 0, salt); },
                          [](uint32_t salt, uint32_t k) { return rng::roll((k + 1) >> 9, (k + 1) & 511u, salt); }) == 0);
    // money64 range example: quantities never overflow when used per the rules
    CHECK(fx::to_agg(fx::qty(8000000)) == 8000000);

    std::printf("test_fixed: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
