//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/spool_files.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace ilmarinen::repo {
namespace {

class StreamFile final : public SpoolFile {
 public:
  explicit StreamFile(std::filesystem::path path) : _path(std::move(path)), _out(_path, std::ios::binary | std::ios::trunc) {
    if (!_out) throw std::runtime_error("the spool " + _path.string() + " could not be made");
  }
  void write(std::span<const uint8_t> bytes) override {
    _out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!_out) throw std::runtime_error("the spool " + _path.string() + " could not be written");
  }
  void close() override {
    _out.close();
    if (_out.fail()) throw std::runtime_error("the spool " + _path.string() + " could not be written");
  }

 private:
  const std::filesystem::path _path;
  std::ofstream _out;
};

// Reads by offset on one descriptor, which has no position to share, so any
// number of threads read at once.
class FileReader final : public SpoolInput {
 public:
  explicit FileReader(std::filesystem::path path) : _path(std::move(path)), _file(::open(_path.c_str(), O_RDONLY | O_CLOEXEC)) {
    if (_file < 0) throw std::runtime_error("the spool " + _path.string() + " could not be opened: " + std::generic_category().message(errno));
  }
  ~FileReader() override { ::close(_file); }
  FileReader(const FileReader&) = delete;
  FileReader& operator=(const FileReader&) = delete;

  std::vector<uint8_t> read(uint64_t offset, size_t length) override {
    std::vector<uint8_t> out(length);
    for (size_t got = 0; got < length;) {
      const auto count = ::pread(_file, out.data() + got, length - got, static_cast<off_t>(offset + got));
      if (count < 0 && errno == EINTR) continue;
      if (count < 0) throw std::runtime_error("the spool " + _path.string() + " could not be read: " + std::generic_category().message(errno));
      if (count == 0) throw std::runtime_error("the spool " + _path.string() + " is shorter than asked");
      got += static_cast<size_t>(count);
    }
    return out;
  }

 private:
  const std::filesystem::path _path;
  const int _file;
};

}  // namespace

std::unique_ptr<SpoolInput> FileSpool::open(const std::filesystem::path& path) { return std::make_unique<FileReader>(path); }

std::unique_ptr<SpoolFile> FileSpool::create(const std::filesystem::path& path) { return std::make_unique<StreamFile>(path); }

void FileSpool::remove(const std::filesystem::path& path) noexcept {
  std::error_code ignored;
  std::filesystem::remove(path, ignored);
}

std::vector<std::string> FileSpool::names(const std::filesystem::path& directory) {
  std::vector<std::string> out;
  std::error_code error;
  if (!std::filesystem::exists(directory, error)) return out;
  std::filesystem::directory_iterator it(directory, error);
  if (error) throw std::runtime_error("the spool " + directory.string() + " could not be read: " + error.message());
  for (const auto& entry : it) {
    if (entry.is_regular_file(error)) out.push_back(entry.path().filename().string());
  }
  return out;
}

uint64_t FileSpool::space(const std::filesystem::path& directory) {
  std::error_code error;
  const auto info = std::filesystem::space(directory, error);
  if (error) throw std::runtime_error("the spool " + directory.string() + "'s free space could not be read: " + error.message());
  return info.available;
}

}  // namespace ilmarinen::repo
