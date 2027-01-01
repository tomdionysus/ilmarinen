//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/records.h"

#include <algorithm>
#include <set>
#include <string>
#include <type_traits>
#include <utility>

#include "dannan/encoding/base.h"
#include "dannan/net/codec.h"
#include "ilmarinen/git/ref_name.h"

namespace ilmarinen::repo {
namespace {

using dannan::net::Reader;
using dannan::net::Writer;

// Version 1 is every entry but one holding an LFS manifest candidate, which
// is version 2: each LFS value after its form. So each entry has one
// encoding, and every entry made before the manifest keeps its bytes.
constexpr uint8_t entry_version = 1;
constexpr uint8_t entry_version_forms = 2;

// An LFS value's form, in a version 2 entry: from 1, so a zero byte is none.
constexpr uint8_t form_inline = 1;
constexpr uint8_t form_manifest = 2;

// Each entry's kind, written after the version, so an entry of one kind is
// never read as another.
enum class Kind : uint8_t { meta = 1, ref = 2, pack = 3, midx = 4, lfs = 5, reach = 6 };

// Object formats as an entry writes them: from 1, so a zero byte is nothing.
constexpr uint8_t format_sha1 = 1;
constexpr uint8_t format_sha256 = 2;

void require(bool ok, const char* what) {
  if (!ok) throw std::invalid_argument(std::string("repository entry: ") + what);
}

[[noreturn]] void fail(const std::string& what) { throw MalformedEntry("repository entry: " + what); }

// Whether `a` is advertised before `b`: the higher stamp, then the higher
// author id, then the higher sequence.
template <class T>
bool before(const Candidate<T>& a, const Candidate<T>& b) noexcept {
  if (a.stamp_ns != b.stamp_ns) return a.stamp_ns > b.stamp_ns;
  if (a.dot.author != b.dot.author) return a.dot.author > b.dot.author;
  return a.dot.sequence > b.dot.sequence;
}

// ---- Values -----------------------------------------------------------------

uint8_t format_byte(git::ObjectFormat format) { return format == git::ObjectFormat::sha1 ? format_sha1 : format_sha256; }

void write_value(Writer& writer, const Meta& meta) {
  require(valid_ref(meta.head), "a HEAD that is not a valid ref name");
  writer.u8(format_byte(meta.format));
  writer.string(meta.head);
}

void write_value(Writer& writer, const RefValue& value) {
  writer.u8(value ? 1 : 0);
  if (!value) return;
  writer.u8(format_byte(value->format()));
  writer.raw(value->raw());
}

void write_value(Writer& writer, const PackValue& value) { writer.u8(value ? 1 : 0); }

void write_value(Writer& writer, const PackId& value) { writer.fixed(value.bytes); }
void write_value(Writer& writer, const ReachValue& value) { writer.fixed(value.index.bytes); }

void write_value(Writer& writer, const LfsValue& value) {
  require(whole(value), "an LFS object whose pieces are not what its length takes");
  writer.u64(value.length);
  writer.u64(value.piece_bytes);
  writer.u32(static_cast<uint32_t>(value.pieces.size()));
  for (const auto& piece : value.pieces) writer.fixed(piece);
}

Bytes value_bytes(const auto& value) {
  Writer writer;
  write_value(writer, value);
  return writer.take();
}

// Reads one entry, refusing anything not exactly what encode makes.
class EntryReader {
 public:
  explicit EntryReader(std::span<const uint8_t> bytes) : _reader(bytes) {}

  // Runs `read`, turning the codec's DecodeError into MalformedEntry.
  template <class Read>
  auto call(Read read) -> decltype(read()) {
    try {
      return read();
    } catch (const dannan::net::DecodeError& error) {
      fail(error.what());
    }
  }

  uint8_t u8() {
    return call([&] { return _reader.u8(); });
  }
  uint32_t u32() {
    return call([&] { return _reader.u32(); });
  }
  uint64_t u64() {
    return call([&] { return _reader.u64(); });
  }
  int64_t i64() {
    return call([&] { return _reader.i64(); });
  }
  std::string string(size_t max) {
    return call([&] { return _reader.string(max); });
  }
  template <size_t N>
  std::array<uint8_t, N> fixed() {
    return call([&] { return _reader.fixed<N>(); });
  }
  std::span<const uint8_t> view(size_t size) {
    return call([&] { return _reader.view(size); });
  }
  void finish() {
    call([&] { _reader.finish(); });
  }

  git::ObjectFormat format() {
    switch (u8()) {
      case format_sha1:
        return git::ObjectFormat::sha1;
      case format_sha256:
        return git::ObjectFormat::sha256;
      default:
        fail("an object format out of range");
    }
  }
  bool flag() {
    const auto value = u8();
    if (value > 1) fail("a flag other than 0 or 1");
    return value == 1;
  }

