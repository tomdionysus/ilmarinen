//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A cache of shared values by key, bounded by their bytes (discipline 5): the
// least recently used goes first once the bytes pass the bound, but the one
// put last is always kept whole, however large, so a cache of pack indexes
// holds at least one whole index (design, section 4.1). A value taken out
// stays alive for its holder after it is dropped here.
//
// Not thread-safe: its owner locks around it.

#include <cstddef>
#include <list>
#include <map>
#include <memory>
#include <tuple>

namespace ilmarinen::repo {

template <class Key, class Value>
class ByteCache {
 public:
  explicit ByteCache(size_t bound) : _bound(bound) {}

  // The value under `key`, now the most recent; none when not held.
  std::shared_ptr<const Value> find(const Key& key) {
    const auto at = _at.find(key);
    if (at == _at.end()) return nullptr;
    _order.splice(_order.begin(), _order, at->second);
    return std::get<1>(*at->second);
  }

  // Holds `value` under `key` as `size` bytes, the most recent, replacing what
  // the key held; then drops the least recent until within the bound or only
  // this one is left.
  void put(const Key& key, std::shared_ptr<const Value> value, size_t size) {
    if (const auto at = _at.find(key); at != _at.end()) {
      _bytes -= std::get<2>(*at->second);
      _order.erase(at->second);
      _at.erase(at);
    }
    _order.emplace_front(key, std::move(value), size);
    _at[key] = _order.begin();
    _bytes += size;
    while (_bytes > _bound && _order.size() > 1) {
      const auto& last = _order.back();
      _bytes -= std::get<2>(last);
      _at.erase(std::get<0>(last));
      _order.pop_back();
    }
  }

  // Drops `key` while it holds the value at `expected`, and gives that value
  // back (its holder lets it go, outside any lock it must not be freed under);
  // none when the key holds another value or nothing.
  std::shared_ptr<const Value> erase(const Key& key, const Value* expected) {
    const auto at = _at.find(key);
    if (at == _at.end() || std::get<1>(*at->second).get() != expected) return nullptr;
    auto out = std::move(std::get<1>(*at->second));
    _bytes -= std::get<2>(*at->second);
    _order.erase(at->second);
    _at.erase(at);
    return out;
  }

  size_t bytes() const noexcept { return _bytes; }
  size_t size() const noexcept { return _order.size(); }

 private:
  using Item = std::tuple<Key, std::shared_ptr<const Value>, size_t>;
  size_t _bound;
  size_t _bytes = 0;
  // Most recent first.
  std::list<Item> _order;
  std::map<Key, typename std::list<Item>::iterator> _at;
};

}  // namespace ilmarinen::repo
