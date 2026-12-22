// SPDX-License-Identifier: LGPL-2.1-only WITH AdditionRef-Terni-linking-exception
// Copyright (C) 2026 Rafał Zając
// Deterministic randomness — GPU mirror of include/terni/rng.hpp.

uint hash32(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

uint rng_roll(uint entity, uint tick, uint salt) {
    uint tick_key = hash32(tick + 0x2545F491u);
    uint salt_key = hash32(salt ^ tick_key);
    return hash32(hash32(entity + tick_key) + salt_key);
}

// true with probability p (a rate 0..1)
bool rng_below(uint roll, int p) { return int(roll >> 16) < p; }