  void read(Meta& meta) {
    meta.format = format();
    meta.head = string(ref_name_max);
    if (!valid_ref(meta.head)) fail("a HEAD that is not a valid ref name");
  }
  void read(RefValue& value) {
    if (!flag()) {
      value.reset();
      return;
    }
    const auto id_format = format();
    value = git::ObjectId::from_raw(id_format, view(git::raw_size(id_format)));
  }
  void read(PackValue& value) { value = flag(); }
  void read(PackId& value) { value.bytes = fixed<32>(); }
  void read(ReachValue& value) { value.index.bytes = fixed<32>(); }
  // `value.manifest` is its form, read before it (false at version 1).
  void read(LfsValue& value) {
    value.length = u64();
    value.piece_bytes = u64();
    const auto count = u32();
    if (count > lfs_pieces_max) fail("more LFS pieces than the bound");
    value.pieces.clear();
    for (uint32_t i = 0; i < count; ++i) value.pieces.push_back(fixed<32>());
    if (!whole(value)) fail("an LFS object whose pieces are not what its length takes");
  }

 private:
  Reader _reader;
};

// ---- Slots ------------------------------------------------------------------

// Throws std::invalid_argument unless `slot` is in its canonical form.
template <class T>
void check_canonical(const Slot<T>& slot) {
  require(!slot.candidates.empty(), "a slot with no candidate");
  require(slot.candidates.size() <= candidates_max, "more candidates than the bound");
  require(slot.seen.size() <= authors_max, "more authors than the bound");
  std::set<Dot> dots;
  for (size_t i = 0; i < slot.candidates.size(); ++i) {
    const auto& candidate = slot.candidates[i];
    require(candidate.dot.sequence != 0, "a candidate with no dot");
    require(covers(slot.seen, candidate.dot), "a candidate whose dot the slot has not seen");
    require(i == 0 || before(slot.candidates[i - 1], candidate), "candidates out of order");
    require(dots.insert(candidate.dot).second, "two candidates of one dot");
    (void)value_bytes(candidate.value);
  }
  for (const auto& [author, sequence] : slot.seen) require(sequence != 0, "an author seen at sequence zero");
}

// `forms`: a version 2 entry's, each LFS value after its form.
template <class T>
void write_slot(Writer& writer, const Slot<T>& slot, bool forms) {
  check_canonical(slot);
  writer.u32(static_cast<uint32_t>(slot.seen.size()));
  for (const auto& [author, sequence] : slot.seen) {
    writer.fixed(author.bytes);
    writer.u64(sequence);
  }
  writer.u32(static_cast<uint32_t>(slot.candidates.size()));
  for (const auto& candidate : slot.candidates) {
    writer.fixed(candidate.dot.author.bytes);
    writer.u64(candidate.dot.sequence);
    writer.i64(candidate.stamp_ns);
    if constexpr (std::is_same_v<T, LfsValue>) {
      if (forms) writer.u8(candidate.value.manifest ? form_manifest : form_inline);
    }
    write_value(writer, candidate.value);
  }
}

template <class T>
Slot<T> read_slot(EntryReader& reader, bool forms = false) {
  Slot<T> slot;
  const auto authors = reader.u32();
  if (authors > authors_max) fail("more authors than the bound");
  for (uint32_t i = 0; i < authors; ++i) {
    NodeId author;
    author.bytes = reader.fixed<16>();
    const auto sequence = reader.u64();
    if (!slot.seen.empty() && !(slot.seen.rbegin()->first < author)) fail("authors out of order");
    slot.seen.emplace(author, sequence);
  }
  const auto count = reader.u32();
  if (count == 0 || count > candidates_max) fail("a candidate count out of bounds");
  for (uint32_t i = 0; i < count; ++i) {
    Candidate<T> candidate;
    candidate.dot.author.bytes = reader.fixed<16>();
    candidate.dot.sequence = reader.u64();
    candidate.stamp_ns = reader.i64();
    if constexpr (std::is_same_v<T, LfsValue>) {
      if (forms) {
        const auto form = reader.u8();
        if (form != form_inline && form != form_manifest) fail("an LFS value of no known form");
        candidate.value.manifest = form == form_manifest;
      }
    }
    reader.read(candidate.value);
    slot.candidates.push_back(std::move(candidate));
  }
  try {
    check_canonical(slot);
  } catch (const std::invalid_argument& error) {
    fail(error.what());
  }
  return slot;
}

// The candidates in the cluster's order, one per dot. Two of one value stay
// two: each dot is superseded only by a write that saw it, so dropping one
// would let a write that saw only the other supersede both, and the merge
// would no longer be associative.
template <class T>
std::vector<Candidate<T>> canonical(std::vector<Candidate<T>> candidates) {
  std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) { return before(a, b); });
  std::vector<Candidate<T>> out;
  std::set<Dot> dots;
  for (auto& candidate : candidates)
    if (dots.insert(candidate.dot).second) out.push_back(std::move(candidate));
  return out;
}

