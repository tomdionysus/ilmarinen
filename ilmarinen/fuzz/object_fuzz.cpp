//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// An object as a push carries it: a header, then content git's parsers read
// by the header's type, in either object format (the first byte chooses).
// Every parser and every fsck check runs; only MalformedObject may escape.
// The header is checked against itself: what parses encodes back to its own
// bytes.

#include <span>
#include <stdexcept>
#include <string>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/git/commit.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/ref_name.h"
#include "ilmarinen/git/tree.h"

namespace {

using namespace ilmarinen::git;

void fail(const char* what) { throw std::logic_error(std::string("object: ") + what); }

void check(std::span<const uint8_t> data) {
  if (data.empty()) return;
  const auto format = (data[0] & 1) ? ObjectFormat::sha256 : ObjectFormat::sha1;
  const auto rest = data.subspan(1);
  ObjectHeader header{};
  try {
    header = parse_header(rest);
  } catch (const MalformedObject&) {
    return;
  }
  const auto encoded = encode_header(header.type, header.size);
  if (encoded.size() != header.length || std::string_view(reinterpret_cast<const char*>(rest.data()), header.length) != encoded) {
    fail("a header does not encode back to its bytes");
  }
  const auto content = rest.subspan(header.length);
  (void)object_id(format, header.type, content);
  try {
    switch (header.type) {
      case ObjectType::tree:
        (void)check_tree(parse_tree(format, content));
        break;
      case ObjectType::commit:
        (void)check_commit(format, content);
        (void)parse_commit(format, content);
        break;
      case ObjectType::tag:
        (void)check_tag(format, content);
        (void)valid_ref_name(parse_tag(format, content).name);
        break;
      case ObjectType::blob:
        break;
    }
  } catch (const MalformedObject&) {
  }
}

const dannan::fuzz::Registration registration("object", check, [] {
  using namespace std::string_view_literals;
  return ilmarinen::fuzz::seeds({
      "\0blob 6\0hello\n"sv,
      "\0tree 34\000100644 README\0\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f\x10\x11\x12\x13\x14"sv,
      "\0commit 150\0tree 4b825dc642cb6eb9a060e54bf8d69288fbee4904\nauthor A U Thor <a@example.com> 1700000000 +0100\ncommitter A U Thor <a@example.com> 1700000000 +0100\n\nm\n"sv,
      "\0tag 127\0object ce013625030ba8dba906f756967f9e9ca394464a\ntype commit\ntag v1.0\ntagger A U Thor <a@example.com> 1700000000 +0100\n\nRelease\n"sv,
  });
});

}  // namespace
