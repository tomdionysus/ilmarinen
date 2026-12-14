//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/lfs_store.h"

#include <array>
#include <boost/asio/post.hpp>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace ilmarinen::repo {

namespace {

std::string spool_name(const Entropy& entropy) {
  std::array<uint8_t, 8> drawn{};
  entropy(drawn);
  uint64_t n = 0;
  for (const auto byte : drawn) n = (n << 8) | byte;
  static const char* digits = "0123456789abcdef";
  std::string out = "lfs-";
  for (int shift = 60; shift >= 0; shift -= 4) out += digits[(n >> shift) & 0xf];
  return out;
}

}  // namespace

std::shared_ptr<LfsUpload> LfsUpload::start(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs,
                                            boost::asio::any_io_executor blocking, const RepoId& repo, const LfsOid& oid, uint64_t size,
                                            std::filesystem::path spool, const Entropy& entropy) {
  return std::make_shared<LfsUpload>(std::move(repositories), std::move(packs), std::move(blocking), repo, oid, size, std::move(spool), entropy);
}

LfsUpload::LfsUpload(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking,
                     const RepoId& repo, const LfsOid& oid, uint64_t size, std::filesystem::path spool, const Entropy& entropy)
    : _repositories(std::move(repositories)),
      _packs(std::move(packs)),
      _blocking(std::move(blocking)),
      _repo(repo),
      _oid(oid),
      _size(size),
      _spool_path(spool / spool_name(entropy)) {}

LfsUpload::~LfsUpload() {
  _spool_out.close();
  std::error_code ignored;
  std::filesystem::remove(_spool_path, ignored);
}

void LfsUpload::feed(std::vector<uint8_t> bytes, boost::asio::any_io_executor executor, Fed done) {
  boost::asio::post(_blocking, [self = shared_from_this(), bytes = std::move(bytes), executor, done = std::move(done)]() mutable {
    std::optional<std::string> refused;
    try {
      if (self->_refused) throw std::runtime_error(*self->_refused);
      if (bytes.size() > self->_size - self->_spooled) {
        self->_refused = "the object is longer than the " + std::to_string(self->_size) + " bytes it was named with";
        throw std::runtime_error(*self->_refused);
      }
      if (!bytes.empty()) {
        if (!self->_spool_out.is_open()) {
          self->_spool_out.open(self->_spool_path, std::ios::binary | std::ios::trunc);
          if (!self->_spool_out) throw std::runtime_error("the spool " + self->_spool_path.string() + " could not be made");
        }
        self->_spool_out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!self->_spool_out) throw std::runtime_error("the spool " + self->_spool_path.string() + " could not be written");
        self->_hasher.update(bytes);
        self->_spooled += bytes.size();
      }
    } catch (const std::exception& error) {
      refused = error.what();
      if (!self->_refused) self->_refused = refused;
    }
    boost::asio::post(executor, [done = std::move(done), refused = std::move(refused)] { done(refused); });
  });
}

void LfsUpload::finish(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Finished done) {
  _executor = std::move(executor);
  _deadline = _packs->time().now() + deadline;
  _done = std::move(done);
  boost::asio::post(_blocking, [self = shared_from_this()] {
    LfsStored refused;
    refused.result = LfsStored::Result::refused;
    try {
      // An object of length zero never opened its spool, and closing a stream
      // never opened sets its fail bit.
      if (self->_spool_out.is_open()) {
        self->_spool_out.close();
        if (self->_spool_out.fail()) throw std::runtime_error("the spool " + self->_spool_path.string() + " could not be written");
      }
      if (self->_refused) {
        refused.why = *self->_refused;
      } else if (self->_spooled != self->_size) {
        refused.why = "the object is " + std::to_string(self->_spooled) + " bytes, not the " + std::to_string(self->_size) + " it was named with";
      } else if (self->_hasher.finish().bytes != self->_oid) {
        refused.why = "the object's SHA-256 is not its oid";
      }
    } catch (const std::exception& error) {
      LfsStored failed;
      failed.why = error.what();
      return boost::asio::post(self->_executor, [self, failed = std::move(failed)]() mutable { self->end(std::move(failed)); });
    }
    if (!refused.why.empty()) return boost::asio::post(self->_executor, [self, refused = std::move(refused)]() mutable { self->end(std::move(refused)); });
    boost::asio::post(self->_executor, [self] {
      if (self->_size == 0) return self->commit(LfsValue{});
      const auto rest = self->left();
      if (!rest) {
        LfsStored late;
        late.why = "the upload: past its deadline";
        return self->end(std::move(late));
      }
      self->_packs->write_pieces(self->_spool_path, self->_size, *rest, self->_executor, [self](PiecesWritten written) {
        if (!written.finished) {
          LfsStored failed;
          failed.why = "the object could not be stored: " + written.why;
          return self->end(std::move(failed));
        }
        self->commit(std::move(written.bytes));
      });
    });
  });
}

void LfsUpload::commit(LfsValue bytes) {
  const auto rest = left();
  if (!rest) {
    LfsStored late;
    late.why = "the upload: past its deadline";
    return end(std::move(late));
  }
  // Called from a completion: what the commit throws ends this upload as
  // its fault, never on the event loop (law 1).
  try {
    commit_now(std::move(bytes), *rest);
  } catch (const std::exception& error) {
    LfsStored out;
    out.why = error.what();
    out.fault = error.what();
    end(std::move(out));
  }
}

void LfsUpload::commit_now(LfsValue bytes, std::chrono::milliseconds rest) {
  _repositories->commit({AddLfsObject{_repo, _oid, std::move(bytes)}}, true, rest, _executor, [self = shared_from_this()](Committed committed) {
    LfsStored out;
    if (committed.done()) {
      out.result = LfsStored::Result::stored;
    } else if (!committed.outcomes.empty() && committed.outcomes.front() == Outcome::missing) {
      out.why = "no such repository";
    } else {
      out.why = "the object could not be committed: " + committed.why;
    }
    out.committed = std::move(committed);
    self->end(std::move(out));
  });
}

void LfsUpload::end(LfsStored out) {
  _spool_out.close();
  std::error_code ignored;
  std::filesystem::remove(_spool_path, ignored);
  auto done = std::move(_done);
  done(std::move(out));
}

std::optional<std::chrono::milliseconds> LfsUpload::left() const {
  const auto now = _packs->time().now();
  if (now >= _deadline) return std::nullopt;
  return std::chrono::ceil<std::chrono::milliseconds>(_deadline - now);
}

std::optional<LfsValue> served_bytes(const LfsSlot& slot) {
  for (const auto& candidate : slot.candidates)
    if (whole(candidate.value)) return candidate.value;
  return std::nullopt;
}

}  // namespace ilmarinen::repo