template <class T>
bool holds(const Slot<T>& slot, const Dot& dot) noexcept {
  return std::any_of(slot.candidates.begin(), slot.candidates.end(), [&](const auto& candidate) { return candidate.dot == dot; });
}

}  // namespace

bool covers(const Seen& seen, const Dot& dot) noexcept {
  const auto found = seen.find(dot.author);
  return found != seen.end() && found->second >= dot.sequence;
}

// ---- Keys -------------------------------------------------------------------

bool valid_ref(std::string_view name) noexcept { return name.size() <= ref_name_max && git::valid_ref_name(name); }

std::string repo_prefix(const RepoId& repo) { return dannan::encoding::hex(repo.bytes) + "/"; }
std::string meta_key(const RepoId& repo) { return repo_prefix(repo) + "meta"; }
std::string ref_prefix(const RepoId& repo) { return repo_prefix(repo) + "ref/"; }
std::string pack_prefix(const RepoId& repo) { return repo_prefix(repo) + "pack/"; }

std::string ref_key(const RepoId& repo, std::string_view name) {
  require(valid_ref(name), "a ref name git would refuse");
  return ref_prefix(repo) + std::string(name);
}

std::string pack_key(const RepoId& repo, const PackId& pack) { return pack_prefix(repo) + dannan::encoding::hex(pack.bytes); }
std::optional<PackId> pack_of_key(std::string_view key) {
  constexpr std::string_view kind = "/pack/";
  const size_t repo_hex = 2 * sizeof(RepoId::bytes);
  PackId out{};
  if (key.size() != repo_hex + kind.size() + 2 * out.bytes.size() || key.substr(repo_hex, kind.size()) != kind) return std::nullopt;
  const auto bytes = dannan::encoding::unhex(key.substr(repo_hex + kind.size()));
  if (!bytes || bytes->size() != out.bytes.size()) return std::nullopt;
  std::copy(bytes->begin(), bytes->end(), out.bytes.begin());
  return out;
}
std::string midx_key(const RepoId& repo) { return repo_prefix(repo) + "midx"; }
std::string reach_key(const RepoId& repo) { return repo_prefix(repo) + "reach"; }
std::string lfs_prefix(const RepoId& repo) { return repo_prefix(repo) + "lfs/"; }
std::string lfs_key(const RepoId& repo, const LfsOid& oid) { return lfs_prefix(repo) + dannan::encoding::hex(oid); }

// ---- Writes and the merge ---------------------------------------------------

template <class T>
Slot<T> write(const std::optional<Slot<T>>& parent, T value, Dot dot, int64_t stamp_ns) {
  if (dot.sequence == 0) throw std::invalid_argument("repository entry: a write with no dot");
  Slot<T> out;
  if (parent) {
    if (covers(parent->seen, dot)) throw std::invalid_argument("repository entry: a write at a dot its parent has seen");
    out.seen = parent->seen;
  }
  auto& sequence = out.seen[dot.author];
  sequence = std::max(sequence, dot.sequence);
  out.candidates.push_back({std::move(value), dot, stamp_ns});
  return out;
}

template <class T>
Slot<T> merge(const Slot<T>& a, const Slot<T>& b) {
  Slot<T> out;
  out.seen = a.seen;
  for (const auto& [author, sequence] : b.seen) {
    auto& joined = out.seen[author];
    joined = std::max(joined, sequence);
  }
  std::vector<Candidate<T>> kept;
  for (const auto& candidate : a.candidates)
    if (holds(b, candidate.dot) || !covers(b.seen, candidate.dot)) kept.push_back(candidate);
  for (const auto& candidate : b.candidates)
    if (!holds(a, candidate.dot) && !covers(a.seen, candidate.dot)) kept.push_back(candidate);
  // Each side superseding the other's every candidate takes two writes that
  // each saw the other, which unique dots never make. Should a reissued dot
  // make it, both sides' candidates stand rather than none.
  if (kept.empty()) {
    kept = a.candidates;
    kept.insert(kept.end(), b.candidates.begin(), b.candidates.end());
  }
  out.candidates = canonical(std::move(kept));
  return out;
}

