//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A batch of brought records in memory, for one thread: what is kept is then
// held, as the store answers, and the test may make any call fail once.

#include <algorithm>
#include <boost/asio/post.hpp>
#include <chrono>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/directory/late_records.h"

namespace ilmarinen::test {

class ScriptedLateBatch final : public directory::LateBatch {
 public:
  void list(std::string after, size_t limit, std::chrono::milliseconds, boost::asio::any_io_executor executor,
            std::function<void(directory::LatePage)> done) override {
    directory::LatePage out;
    out.why = std::exchange(fail_list, {});
    out.finished = out.why.empty();
    if (out.finished) {
      for (const auto& record : records) {
        if (record.key <= after) continue;
        if (out.records.size() == std::min(limit, page_max)) {
          out.next = out.records.back().key;
          break;
        }
        out.records.push_back(record);
      }
    }
    boost::asio::post(executor, [out = std::move(out), done = std::move(done)] { done(out); });
  }
  void keep(std::string key, std::chrono::milliseconds, boost::asio::any_io_executor executor, Done done) override {
    auto why = std::exchange(fail_keep, {});
    if (why.empty()) {
      kept.push_back(key);
      for (auto& record : records)
        if (record.key == key) record.standing = directory::LateRecord::Standing::held;
    }
    boost::asio::post(executor, [why = std::move(why), done = std::move(done)] { done(why); });
  }
  void take(std::chrono::milliseconds, boost::asio::any_io_executor executor, Done done) override {
    auto why = std::exchange(fail_take, {});
    if (why.empty()) ++taken;
    boost::asio::post(executor, [why = std::move(why), done = std::move(done)] { done(why); });
  }

  // In key order.
  std::vector<directory::LateRecord> records;
  size_t page_max = 256;
  std::vector<std::string> kept;
  size_t taken = 0;
  // Why the next such call fails; empty: it does not.
  std::string fail_list, fail_keep, fail_take;
};

}  // namespace ilmarinen::test
