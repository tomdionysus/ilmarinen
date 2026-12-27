//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/name_claims.h"

#include <stdexcept>
#include <utility>

namespace ilmarinen::directory {
namespace {

using Executor = boost::asio::any_io_executor;
using dagda::heads::RegisterVersion;
using std::chrono::milliseconds;

// Whether a copy of a record at `ours` has the write that made the version
// `asked`. False means that it has not, or that this cannot be said.
bool covers(const RegisterVersion& ours, const RegisterVersion& asked) { return ours >= asked; }

// None when the bytes are no claim.
std::optional<NameClaim> claim_in(const Bytes& value) {
  try {
    return decode_name_claim(value);
  } catch (const MalformedRecord&) {
    return std::nullopt;
  }
}

constexpr const char* unreadable = "what the name's key holds is not a claim";

// One claim made: each step begins on the answer to the one before it.
class Claiming : public std::enable_shared_from_this<Claiming> {
 public:
  Claiming(std::shared_ptr<DecidedKeys> keys, const dannan::contract::TimeSource& time, std::string key, NameClaim claim, milliseconds within,
           Executor executor, std::function<void(Claimed)> done)
      : _keys(std::move(keys)),
        _time(time),
        _key(std::move(key)),
        _claim(std::move(claim)),
        _until(time.now() + within),
        _executor(std::move(executor)),
        _done(std::move(done)) {}

  void over(std::optional<Bytes> expected, milliseconds within) {
    _keys->change(_key, expected, encode(_claim), within, _executor, [self = shared_from_this(), expected](DecidedChange got) {
      switch (got.outcome) {
        case DecidedChange::Outcome::applied:
          return self->_done({Claimed::Outcome::held, self->_claim.claimant, {}});
        case DecidedChange::Outcome::declined:
          if (self->answered(got.stands)) return;
          if (got.stands == expected) return self->unconfirmed("declined, though the key holds what was expected");
          return self->again(std::move(got.stands));
        case DecidedChange::Outcome::refused:
          return self->unconfirmed(std::move(got.why));
        case DecidedChange::Outcome::not_known:
          return self->read_back(std::move(got.why));
      }
    });
  }

 private:
  milliseconds left() const { return std::chrono::duration_cast<milliseconds>(_until - _time.now()); }
  void unconfirmed(std::string why) { _done({Claimed::Outcome::unconfirmed, {}, std::move(why)}); }

  // Answers where what stands settles the claim: not where nothing does, nor
  // where an older claim of the same thing does.
  bool answered(const std::optional<Bytes>& stands) {
    if (!stands) return false;
    const auto held = claim_in(*stands);
    if (!held) {
      unconfirmed(unreadable);
    } else if (held->claimant != _claim.claimant) {
      _done({Claimed::Outcome::taken, held->claimant, "another holds the name"});
    } else if (covers(held->asked, _claim.asked)) {
      _done({Claimed::Outcome::held, _claim.claimant, {}});
    } else {
      return false;
    }
    return true;
  }
  void again(std::optional<Bytes> stands) {
    const auto still = left();
    if (still.count() <= 0) return unconfirmed("the claim was not decided in the time allowed");
    over(std::move(stands), still);
  }
  void read_back(std::string why) {
    const auto still = left();
    if (still.count() <= 0) return unconfirmed(std::move(why));
    _keys->read(_key, still, _executor, [self = shared_from_this(), why = std::move(why)](DecidedRead read) {
      if (!read.finished) return self->unconfirmed(why + "; and could not be read back: " + read.why);
      if (!self->answered(read.value)) self->unconfirmed("the claim was not decided");
    });
  }

  const std::shared_ptr<DecidedKeys> _keys;
  const dannan::contract::TimeSource& _time;
  const std::string _key;
  const NameClaim _claim;
  const dannan::contract::TimePoint _until;
  const Executor _executor;
  const std::function<void(Claimed)> _done;
};

// One claim given up, by a change on condition of the very claim judged.
class Releasing : public std::enable_shared_from_this<Releasing> {
 public:
  Releasing(std::shared_ptr<DecidedKeys> keys, const dannan::contract::TimeSource& time, std::string key, Bytes claimant, std::optional<RegisterVersion> copy,
            milliseconds within, Executor executor, std::function<void(Released)> done)
      : _keys(std::move(keys)),
        _time(time),
        _key(std::move(key)),
        _claimant(std::move(claimant)),
        _copy(std::move(copy)),
        _until(time.now() + within),
        _executor(std::move(executor)),
        _done(std::move(done)) {}

