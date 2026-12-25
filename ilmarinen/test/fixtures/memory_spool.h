//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The spool's fake (repo/spool.h): files kept in memory, so a test touches no
// disk, sees what a component left behind, and makes the disk run short or
// fail where it chooses: the free bytes or the whole capacity are set, and a make, a write or a
// read of a chosen file from a chosen offset can be made to throw, naming the
// path as the real adapter does; and a test is told when a file is closed or
// removed, to act at that step of the component that holds it.

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "ilmarinen/repo/spool.h"

namespace ilmarinen::repo::testing {

class MemorySpool final : public Spool {
 public:
  std::unique_ptr<SpoolFile> create(const std::filesystem::path& path) override {
    dannan::contract::Lock lock(_mutex);
    if (_fail_create) throw std::runtime_error("the spool " + path.string() + " could not be made");
    _files[path].clear();
    return std::make_unique<File>(*this, path);
  }

  std::unique_ptr<SpoolInput> open(const std::filesystem::path& path) override {
    dannan::contract::Lock lock(_mutex);
    if (_files.count(path) == 0) throw std::runtime_error("the spool " + path.string() + " could not be opened");
    return std::make_unique<Input>(*this, path);
  }

  void remove(const std::filesystem::path& path) noexcept override {
    Told told;
    {
      dannan::contract::Lock lock(_mutex);
      if (_refuse_removes) return;
      if (_files.erase(path)) told = _on_remove;
    }
    if (told) told(path);
  }

  std::vector<std::string> names(const std::filesystem::path& directory) override {
    dannan::contract::Lock lock(_mutex);
    if (_fail_names) throw std::runtime_error("the spool directory " + directory.string() + " could not be read");
    std::vector<std::string> out;
    for (const auto& [path, bytes] : _files)
      if (path.parent_path() == directory) out.push_back(path.filename().string());
    return out;
  }

  uint64_t space(const std::filesystem::path&) override {
    dannan::contract::Lock lock(_mutex);
    if (!_capacity) return _free;
    uint64_t held = 0;
    for (const auto& [path, bytes] : _files) held += bytes.size();
    return held < *_capacity ? *_capacity - held : 0;
  }

  // ---- The test's side -------------------------------------------------------

  // Every file held, by path.
  std::vector<std::filesystem::path> files() const {
    dannan::contract::Lock lock(_mutex);
    std::vector<std::filesystem::path> out;
    for (const auto& [path, bytes] : _files) out.push_back(path);
    return out;
  }
  // `path`'s bytes, written as a component would.
  void put(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    dannan::contract::Lock lock(_mutex);
    _files[path] = bytes;
  }
  void set_free(uint64_t bytes) {
    dannan::contract::Lock lock(_mutex);
    _free = bytes;
  }
  // The disk holds `bytes` in all: what is free is what its files leave,
  // whatever set_free said.
  void set_capacity(uint64_t bytes) {
    dannan::contract::Lock lock(_mutex);
    _capacity = bytes;
  }
  void fail_create() {
    dannan::contract::Lock lock(_mutex);
    _fail_create = true;
  }
  // Every listing throws, naming the directory.
  void fail_names() {
    dannan::contract::Lock lock(_mutex);
    _fail_names = true;
  }
  // Every remove leaves the file as it is, as a disk that refuses it does.
  void refuse_removes() {
    dannan::contract::Lock lock(_mutex);
    _refuse_removes = true;
  }
  // Every write throws once a file holds `bytes`.
  void fail_writes_past(uint64_t bytes) {
    dannan::contract::Lock lock(_mutex);
    _fail_writes_past = bytes;
  }
  // A read of a file whose name ends in `suffix` throws when it reaches past
  // `offset`; the reads before it are answered.
  void fail_reads(std::string suffix, uint64_t offset) {
    dannan::contract::Lock lock(_mutex);
    _fail_reads = Failing{std::move(suffix), offset};
  }
  // Called, outside the spool's lock, with each file's path as it is closed
  // or as a file held is removed.
  using Told = std::function<void(const std::filesystem::path&)>;
  void on_close(Told told) {
    dannan::contract::Lock lock(_mutex);
    _on_close = std::move(told);
  }
  void on_remove(Told told) {
    dannan::contract::Lock lock(_mutex);
    _on_remove = std::move(told);
  }
  // The reads that were made to throw.
  size_t failed_reads() const {
    dannan::contract::Lock lock(_mutex);
    return _failed_reads;
  }

 private:
  struct Failing {
    std::string suffix;
    uint64_t offset = 0;
  };

  class File final : public SpoolFile {
   public:
    File(MemorySpool& spool, std::filesystem::path path) : _spool(spool), _path(std::move(path)) {}
    void write(std::span<const uint8_t> bytes) override {
      dannan::contract::Lock lock(_spool._mutex);
      auto& held = _spool._files[_path];
      if (_spool._fail_writes_past && held.size() + bytes.size() > *_spool._fail_writes_past)
        throw std::runtime_error("the spool " + _path.string() + " could not be written");
      held.insert(held.end(), bytes.begin(), bytes.end());
    }
    void close() override {
      Told told;
      {
        dannan::contract::Lock lock(_spool._mutex);
        told = _spool._on_close;
      }
      if (told) told(_path);
    }

   private:
    MemorySpool& _spool;
    const std::filesystem::path _path;
  };

  class Input final : public SpoolInput {
   public:
    Input(MemorySpool& spool, std::filesystem::path path) : _spool(spool), _path(std::move(path)) {}
    std::vector<uint8_t> read(uint64_t offset, size_t length) override {
      dannan::contract::Lock lock(_spool._mutex);
      if (_spool._fail_reads && _path.filename().string().ends_with(_spool._fail_reads->suffix) && offset + length > _spool._fail_reads->offset) {
        ++_spool._failed_reads;
        throw std::runtime_error("the spool " + _path.string() + " could not be read");
      }
      const auto found = _spool._files.find(_path);
      if (found == _spool._files.end() || offset > found->second.size() || length > found->second.size() - offset)
        throw std::runtime_error("the spool " + _path.string() + " is shorter than asked");
      const auto from = found->second.begin() + static_cast<std::ptrdiff_t>(offset);
      return {from, from + static_cast<std::ptrdiff_t>(length)};
    }

   private:
    MemorySpool& _spool;
    const std::filesystem::path _path;
  };

  mutable dannan::contract::Mutex _mutex;
  std::map<std::filesystem::path, std::vector<uint8_t>> _files DANNAN_GUARDED_BY(_mutex);
  uint64_t _free DANNAN_GUARDED_BY(_mutex) = uint64_t{1} << 40;
  std::optional<uint64_t> _capacity DANNAN_GUARDED_BY(_mutex);
  bool _fail_create DANNAN_GUARDED_BY(_mutex) = false;
  bool _fail_names DANNAN_GUARDED_BY(_mutex) = false;
  bool _refuse_removes DANNAN_GUARDED_BY(_mutex) = false;
  std::optional<uint64_t> _fail_writes_past DANNAN_GUARDED_BY(_mutex);
  std::optional<Failing> _fail_reads DANNAN_GUARDED_BY(_mutex);
  size_t _failed_reads DANNAN_GUARDED_BY(_mutex) = 0;
  Told _on_close DANNAN_GUARDED_BY(_mutex);
  Told _on_remove DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::repo::testing
