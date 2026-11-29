//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// libFuzzer's entry: each input through the target registered in this
// binary (one a binary), by Dannan's harness. The seeds live in the targets,
// not in files, so before fuzzing starts they are written into the first
// corpus directory named on the command line, when it is empty: libFuzzer
// then starts from them.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#include "dannan/fuzz/fuzz.h"

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
  for (int index = 1; index < *argc; ++index) {
    const std::string argument = (*argv)[index];
    if (argument.empty() || argument[0] == '-') continue;
    const std::filesystem::path directory(argument);
    std::error_code error;
    if (!std::filesystem::is_directory(directory, error) || !std::filesystem::is_empty(directory, error)) break;
    size_t count = 0;
    for (const auto& target : dannan::fuzz::targets()) {
      for (const auto& seed : target.seeds()) {
        std::ofstream out(directory / ("seed-" + std::to_string(count++)), std::ios::binary);
        out.write(reinterpret_cast<const char*>(seed.data()), static_cast<std::streamsize>(seed.size()));
      }
    }
    break;
  }
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  dannan::fuzz::run_all(dannan::fuzz::targets(), {data, size});
  return 0;
}