template MetaSlot write(const std::optional<MetaSlot>&, Meta, Dot, int64_t);
template RefSlot write(const std::optional<RefSlot>&, RefValue, Dot, int64_t);
template PackSlot write(const std::optional<PackSlot>&, PackValue, Dot, int64_t);
template MidxSlot write(const std::optional<MidxSlot>&, PackId, Dot, int64_t);
template LfsSlot write(const std::optional<LfsSlot>&, LfsValue, Dot, int64_t);
template ReachSlot write(const std::optional<ReachSlot>&, ReachValue, Dot, int64_t);
template MetaSlot merge(const MetaSlot&, const MetaSlot&);
template RefSlot merge(const RefSlot&, const RefSlot&);
template PackSlot merge(const PackSlot&, const PackSlot&);
template MidxSlot merge(const MidxSlot&, const MidxSlot&);
template LfsSlot merge(const LfsSlot&, const LfsSlot&);
template ReachSlot merge(const ReachSlot&, const ReachSlot&);

Entry merge(const Entry& a, const Entry& b) {
  if (a.slot.index() != b.slot.index()) throw MalformedEntry("repository entry: two entries of one key of different kinds");
  return std::visit(
      [&](const auto& left) -> Entry {
        using S = std::decay_t<decltype(left)>;
        return Entry{merge(left, std::get<S>(b.slot))};
      },
      a.slot);
}

// ---- Reads ------------------------------------------------------------------

template <class T>
std::vector<T> values(const Slot<T>& slot) {
  // A slot holds one or two values but for a long-standing conflict, so a
  // linear search does; it also keeps g++ 14 on x86-64 from a false bounds
  // warning on ordering byte vectors.
  std::vector<T> out;
  std::vector<Bytes> seen;
  for (const auto& candidate : slot.candidates) {
    auto bytes = value_bytes(candidate.value);
    if (std::find(seen.begin(), seen.end(), bytes) != seen.end()) continue;
    seen.push_back(std::move(bytes));
    out.push_back(candidate.value);
  }
  return out;
}

template std::vector<Meta> values(const MetaSlot&);
template std::vector<RefValue> values(const RefSlot&);
template std::vector<PackValue> values(const PackSlot&);
template std::vector<PackId> values(const MidxSlot&);
template std::vector<LfsValue> values(const LfsSlot&);
template std::vector<ReachValue> values(const ReachSlot&);

bool conflicted(const RefSlot& ref) noexcept {
  if (ref.candidates.empty()) return false;
  const auto& first = ref.candidates.front().value;
  return std::any_of(ref.candidates.begin(), ref.candidates.end(), [&](const auto& candidate) { return candidate.value != first; });
}

bool deleted(const RefSlot& ref) noexcept {
  return std::none_of(ref.candidates.begin(), ref.candidates.end(), [](const auto& candidate) { return candidate.value.has_value(); });
}

bool deleted(const MetaSlot& meta) noexcept {
  return std::any_of(meta.candidates.begin(), meta.candidates.end(), [](const auto& candidate) { return candidate.value.head == deleted_head; });
}

LfsValue deleted_lfs() {
  LfsValue out;
  out.length = 1;
  out.piece_bytes = 1;
  out.pieces.emplace_back();
  return out;
}

namespace {

bool holds_value(const RefValue& value) noexcept { return value.has_value(); }
bool holds_value(const PackValue& value) noexcept { return value; }
bool holds_value(const PackId& value) noexcept { return value != PackId{}; }
bool holds_value(const ReachValue& value) noexcept { return value.index != PackId{}; }
// The zero object id names a deletion's piece and no other's.
bool holds_value(const LfsValue& value) noexcept { return value.manifest || value.pieces.size() != 1 || value.pieces.front() != git::PackName{}; }

}  // namespace

bool live(const Entry& entry) noexcept {
  return std::visit(
      [](const auto& slot) {
        if constexpr (std::is_same_v<std::decay_t<decltype(slot)>, MetaSlot>) {
          return !deleted(slot);
        } else {
          return std::any_of(slot.candidates.begin(), slot.candidates.end(), [](const auto& candidate) { return holds_value(candidate.value); });
        }
      },
      entry.slot);
}

bool expects(const std::optional<RefSlot>& ref, const git::ObjectId& old) noexcept {
  if (!ref) return old.is_null();
  return std::any_of(ref->candidates.begin(), ref->candidates.end(),
                     [&](const auto& candidate) { return candidate.value ? *candidate.value == old : old.is_null(); });
}

bool present(const PackSlot& pack) noexcept {
  return std::any_of(pack.candidates.begin(), pack.candidates.end(), [](const auto& candidate) { return candidate.value; });
}

