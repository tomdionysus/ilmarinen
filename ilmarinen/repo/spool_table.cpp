//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/spool_table.h"

#include <algorithm>
#include <cstring>
#include <numeric>
#include <string>
#include <utility>

namespace ilmarinen::repo {
namespace {

// A sorted run being merged: its records still to come, a window at a time.
struct Run {
  uint64_t next = 0;  // the first record not read yet
  uint64_t end = 0;
  std::vector<uint8_t> window;
  size_t at = 0;
};

}  // namespace

SpoolRoom::SpoolRoom(Spool& files, std::filesystem::path directory, uint64_t reserve, uint64_t ask_every)
    : _files(files), _directory(std::move(directory)), _reserve(reserve), _ask_every(ask_every) {}

void SpoolRoom::take(uint64_t bytes) {
  if (bytes > _granted) {
    // What was granted and not taken is still free, so it is counted afresh.
    const auto free = _files.space(_directory);
    const auto room = free > _reserve ? free - _reserve : 0;
    if (bytes > room) throw SpoolFull("the node has no room to take this: its spool keeps " + std::to_string(_reserve) + " bytes free");
    _granted = std::min(room, std::max(bytes, _ask_every));
  }
  _granted -= bytes;
}

SpoolTable::SpoolTable(Spool& files, SpoolRoom& room, std::filesystem::path path, size_t width, Order order, SpoolTableOptions options)
    : _files(files),
      _room(room),
      _path(std::move(path)),
      _width(width),
      _order(order),
      _options(options),
      _most(width == 0 ? 0 : std::max<size_t>(1, options.buffer_bytes / width) * width) {
  if (width == 0) throw std::invalid_argument("spool table: records of no width");
  if (options.fence_records < 2) throw std::invalid_argument("spool table: a fence of fewer than two records");
}

SpoolTable::~SpoolTable() {
  _out.reset();
  _in.reset();
  for (auto number = _oldest; number < _next; ++number) _files.remove(file(number));
}

std::filesystem::path SpoolTable::file(uint64_t number) const {
  auto out = _path;
  out += "." + std::to_string(number);
  return out;
}

void SpoolTable::append(std::span<const uint8_t> record) {
  if (_sealed) throw std::logic_error("spool table: a record after the seal");
  if (record.size() != _width) throw std::invalid_argument("spool table: a record not of the table's width");
  if (_buffer.size() == _most) spill();
  if (_buffer.size() + _width > _buffer.capacity()) _buffer.reserve(std::min(_most, std::max(_width, 2 * _buffer.capacity())));
  _buffer.insert(_buffer.end(), record.begin(), record.end());
  ++_size;
}

void SpoolTable::sort_buffer() {
  std::vector<uint32_t> order(_buffer.size() / _width);
  std::iota(order.begin(), order.end(), uint32_t{0});
  const auto* records = _buffer.data();
  std::sort(order.begin(), order.end(),
            [&](uint32_t a, uint32_t b) { return std::memcmp(records + size_t{a} * _width, records + size_t{b} * _width, _width) < 0; });
  std::vector<uint8_t> sorted;
  sorted.reserve(_buffer.capacity());
  for (const auto index : order) {
    const auto* record = records + size_t{index} * _width;
    sorted.insert(sorted.end(), record, record + _width);
  }
  _buffer = std::move(sorted);
}

void SpoolTable::spill() {
  if (_order == Order::sorted) sort_buffer();
  if (!_out) {
    // Counted before it is made, so one half made is removed too.
    ++_next;
    _out = _files.create(file(_next - 1));
  }
  _room.take(_buffer.size());
  _out->write(_buffer);
  _buffer.clear();
}

void SpoolTable::seal() {
  if (_sealed) throw std::logic_error("spool table: sealed twice");
  _sealed = true;
  if (!_out) {
    if (_order == Order::sorted) sort_buffer();
    return;
  }
  spill();
  _out->close();
  _out.reset();
  std::vector<uint8_t>().swap(_buffer);
  if (_order == Order::sorted) {
    const uint64_t ways = std::max<uint64_t>(2, _options.buffer_bytes / std::max<size_t>(1, _options.window_bytes));
    for (uint64_t run = _most / _width; run < _size;) {
      // A run times the ways may pass what 64 bits hold; past the size, one
      // pass is the last whatever it is.
      const bool last = run >= (_size + ways - 1) / ways;
      merge(run, ways, last);
      run = last ? _size : run * ways;
    }
  }
  _in = _files.open(file(_oldest));
}

void SpoolTable::merge(uint64_t run, uint64_t ways, bool last) {
  const auto from = _files.open(file(_oldest));
  ++_next;
  const auto to = _files.create(file(_next - 1));
  const uint64_t per_window = std::max<uint64_t>(1, _options.window_bytes / _width);
  std::vector<uint8_t> out;
  out.reserve(per_window * _width);
  const auto flush = [&] {
    if (out.empty()) return;
    _room.take(out.size());
    to->write(out);
    out.clear();
  };
  // The run's window made to hold its next record; false at its end.
  const auto filled = [&](Run& each) {
    if (each.at < each.window.size()) return true;
    if (each.next == each.end) return false;
    const auto count = std::min(per_window, each.end - each.next);
    each.window = from->read(each.next * _width, static_cast<size_t>(count * _width));
    each.next += count;
    each.at = 0;
    return true;
  };
  uint64_t written = 0;
  for (uint64_t start = 0; start < _size;) {
    std::vector<Run> runs;
    for (uint64_t i = 0; i < ways && start < _size; ++i) {
      const auto end = start + std::min(run, _size - start);
      runs.push_back({start, end, {}, 0});
      start = end;
    }
    std::vector<size_t> heap;
    const auto later = [&](size_t a, size_t b) { return std::memcmp(runs[a].window.data() + runs[a].at, runs[b].window.data() + runs[b].at, _width) > 0; };
    for (size_t i = 0; i < runs.size(); ++i)
      if (filled(runs[i])) heap.push_back(i);
    std::make_heap(heap.begin(), heap.end(), later);
    while (!heap.empty()) {
      std::pop_heap(heap.begin(), heap.end(), later);
      auto& least = runs[heap.back()];
      const std::span<const uint8_t> record(least.window.data() + least.at, _width);
      if (last) fence(written, record);
      ++written;
      out.insert(out.end(), record.begin(), record.end());
      if (out.size() == per_window * _width) flush();
      least.at += _width;
      if (filled(least))
        std::push_heap(heap.begin(), heap.end(), later);
      else
        heap.pop_back();
    }
  }
  flush();
  to->close();
  _files.remove(file(_oldest));
  ++_oldest;
}

void SpoolTable::fence(uint64_t index, std::span<const uint8_t> record) {
  if (index % _stride != 0) return;
  if (_fence.empty()) _fence.reserve(_options.fence_records * _width);
  if (_fence.size() == _options.fence_records * _width) {
    // Full: every other one is kept, and the space between them doubled.
    size_t kept = 0;
    for (size_t i = 0; i < _options.fence_records; i += 2, ++kept)
      if (kept != i) std::memcpy(_fence.data() + kept * _width, _fence.data() + i * _width, _width);
    _fence.resize(kept * _width);
    _stride *= 2;
    if (index % _stride != 0) return;
  }
  _fence.insert(_fence.end(), record.begin(), record.end());
}

SpoolTable::Reader::Reader(const SpoolTable& table, size_t window_bytes)
    : _table(table), _per_window(std::max<uint64_t>(1, (window_bytes == 0 ? table._options.window_bytes : window_bytes) / table._width)) {
  if (!table._sealed) throw std::logic_error("spool table: read before its seal");
}

std::span<const uint8_t> SpoolTable::Reader::at(uint64_t index) {
  if (index >= _table._size) throw std::out_of_range("spool table: a record past the last");
  const auto width = _table._width;
  if (!_table._in) return {_table._buffer.data() + static_cast<size_t>(index) * width, width};
  if (index < _first || index - _first >= _count) {
    const auto first = index - index % _per_window;
    const auto count = std::min(_per_window, _table._size - first);
    _count = 0;  // nothing is held should the read throw
    _window = _table._in->read(first * width, static_cast<size_t>(count * width));
    _first = first;
    _count = count;
  }
  return {_window.data() + static_cast<size_t>(index - _first) * width, width};
}

uint64_t SpoolTable::Reader::lower_bound(std::span<const uint8_t> key) {
  if (_table._order != Order::sorted) throw std::logic_error("spool table: a lookup in one not sorted");
  if (key.size() > _table._width) throw std::invalid_argument("spool table: a key wider than a record");
  const auto below = [&](const uint8_t* record) { return std::memcmp(record, key.data(), key.size()) < 0; };
  uint64_t low = 0;
  uint64_t high = _table._size;
  if (_table._in) {
    size_t fence_low = 0;
    size_t fence_high = _table._fence.size() / _table._width;
    while (fence_low < fence_high) {
      const auto middle = fence_low + (fence_high - fence_low) / 2;
      if (below(_table._fence.data() + middle * _table._width))
        fence_low = middle + 1;
      else
        fence_high = middle;
    }
    // The fence record before it is below the key, the one at it is not.
    if (fence_low == 0) return 0;
    low = (fence_low - 1) * _table._stride + 1;
    high = std::min(high, fence_low * _table._stride);
  }
  while (low < high) {
    const auto middle = low + (high - low) / 2;
    if (below(at(middle).data()))
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}

}  // namespace ilmarinen::repo
