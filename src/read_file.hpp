// SPDX-License-Identifier: LGPL-2.1-only WITH AdditionRef-Terni-linking-exception
// Copyright (C) 2026 Rafał Zając
#pragma once
// Reading a whole file. Copying a stream buffer into a string stream hides a read that fails
// or runs out of memory half way, and a game loaded from part of a file is another game.

#include <filesystem>
#include <fstream>
#include <string>

namespace terni::detail {

// False if the file cannot be opened or read to its end. Throws std::bad_alloc.
inline bool read_file(const std::filesystem::path& path, std::string& out) {
    out.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char part[16384];
    do {
        f.read(part, sizeof part);
        out.append(part, static_cast<size_t>(f.gcount()));
    } while (f);
    return f.eof() && !f.bad();
}

}  // namespace terni::detail
