//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What a push keeps for each object of its pack, in memory that does not grow
// with the pack: tables of fixed-width records on the node's spool
// (repo/spool.h), and the room a request may take there.
//
// A table is filled, sealed, then read. Its records are compared as bytes,
// whole, so a record begins with the key it is looked up by, big-endian. A
// table is held in one bounded buffer, and a table that fits it makes no
// file. Past it, the buffer is written out each time it fills; a sorted
// table's are sorted runs, merged when it is sealed. What is left in memory
// then is a fence: a bounded number of its records, evenly spaced, that
// bring a lookup to one short read. Files are read and written by call and
// never mapped: a disk that fails, or a file cut short, fails the one push
// with the path and the reason, not the process.
//
// The room keeps a reserve free on the spool's filesystem. It is asked for
// before each write, and asks the filesystem in turn only once in a while, so
// requests side by side may between them pass the reserve by that much each.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "ilmarinen/repo/spool.h"

namespace ilmarinen::repo {

// A write that would leave the spool's filesystem less than its reserve. Its
// message is for the client, and names no path.
class SpoolFull : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// One request's room on the spool. One caller at a time; it may wait on the
// disk and runs on the blocking executor.
class SpoolRoom {
 public:
  // `files` outlives it. The filesystem is asked again after at most
  // `ask_every` bytes.
  SpoolRoom(Spool& files, std::filesystem::path directory, uint64_t reserve, uint64_t ask_every = uint64_t{16} << 20);
  // Room for `bytes` about to be written, everything taken before it written
  // already. Throws SpoolFull when they would leave less than the reserve;
  // std::runtime_error, naming the directory, when the room cannot be read.
  void take(uint64_t bytes);

 private:
  Spool& _files;
  const std::filesystem::path _directory;
  const uint64_t _reserve;
  const uint64_t _ask_every;
  uint64_t _granted = 0;
};

struct SpoolTableOptions {
  // The records held before they are written out.
  size_t buffer_bytes = size_t{4} << 20;
  // One read of the file, by a merge or a reader.
  size_t window_bytes = size_t{64} << 10;
  // The most records the fence holds.
  size_t fence_records = size_t{1} << 15;
};

// One writer; once sealed, any number of readers, each on one thread. Every
// operation may wait on the disk and runs on the blocking executor. What a
// read, a write or the room throws is passed on; a table that threw is only
// to be destroyed.
class SpoolTable {
 public:
  enum class Order { appended, sorted };

  // Its files are `path` with a number after it, made as they are needed.
  // `files` and `room` outlive it.
  SpoolTable(Spool& files, SpoolRoom& room, std::filesystem::path path, size_t width, Order order, SpoolTableOptions options = {});
  // Removes its files.
  ~SpoolTable();
  SpoolTable(const SpoolTable&) = delete;
  SpoolTable& operator=(const SpoolTable&) = delete;

  // Adds one record of the table's width. Before seal() only.
  void append(std::span<const uint8_t> record);
  // No more records: a sorted table is put in order.
  void seal();

  uint64_t size() const { return _size; }
  size_t width() const { return _width; }
  // The bytes of memory it holds for its records.
  size_t held() const { return _buffer.capacity() + _fence.capacity(); }

  // Reads a sealed table, which outlives it. It holds one window of the file.
  class Reader {
   public:
    // `window_bytes`: how much one read takes; 0 for the table's own.
    explicit Reader(const SpoolTable& table, size_t window_bytes = 0);
    // Record `index`, good until the next call. Throws std::out_of_range past
    // the last.
    std::span<const uint8_t> at(uint64_t index);
    // Sorted tables: the first record whose leading bytes are not below
    // `key`, or size() when none is.
    uint64_t lower_bound(std::span<const uint8_t> key);

   private:
    const SpoolTable& _table;
    const uint64_t _per_window;
    std::vector<uint8_t> _window;
    uint64_t _first = 0;
    uint64_t _count = 0;
  };

 private:
  std::filesystem::path file(uint64_t number) const;
  void sort_buffer();
  void spill();
  // The sorted runs of `run` records merged, `ways` at a time, into the next
  // file; the last pass, which leaves one run, fills the fence.
  void merge(uint64_t run, uint64_t ways, bool last);
  void fence(uint64_t index, std::span<const uint8_t> record);

  Spool& _files;
  SpoolRoom& _room;
  const std::filesystem::path _path;
  const size_t _width;
  const Order _order;
  const SpoolTableOptions _options;
  // The most bytes the buffer takes: whole records, one at the least.
  const size_t _most;

  bool _sealed = false;
  uint64_t _size = 0;
  std::vector<uint8_t> _buffer;
  // The files made and not yet removed are numbered from _oldest to before
  // _next.
  uint64_t _oldest = 0;
  uint64_t _next = 0;
  std::unique_ptr<SpoolFile> _out;
  std::unique_ptr<SpoolInput> _in;  // none while the buffer is the table
  std::vector<uint8_t> _fence;      // records 0, _stride, 2 * _stride ...
  uint64_t _stride = 1;
};

}  // namespace ilmarinen::repo
