//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The node's spool: the local directory where a push, an LFS upload or a
// repack holds the bytes it is receiving or rolling before they are cut into
// pieces and stored in Dagda. Spool files are the node's scratch, never the
// repository: the store is Dagda. The port is every touch of the disk:
// making and writing a file, reading one back, removing one, listing a
// directory, and how much room is left; the composition root gives the real adapter (FileSpool) and
// tests a fake over the build tree that can run short or fail.
//
// Spool names are drawn from Entropy, random bytes from the composition
// root's source and from a seeded one in tests. Dannan's pinned release has
// no entropy port; once the pin reaches one (dannan::crypto::Entropy), it
// takes Entropy's place.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ilmarinen::repo {

// Fills `out` with random bytes. Called from any thread.
using Entropy = std::function<void(std::span<uint8_t> out)>;

// A spool file open for writing. One writer at a time; it runs on the
// blocking executor and may wait on the disk.
class SpoolFile {
 public:
  virtual ~SpoolFile() = default;
  // Appends `bytes`. Throws std::runtime_error, naming the path, when they
  // could not be written.
  virtual void write(std::span<const uint8_t> bytes) = 0;
  // Flushes and closes. Throws std::runtime_error, naming the path, when the
  // bytes written could not all reach the file.
  virtual void close() = 0;
};

// A spool file open for reading. Thread-safe: reads of several ranges at
// once are each answered whole. Runs on the blocking executor and may wait on
// the disk. (received_pack.h's SpoolReader is a function over one of these.)
class SpoolInput {
 public:
  virtual ~SpoolInput() = default;
  // Exactly the `length` bytes from `offset`. Throws std::runtime_error,
  // naming the path, when the file is shorter or cannot be read.
  virtual std::vector<uint8_t> read(uint64_t offset, size_t length) = 0;
};

// Thread-safe: every operation may wait on the disk and runs on the blocking
// executor, never an io thread.
class Spool {
 public:
  virtual ~Spool() = default;
  // `path` made empty and open for writing. Throws std::runtime_error, naming
  // the path, when it cannot be.
  virtual std::unique_ptr<SpoolFile> create(const std::filesystem::path& path) = 0;
  // `path` open for reading. Throws std::runtime_error, naming the path,
  // when it cannot be opened.
  virtual std::unique_ptr<SpoolInput> open(const std::filesystem::path& path) = 0;
  // Removes `path` if it is there; one that is not, or cannot be removed, is
  // left as it is.
  virtual void remove(const std::filesystem::path& path) noexcept = 0;
  // The names of the regular files in `directory`: none when it does not
  // exist. Throws std::runtime_error, naming it, when it cannot be read.
  virtual std::vector<std::string> names(const std::filesystem::path& directory) = 0;
  // The bytes a writer may still put in `directory`. Throws
  // std::runtime_error, naming it, when that cannot be read.
  virtual uint64_t space(const std::filesystem::path& directory) = 0;
};

// What a sweep of leftover request spools did.
struct SpoolSwept {
  // False when the directory could not be listed; `why` names it.
  bool finished = false;
  std::string why;
  // The leftover files gone, and those still there after their removal.
  size_t removed = 0;
  size_t left = 0;
};

// Removes every push and LFS upload spool file (the names those requests
// draw: push-, lfs-) left in `directory` by a node that stopped, crashed or
// lost power while one was open, when no destructor ran to remove it. The
// composition root calls it once at start, before anything serves, so no
// request's file is open; a repack's files are maintenance's own sweep's, and
// nothing else in the directory is touched. Runs on the calling thread and
// may wait on the disk.
SpoolSwept sweep_request_spools(Spool& files, const std::filesystem::path& directory);

}  // namespace ilmarinen::repo
