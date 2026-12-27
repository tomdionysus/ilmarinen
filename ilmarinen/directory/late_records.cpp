//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/late_records.h"

#include <stdexcept>
#include <utility>

#include "ilmarinen/directory/records.h"

namespace ilmarinen::directory {
namespace {

// The records a page lists, and the uncertain ones named.
constexpr size_t page_records = 256;
constexpr size_t named_max = 16;

class TakeOver : public std::enable_shared_from_this<TakeOver> {
 public:
  TakeOver(std::shared_ptr<LateBatch> batch, OweName owe, std::chrono::milliseconds each, boost::asio::any_io_executor executor,
           std::function<void(TakenOver)> done)
      : _batch(std::move(batch)), _owe(std::move(owe)), _each(each), _executor(std::move(executor)), _done(std::move(done)) {}

  void list(std::string after) {
    _batch->list(after, page_records, _each, _executor, [self = shared_from_this(), after](LatePage page) {
      if (!page.finished) return self->end("the records brought could not be listed: " + page.why);
      if (!page.next.empty() && page.next == after) return self->end("the records brought could not be listed past " + after);
      self->_page = std::move(page);
      self->_at = 0;
      self->next();
    });
  }

 private:
  void next() {
    // Records that ask for no call are passed here, not by recursion.
    while (_at < _page.records.size()) {
      const auto& record = _page.records[_at++];
      switch (record.standing) {
        case LateRecord::Standing::unseen:
          return keep(record);
        case LateRecord::Standing::held:
          if (owes_name(record)) return owe(record.key);
          break;
        case LateRecord::Standing::removed:
          ++_out.stay_removed;
          break;
        case LateRecord::Standing::uncertain:
          ++_out.uncertain;
          if (_out.named.size() < named_max) _out.named.push_back(record.key);
          break;
      }
    }
    if (!_page.next.empty()) return list(_page.next);
    if (_out.uncertain != 0) {
      _out.outcome = TakenOver::Outcome::left;
      return _done(std::move(_out));
    }
    _batch->take(_each, _executor, [self = shared_from_this()](std::string why) {
      if (!why.empty()) return self->end("the records brought could not be answered for: " + why);
      self->_out.outcome = TakenOver::Outcome::taken;
      self->_done(std::move(self->_out));
    });
  }

  static bool owes_name(const LateRecord& record) {
    return !record.removal && (record.key.starts_with(user_prefix()) || record.key.starts_with(repo_prefix()));
  }

  void keep(const LateRecord& record) {
    const bool owes = owes_name(record);
    _batch->keep(record.key, _each, _executor, [self = shared_from_this(), key = record.key, owes](std::string why) {
      if (!why.empty()) return self->end(key + " could not be kept: " + why);
      ++self->_out.kept;
      if (owes) return self->owe(key);
      self->next();
    });
  }

  void owe(const std::string& key) {
    _owe(key, _each, _executor, [self = shared_from_this(), key](std::string why) {
      if (!why.empty()) return self->end("the name of " + key + " could not be owed: " + why);
      self->next();
    });
  }

  void end(std::string why) {
    _out.outcome = TakenOver::Outcome::unfinished;
    _out.why = std::move(why);
    _done(std::move(_out));
  }

  const std::shared_ptr<LateBatch> _batch;
  const OweName _owe;
  const std::chrono::milliseconds _each;
  const boost::asio::any_io_executor _executor;
  const std::function<void(TakenOver)> _done;
  // One call is in flight at a time, and only its answer touches these.
  LatePage _page;
  size_t _at = 0;
  TakenOver _out;
};

}  // namespace

void take_over(std::shared_ptr<LateBatch> batch, OweName owe, std::chrono::milliseconds each, boost::asio::any_io_executor executor,
               std::function<void(TakenOver)> done) {
  if (!batch) throw std::invalid_argument("late records: no batch");
  std::make_shared<TakeOver>(std::move(batch), std::move(owe), each, std::move(executor), std::move(done))->list({});
}

}  // namespace ilmarinen::directory
