//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/lfs_store.h"

#include <algorithm>
#include <array>
#include <boost/asio/post.hpp>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/repo/step_budget.h"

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

constexpr uint64_t name_bytes = sizeof(git::PackName);

// A manifest's name list as the bytes write_pieces cuts into pieces: the data
// pieces' names in order, read from where the upload's pieces left them, not
// copied.
class NameList : public SpoolInput {
 public:
  explicit NameList(std::shared_ptr<const std::vector<git::PackName>> names) : _names(std::move(names)) {}

  std::vector<uint8_t> read(uint64_t offset, size_t length) override {
    if (offset > _names->size() * name_bytes || length > _names->size() * name_bytes - offset)
      throw std::runtime_error("an LFS object's name list: a read past its " + std::to_string(_names->size()) + " names");
    std::vector<uint8_t> out(length);
    for (size_t at = 0; at < length;) {
      const uint64_t byte = offset + at;
      const auto& name = (*_names)[static_cast<size_t>(byte / name_bytes)];
      const auto from = static_cast<size_t>(byte % name_bytes);
      const size_t take = std::min(length - at, name.size() - from);
      std::memcpy(out.data() + at, name.data() + from, take);
      at += take;
    }
    return out;
  }

 private:
  const std::shared_ptr<const std::vector<git::PackName>> _names;
};

template <class T>
void answer(const boost::asio::any_io_executor& executor, std::function<void(T)> done, T out) {
  boost::asio::post(executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
}

}  // namespace

std::shared_ptr<LfsUpload> LfsUpload::start(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs,
                                            boost::asio::any_io_executor blocking, const RepoId& repo, const LfsOid& oid, uint64_t size,
                                            std::filesystem::path spool, Spool& files, const Entropy& entropy) {
  return std::make_shared<LfsUpload>(std::move(repositories), std::move(packs), std::move(blocking), repo, oid, size, std::move(spool), files, entropy);
}

LfsUpload::LfsUpload(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking,
                     const RepoId& repo, const LfsOid& oid, uint64_t size, std::filesystem::path spool, Spool& files, const Entropy& entropy)
    : _repositories(std::move(repositories)),
      _packs(std::move(packs)),
      _files(files),
      _blocking(std::move(blocking)),
      _repo(repo),
      _oid(oid),
      _size(size),
      _spool_path(spool / spool_name(entropy)) {}