  // This node's own copy may be behind, which the change's condition finds out;
  // where it shows a claim to give up, no other node need be asked first.
  void begin(milliseconds within) {
    _keys->held(_key, within, _executor, [self = shared_from_this()](DecidedRead own) {
      if (own.finished && own.value) {
        const auto held = claim_in(*own.value);
        if (held && self->may_go(*held)) return self->drop(std::move(*own.value));
      }
      self->in_time([self](milliseconds left) {
        self->_keys->read(self->_key, left, self->_executor, [self](DecidedRead read) {
          if (!read.finished) return self->unconfirmed(std::move(read.why));
          self->judge(std::move(read.value), std::nullopt);
        });
      });
    });
  }

 private:
  void in_time(const std::function<void(milliseconds)>& step) {
    const auto left = std::chrono::duration_cast<milliseconds>(_until - _time.now());
    if (left.count() <= 0) return unconfirmed("the name was not let go in the time allowed");
    step(left);
  }
  void unconfirmed(std::string why) { _done({Released::Outcome::unconfirmed, std::move(why)}); }
  bool may_go(const NameClaim& held) const { return held.claimant == _claimant && (!_copy || covers(*_copy, held.asked)); }

  // `tried` is what a change declined had expected.
  void judge(std::optional<Bytes> stands, const std::optional<Bytes>& tried) {
    if (!stands) return _done({Released::Outcome::released, {}});
    const auto held = claim_in(*stands);
    if (!held) return unconfirmed(unreadable);
    if (held->claimant != _claimant) return _done({Released::Outcome::released, {}});
    if (!may_go(*held)) return _done({Released::Outcome::kept, "the record here is not known to be as late as the claim"});
    if (stands == tried) return unconfirmed("declined, though the key holds what was expected");
    drop(std::move(*stands));
  }
  void drop(Bytes held) {
    in_time([self = shared_from_this(), held = std::move(held)](milliseconds left) {
      self->_keys->change(self->_key, held, std::nullopt, left, self->_executor, [self, held](DecidedChange got) {
        switch (got.outcome) {
          case DecidedChange::Outcome::applied:
            return self->_done({Released::Outcome::released, {}});
          case DecidedChange::Outcome::declined:
            return self->judge(std::move(got.stands), held);
          case DecidedChange::Outcome::refused:
            return self->unconfirmed(std::move(got.why));
          case DecidedChange::Outcome::not_known:
            return self->read_back(std::move(got.why));
        }
      });
    });
  }
  void read_back(std::string why) {
    const auto left = std::chrono::duration_cast<milliseconds>(_until - _time.now());
    if (left.count() <= 0) return unconfirmed(std::move(why));
    _keys->read(_key, left, _executor, [self = shared_from_this(), why = std::move(why)](DecidedRead read) {
      if (!read.finished) return self->unconfirmed(why + "; and could not be read back: " + read.why);
      if (!read.value) return self->_done({Released::Outcome::released, {}});
      const auto held = claim_in(*read.value);
      if (!held) return self->unconfirmed(unreadable);
      if (held->claimant == self->_claimant) return self->unconfirmed("the release was not decided");
      self->_done({Released::Outcome::released, {}});
    });
  }

  const std::shared_ptr<DecidedKeys> _keys;
  const dannan::contract::TimeSource& _time;
  const std::string _key;
  const Bytes _claimant;
  const std::optional<RegisterVersion> _copy;
  const dannan::contract::TimePoint _until;
  const Executor _executor;
  const std::function<void(Released)> _done;
};

}  // namespace

NameClaims::NameClaims(std::shared_ptr<DecidedKeys> keys, const dannan::contract::TimeSource& time) : _keys(std::move(keys)), _time(time) {
  if (!_keys) throw std::invalid_argument("name claims: nothing to decide them");
}

void NameClaims::claim(const std::string& key, const NameClaim& claim, milliseconds within, Executor executor, std::function<void(Claimed)> done) const {
  if (claim.claimant.empty()) throw std::invalid_argument("claim: no claimant");
  std::make_shared<Claiming>(_keys, _time, key, claim, within, std::move(executor), std::move(done))->over(std::nullopt, within);
}

void NameClaims::release(const std::string& key, const Bytes& claimant, const std::optional<RegisterVersion>& copy, milliseconds within, Executor executor,
                         std::function<void(Released)> done) const {
  if (claimant.empty()) throw std::invalid_argument("release: no claimant");
  std::make_shared<Releasing>(_keys, _time, key, claimant, copy, within, std::move(executor), std::move(done))->begin(within);
}

void NameClaims::held_here(const std::string& key, const NameClaim& claim, milliseconds within, Executor executor, std::function<void(bool)> done) const {
  if (claim.claimant.empty()) throw std::invalid_argument("held here: no claimant");
  _keys->held(key, within, std::move(executor), [claim, done = std::move(done)](const DecidedRead& own) {
    const auto held = own.finished && own.value ? claim_in(*own.value) : std::nullopt;
    done(held && held->claimant == claim.claimant && covers(held->asked, claim.asked));
  });
}

}  // namespace ilmarinen::directory