bool lapsed(const Entry& entry, int64_t now_ns) noexcept {
  if (live(entry)) return false;
  return std::visit([&](const auto& slot) { return now_ns - slot.candidates.front().stamp_ns > deletion_window_ns; }, entry.slot);
}

namespace {

uint64_t pieces_for(uint64_t length, uint64_t piece_bytes) noexcept { return length / piece_bytes + (length % piece_bytes != 0 ? 1 : 0); }

}  // namespace

bool whole(const LfsValue& bytes) noexcept {
  if (bytes.length == 0) return !bytes.manifest && bytes.piece_bytes == 0 && bytes.pieces.empty();
  if (bytes.piece_bytes == 0) return false;
  const uint64_t data = pieces_for(bytes.length, bytes.piece_bytes);
  if (!bytes.manifest) return data <= lfs_pieces_max && bytes.pieces.size() == data;
  // A manifest names what inline cannot, at most the setting's bound; its
  // name list, 32 bytes a data piece, is cut at the object's piece size.
  if (data <= lfs_pieces_max || bytes.length > lfs_length_max) return false;
  const uint64_t names = pieces_for(data * sizeof(git::PackName), bytes.piece_bytes);
  return names <= lfs_pieces_max && bytes.pieces.size() == names;
}

uint64_t data_pieces(const LfsValue& bytes) noexcept {
  if (bytes.piece_bytes == 0) return 0;
  return pieces_for(bytes.length, bytes.piece_bytes);
}

// ---- Encoding ---------------------------------------------------------------

Bytes encode(const Entry& entry) {
  const auto* lfs = std::get_if<LfsSlot>(&entry.slot);
  const bool forms = lfs && std::any_of(lfs->candidates.begin(), lfs->candidates.end(), [](const auto& candidate) { return candidate.value.manifest; });
  Writer writer;
  writer.u8(forms ? entry_version_forms : entry_version);
  std::visit(
      [&](const auto& slot) {
        using S = std::decay_t<decltype(slot)>;
        if constexpr (std::is_same_v<S, MetaSlot>) {
          writer.u8(static_cast<uint8_t>(Kind::meta));
        } else if constexpr (std::is_same_v<S, RefSlot>) {
          writer.u8(static_cast<uint8_t>(Kind::ref));
        } else if constexpr (std::is_same_v<S, PackSlot>) {
          writer.u8(static_cast<uint8_t>(Kind::pack));
        } else if constexpr (std::is_same_v<S, MidxSlot>) {
          writer.u8(static_cast<uint8_t>(Kind::midx));
        } else if constexpr (std::is_same_v<S, LfsSlot>) {
          writer.u8(static_cast<uint8_t>(Kind::lfs));
        } else {
          static_assert(std::is_same_v<S, ReachSlot>);
          writer.u8(static_cast<uint8_t>(Kind::reach));
        }
        write_slot(writer, slot, forms);
      },
      entry.slot);
  return writer.take();
}

Entry decode_entry(std::span<const uint8_t> bytes) {
  EntryReader reader(bytes);
  const auto version = reader.u8();
  if (version != entry_version && version != entry_version_forms) fail("a version other than 1 or 2");
  const bool forms = version == entry_version_forms;
  Entry entry;
  const auto kind = reader.u8();
  if (forms && kind != static_cast<uint8_t>(Kind::lfs)) fail("version 2 for an entry not an LFS object's");
  switch (kind) {
    case static_cast<uint8_t>(Kind::meta):
      entry.slot = read_slot<Meta>(reader);
      break;
    case static_cast<uint8_t>(Kind::ref):
      entry.slot = read_slot<RefValue>(reader);
      break;
    case static_cast<uint8_t>(Kind::pack):
      entry.slot = read_slot<PackValue>(reader);
      break;
    case static_cast<uint8_t>(Kind::midx):
      entry.slot = read_slot<PackId>(reader);
      break;
    case static_cast<uint8_t>(Kind::lfs):
      entry.slot = read_slot<LfsValue>(reader, forms);
      break;
    case static_cast<uint8_t>(Kind::reach):
      entry.slot = read_slot<ReachValue>(reader);
      break;
    default:
      fail("an entry of no kind");
  }
  reader.finish();
  if (forms) {
    const auto& lfs = std::get<LfsSlot>(entry.slot);
    if (std::none_of(lfs.candidates.begin(), lfs.candidates.end(), [](const auto& candidate) { return candidate.value.manifest; }))
      fail("version 2 with no manifest, which version 1 writes");
  }
  return entry;
}

}  // namespace ilmarinen::repo