LfsUpload::~LfsUpload() {
  _spool_out.reset();
  _spool_in.reset();
  _files.remove(_spool_path);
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
        if (!self->_spool_out) self->_spool_out = self->_files.create(self->_spool_path);
        self->_spool_out->write(bytes);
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

void LfsUpload::finish(boost::asio::any_io_executor executor, Finished done) {
  _executor = std::move(executor);
  _done = std::move(done);
  boost::asio::post(_blocking, [self = shared_from_this()] {
    LfsStored refused;
    refused.result = LfsStored::Result::refused;
    try {
      // An object of length zero never made its spool.
      if (self->_spool_out) {
        self->_spool_out->close();
        self->_spool_out.reset();
      }
      if (self->_refused) {
        refused.why = *self->_refused;
      } else if (self->_spooled != self->_size) {
        refused.why = "the object is " + std::to_string(self->_spooled) + " bytes, not the " + std::to_string(self->_size) + " it was named with";
      } else if (self->_hasher.finish().bytes != self->_oid) {
        refused.why = "the object's SHA-256 is not its oid";
      } else if (self->_size > 0) {
        self->_spool_in = self->_files.open(self->_spool_path);
      }
    } catch (const std::exception& error) {
      LfsStored failed;
      failed.why = error.what();
      return boost::asio::post(self->_executor, [self, failed = std::move(failed)]() mutable { self->end(std::move(failed)); });
    }
    if (!refused.why.empty()) return boost::asio::post(self->_executor, [self, refused = std::move(refused)]() mutable { self->end(std::move(refused)); });
    boost::asio::post(self->_executor, [self] {
      if (self->_size == 0) return self->commit(LfsNamed{true, LfsValue{}, {}, {}});
      self->_packs->write_pieces(self->_spool_in, self->_size, PackStore::EachPiece{lfs_piece_budget(self->_packs->options().piece_bytes)}, self->_executor,
                                 [self](PiecesWritten written) {
                                   if (!written.finished) {
                                     LfsStored failed;
                                     failed.why = "the object could not be stored: " + written.why;
                                     return self->end(std::move(failed));
                                   }
                                   name_lfs(self->_packs, std::move(written.bytes), self->_executor, [self](LfsNamed named) {
                                     if (!named.finished) {
                                       LfsStored failed;
                                       failed.why = "the object could not be stored: " + named.why;
                                       return self->end(std::move(failed));
                                     }
                                     self->commit(std::move(named));
                                   });
                                 });
    });
  });
}

void LfsUpload::commit(LfsNamed named) {
  // Called from a completion: what the commit throws ends this upload as
  // its fault, never on the event loop (law 1).
  try {
    const auto budget = lfs_commit_budget(named.value.pieces.size() + named.data.size());
    commit_now(std::move(named.value), std::move(named.data), budget);
  } catch (const std::exception& error) {
    LfsStored out;
    out.why = error.what();
    out.fault = error.what();
    end(std::move(out));
  }
}

void LfsUpload::commit_now(LfsValue bytes, std::vector<git::PackName> data, std::chrono::milliseconds budget) {
  _repositories->commit({AddLfsObject{_repo, _oid, std::move(bytes), std::move(data)}}, true, budget, _executor,
                        [self = shared_from_this()](Committed committed) {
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
  _spool_out.reset();
  _spool_in.reset();
  _files.remove(_spool_path);
  auto done = std::move(_done);
  done(std::move(out));
}

std::chrono::milliseconds lfs_piece_budget(uint64_t piece_bytes) { return step_budget(piece_bytes); }

std::chrono::milliseconds lfs_commit_budget(uint64_t pieces_claimed) { return std::chrono::milliseconds(60'000) + std::chrono::milliseconds(pieces_claimed); }

std::optional<LfsValue> served_bytes(const LfsSlot& slot) {
  for (const auto& candidate : slot.candidates)
    if (whole(candidate.value)) return candidate.value;
  return std::nullopt;
}

void name_lfs(std::shared_ptr<PackStore> packs, git::PackBytes written, boost::asio::any_io_executor executor, std::function<void(LfsNamed)> done) {
  if (written.pieces.size() <= lfs_pieces_max) {
    LfsNamed out;
    out.finished = true;
    out.value = LfsValue{written.length, written.piece_bytes, std::move(written.pieces)};
    return answer(executor, std::move(done), std::move(out));
  }
  auto names = std::make_shared<const std::vector<git::PackName>>(std::move(written.pieces));
  const uint64_t list = names->size() * name_bytes;
  packs->write_pieces(std::make_shared<NameList>(names), list, PackStore::EachPiece{lfs_piece_budget(packs->options().piece_bytes)}, executor,
                      [names, length = written.length, piece_bytes = written.piece_bytes, done = std::move(done)](PiecesWritten listed) {
                        LfsNamed out;
                        if (!listed.finished) {
                          out.why = "its name list: " + listed.why;
                        } else if (listed.bytes.piece_bytes != piece_bytes) {
                          // One store cuts both; a value has one piece size.
                          out.why =
                              "its name list was cut at " + std::to_string(listed.bytes.piece_bytes) + " bytes, its data at " + std::to_string(piece_bytes);
                        } else {
                          out.finished = true;
                          out.value = LfsValue{length, piece_bytes, std::move(listed.bytes.pieces), true};
                          out.data = *names;
                        }
                        done(std::move(out));
                      });
}

void lfs_names(std::shared_ptr<PackStore> packs, const LfsValue& where, uint64_t first, uint64_t count, std::chrono::milliseconds deadline,
               boost::asio::any_io_executor executor, std::function<void(LfsNames)> done) {
  LfsNames out;
  const uint64_t data = where.manifest && whole(where) ? data_pieces(where) : 0;
  if (data == 0) {
    out.why = "an LFS value that is no whole manifest";
    return answer(executor, std::move(done), std::move(out));
  }
  if (first > data || count > data - first) {
    out.why = "data pieces " + std::to_string(first) + " to " + std::to_string(first + count) + " of a manifest of " + std::to_string(data);
    return answer(executor, std::move(done), std::move(out));
  }
  if (count == 0) {
    out.finished = true;
    return answer(executor, std::move(done), std::move(out));
  }
  packs->read(git::PackBytes{data * name_bytes, where.piece_bytes, where.pieces}, first * name_bytes, count * name_bytes, deadline, std::move(executor),
              [count, done = std::move(done)](RangeRead read) {
                LfsNames got;
                if (!read.finished) {
                  got.why = "its name list: " + read.why;
                } else {
                  got.finished = true;
                  got.names.resize(static_cast<size_t>(count));
                  for (size_t i = 0; i < got.names.size(); ++i) std::memcpy(got.names[i].data(), read.bytes.data() + i * name_bytes, name_bytes);
                }
                done(std::move(got));
              });
}

void read_lfs(std::shared_ptr<PackStore> packs, const LfsValue& where, uint64_t offset, uint64_t length, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, PackStore::Read done) {
  if (!where.manifest)
    return packs->read(git::PackBytes{where.length, where.piece_bytes, where.pieces}, offset, length, deadline, std::move(executor), std::move(done));
  if (!whole(where)) throw std::invalid_argument("lfs store: a manifest whose pieces are not what its length takes");
  if (offset > where.length || length > where.length - offset) throw std::invalid_argument("lfs store: a range past the object");
  if (length == 0) return answer(executor, std::move(done), RangeRead{true, {}, {}});
  // The data pieces the range covers, named first, then read as the one
  // run of pieces they are; both within the one deadline.
  const uint64_t piece_bytes = where.piece_bytes;
  const uint64_t first = offset / piece_bytes;
  const uint64_t last = (offset + length - 1) / piece_bytes;
  const uint64_t run = std::min((last + 1) * piece_bytes, where.length) - first * piece_bytes;
  auto limit = std::make_shared<limit::CallLimit>(packs->time(), deadline);
  lfs_names(packs, where, first, last - first + 1, deadline, executor,
            [packs, limit, piece_bytes, first, run, at = offset - first * piece_bytes, length, executor, done = std::move(done)](LfsNames named) mutable {
              if (!named.finished) return done(RangeRead{false, {}, named.why});
              const auto rest = limit->left();
              if (!rest) return done(RangeRead{false, {}, "reading an LFS object: past its deadline"});
              packs->read(git::PackBytes{run, piece_bytes, std::move(named.names)}, at, length, *rest, executor, std::move(done));
            });
}

}  // namespace ilmarinen::repo
