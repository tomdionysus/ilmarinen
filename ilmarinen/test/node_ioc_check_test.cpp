//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Inversion of control, enforced (CLAUDE.md, "Dependency injection over
// globals"; the stack's rule): outside the composition root and the adapters,
// nothing names a clock, the environment, a thread, a process or a file
// read or write, a concrete adapter or sink, or a lock that is not Dannan's. Lugh's
// node_ioc_check_test, itself from T.O.M.S's ioc-acceptance, carried over:
// the same patterns, each proved by a line it must catch. The library and
// the daemon are checked; the tests and fuzz targets are not the service.
// Comments are not searched: a comment naming getenv is not a call.

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef ILMARINEN_SOURCE_DIR
#error "ILMARINEN_SOURCE_DIR must name the source tree"
#endif

namespace {

struct Pattern {
  std::string name;
  // Plain text every match contains: only a line holding one goes to the
  // regex, which is slow, and which stays the judge.
  std::vector<std::string> needles;
  std::regex regex;
  // A line the pattern must catch, so a pattern that has stopped matching
  // anything, or whose needles miss what its regex catches, fails here
  // rather than passing everything.
  std::string example;

  bool matches(const std::string& line) const {
    const auto holds = [&](const std::string& needle) { return line.find(needle) != std::string::npos; };
    return std::any_of(needles.begin(), needles.end(), holds) && std::regex_search(line, regex);
  }
};

std::vector<Pattern> patterns() {
  return {
      // A clock's now(), not a member of ours that happens to be called now.
      {"::now()", {"::now()"}, std::regex(R"(\b(?:\w+_clock|Clock)::now\(\))"), "auto t = std::chrono::system_clock::now();"},
      // The calendar and the zone are the system's: the time of day, the zone
      // in force and the clock behind them are read only through the ports.
      {"calendar or zone",
       {"time", "tz", "zone"},
       std::regex(
           R"(\b(?:localtime(?:_r)?|gmtime(?:_r)?|mktime|timegm|timelocal|tzset|strftime|strptime|put_time|get_time|clock_gettime|gettimeofday|current_zone|locate_zone|zoned_time|tzname)\s*[(\[<]|(?:^|[^\w.>:])(?:std)?::time\s*\(|\btime\s*\(\s*(?:nullptr|NULL|0|&))"),
       "const auto t = std::time(nullptr);"},
      // A timer is a port too: a wait on injected time is Dannan's TimeWait,
      // which arms no real timer on a stepped or simulated clock.
      {"timer", {"_timer"}, std::regex(R"(\b(?:steady|system|deadline|high_resolution|basic_waitable)_timer\b)"), "boost::asio::steady_timer timer(executor);"},
      // A blocking wait with a bound is a wait on the real clock: the bound
      // is measured on the injected TimeSource, by a TimeWait that wakes it.
      {"real-clock wait",
       {"wait_for", "wait_until", "sleep_for", "sleep_until"},
       std::regex(R"(\b(?:wait_for|wait_until|sleep_for|sleep_until)\s*\()"),
       "_gone.wait_for(lock, within, [&] { return _held.empty(); });"},
      // Mutable state outside an object: a static or thread_local variable
      // that is not const, constexpr or constinit, a singleton among them.
      {"mutable static",
       {"static ", "thread_local "},
       std::regex(
           R"((?:^|[;{}])\s*(?:inline\s+)?(?:static|thread_local)\s+(?:(?:static|thread_local|inline)\s+)*(?![^=;{(\[]*\bconst(?:expr|init)?\b)(?:[\w:,\s*&]|<[^;=]*>)+?\b\w+\s*(?:=|;|\{|\[))"),
       "static std::map<std::string, int> cache;"},
      // The same at namespace scope without `static`: a variable defined at
      // the start of a line, where clang-format leaves a namespace's body and
      // nothing else, since members and locals are indented.
      // Known gaps of both: a const inside a template argument
      // (std::vector<const char*>) is read as the variable's own; a definition
      // whose type and name are on different lines, or that follows a type
      // defined on the same line (struct {...} x;), is not seen.
      {"mutable global",
       {"=", ";", "{", "["},
       std::regex(
           R"(^(?!(?:const|constexpr|constinit|static|thread_local|inline|extern|using|typedef|class|struct|enum|union|namespace|template|friend|return|typename|case|default|goto|delete|throw)\b)(?:[A-Za-z_][\w:]*(?:<[^;=]*>)?[\s*&]+)+(?!operator\b)[A-Za-z_]\w*\s*(?:=|;|\{|\[))"),
       "std::map<std::string, int> cache;"},
      {"getenv", {"getenv"}, std::regex(R"(\bgetenv\b)"), "const char* home = std::getenv(\"HOME\");"},
      {"gethostname", {"gethostname"}, std::regex(R"(\bgethostname\b)"), "gethostname(name, sizeof name);"},
      {"thread", {"thread"}, std::regex(R"(std::j?thread\b(?!::id\b)|\bthread_pool\b)"), "std::thread worker([] {});"},
      {"fork/exec/popen",
       {"fork", "exec", "popen", "posix_spawn", "system"},
       std::regex(R"(\b(?:fork|vfork|execv\w*|execl\w*|popen|posix_spawn\w*|system)\s*\()"),
       "if (fork() == 0) {"},
      {"file write",
       {"ofstream", "fopen", "filesystem::"},
       std::regex(
           R"(std::ofstream\b|\bfopen\s*\(|std::filesystem::(?:rename|remove|remove_all|create_directories|create_directory|copy|copy_file|permissions)\b)"),
       "std::filesystem::remove_all(path);"},
      {"file read", {"ifstream", "fstream", "fread"}, std::regex(R"(std::(?:basic_)?i?fstream\b|\bfread\s*\()"), "std::ifstream in(file, std::ios::binary);"},
      // A std::filesystem call that asks the disk: a path's own arithmetic
      // (std::filesystem::path, lexically_relative) is not one.
      {"file system query",
       {"filesystem::"},
       std::regex(
           R"(std::filesystem::(?:exists|file_size|(?:recursive_)?directory_iterator|space|status|symlink_status|is_regular_file|is_directory|is_empty|is_symlink|last_write_time|canonical|weakly_canonical|temp_directory_path|current_path|resize_file|equivalent|hard_link_count|read_symlink|create_symlink|create_hard_link|create_directory_symlink|rename)\b)"),
       "if (std::filesystem::exists(path)) {"},
      {"randomness", {"RAND_bytes", "random_device"}, std::regex(R"(\bRAND_bytes\b|std::random_device\b)"), "RAND_bytes(out, 32);"},
      // A POSIX call on a file, at global scope: ::open, ::read, ::write, ::rename and the rest.
      {"POSIX file call",
       {"::open", "::creat", "::write", "::read", "::pread", "::stat", "::lstat", "::fstat", "::opendir", "::unlink", "::rename", "::link", "::mkdir",
        "::fsync", "::ftruncate"},
       std::regex(R"((?:^|[^\w.>:])::(?:open|creat|write|read|pread|stat|lstat|fstat|opendir|unlink|rename|link|mkdir|fsync|ftruncate)\s*\()"),
       "const auto put = ::write(fd, data, size);"},
      {"terminal", {"isatty", "tcgetattr", "tcsetattr"}, std::regex(R"(\b(?:isatty|tcgetattr|tcsetattr)\b)"), "if (::isatty(1) == 1) {"},
      // The process's own memory: locking, mapping and limits.
      {"process memory",
       {"CRYPTO_secure_malloc_init", "mlock", "mmap", "setrlimit"},
       std::regex(R"(\bCRYPTO_secure_malloc_init\b|\bmlock(?:all)?\b|\bmmap\b|\bsetrlimit\b)"),
       "setrlimit(RLIMIT_CORE, &none);"},
      // Dannan's clocks and environment are the process's: only the
      // composition root reaches for them.
      {"Dannan clock or environment",
       {"SteadyTimeSource", "SystemWallClock", "steady_time_source", "system_wall_clock", "process_environment"},
       std::regex(R"(\b(?:SteadyTimeSource|SystemWallClock|steady_time_source|system_wall_clock|process_environment)\b)"),
       "const auto& wall = dannan::contract::system_wall_clock();"},
      // Every lock is one of Dannan's (dannan/contract/thread_safety.h), so
      // the thread-safety analysis sees every one.
      {"unchecked lock",
       {"std::mutex", "std::shared_mutex", "std::recursive_mutex", "std::lock_guard", "std::unique_lock", "std::scoped_lock", "std::shared_lock"},
       std::regex(R"(std::(?:mutex|shared_mutex|recursive_mutex|lock_guard|unique_lock|scoped_lock|shared_lock)\b)"),
       "std::lock_guard<std::mutex> lock(_mutex);"},
  };
}

// Exempt from every pattern: the composition root, and the adapters, whose
// job is to be the one place that names the real thing. Each adapter is
// added here as it is written, with what it adapts.
const std::set<std::string> adapters = {
    "tools/ilmarinend.cpp",
    // The command line's own composition root, and its ports' real adapters:
    // the files, the processes, the terminal and the requests.
    "tools/ilm.cpp",
    "ilmarinen/cli/system.cpp",
    "ilmarinen/cli/system.h",
    // A composition root: the build-time generator of the regular
    // expressions' Unicode tables, a main of its own, never linked into ilm
    // or the node.
    "tools/unicode_tables.cpp",
    // The spool: the node's scratch files.
    "ilmarinen/repo/spool_files.cpp",
    "ilmarinen/repo/spool_files.h",
};

// The text with // and /* */ comments blanked, line breaks kept, string and
// character literals kept.
std::string strip_comments(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size();) {
    // A ' after a letter or a digit is a digit separator, not a character's.
    const bool separates = i > 0 && std::isalnum(static_cast<unsigned char>(text[i - 1])) != 0;
    if (text[i] == '"' || (text[i] == '\'' && !separates)) {
      std::size_t j = i + 1;
      while (j < text.size() && text[j] != text[i]) j += text[j] == '\\' ? 2 : 1;
      out.append(text, i, std::min(j + 1, text.size()) - i);
      i = j + 1;
    } else if (text.compare(i, 2, "//") == 0) {
      const auto end = text.find('\n', i);
      i = end == std::string::npos ? text.size() : end;
    } else if (text.compare(i, 2, "/*") == 0) {
      const auto close = text.find("*/", i + 2);
      const auto end = close == std::string::npos ? text.size() : close + 2;
      out.append(static_cast<std::size_t>(std::count(text.begin() + static_cast<std::ptrdiff_t>(i), text.begin() + static_cast<std::ptrdiff_t>(end), '\n')),
                 '\n');
      i = end;
    } else {
      out.push_back(text[i++]);
    }
  }
  return out;
}

// Every .cpp and .h of the library and the daemon, by repository-relative path.
std::vector<std::string> service_sources(const std::filesystem::path& root) {
  std::vector<std::string> out;
  for (const auto* top : {"ilmarinen", "tools"}) {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root / top)) {
      if (!entry.is_regular_file()) continue;
      const auto extension = entry.path().extension();
      if (extension != ".cpp" && extension != ".h") continue;
      const auto relative = entry.path().lexically_relative(root).generic_string();
      if (relative.rfind("ilmarinen/test/", 0) == 0 || relative.rfind("ilmarinen/fuzz/", 0) == 0) continue;
      out.push_back(relative);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

const Pattern& named(const std::vector<Pattern>& all, const std::string& name) {
  return *std::find_if(all.begin(), all.end(), [&](const Pattern& p) { return p.name == name; });
}

}  // namespace

TEST(IocCheck, EveryPatternCatchesWhatItForbids) {
  for (const auto& pattern : patterns()) EXPECT_TRUE(pattern.matches(pattern.example)) << pattern.name;
}

TEST(IocCheck, OursAreNotTheirs) {
  // A member called now(), a namespace-qualified call, and a word that only contains one.
  const auto all = patterns();
  EXPECT_FALSE(named(all, "::now()").matches("const auto t = _time.now();"));
  EXPECT_FALSE(named(all, "::now()").matches("const auto t = context.time().now();"));
  // A builtin's name in a string, a member, and a word that ends in one.
  EXPECT_FALSE(named(all, "calendar or zone").matches(R"(      {"gmtime/0", dated(false)},)"));
  EXPECT_FALSE(named(all, "calendar or zone").matches("const auto t = _time.now();"));
  EXPECT_FALSE(named(all, "calendar or zone").matches("const auto rest = left_time(deadline);"));
  EXPECT_FALSE(named(all, "calendar or zone").matches("return context.time();"));
  for (const char* line : {"::localtime_r(&when, &parts);", "::tzset();", "if (::tzname[0]) {", "time(&now);", "::time(nullptr);",
                           "clock_gettime(CLOCK_REALTIME, &ts);", "const auto* zone = std::chrono::current_zone();", "out << std::put_time(&tm, \"%F\");"}) {
    EXPECT_TRUE(named(all, "calendar or zone").matches(line)) << line;
  }
  EXPECT_FALSE(named(all, "POSIX file call").matches("socket.write(buffer);"));
  EXPECT_FALSE(named(all, "POSIX file call").matches("boost::asio::write(stream, buffer);"));
  EXPECT_FALSE(named(all, "unchecked lock").matches("dannan::contract::Lock lock(_mutex);"));
  EXPECT_FALSE(named(all, "fork/exec/popen").matches("const auto ecosystem = 1;"));
  EXPECT_FALSE(named(all, "file system query").matches("const std::filesystem::path file = spool / name;"));
  EXPECT_FALSE(named(all, "file system query").matches("const auto relative = std::filesystem::path(a).lexically_relative(root);"));
  EXPECT_FALSE(named(all, "POSIX file call").matches("boost::asio::read(stream, buffer);"));
  // A wait of our own that only shares a word, and the waits forbidden.
  EXPECT_FALSE(named(all, "real-clock wait").matches("const auto short_of = wait_for_copies(replication, bound);"));
  EXPECT_FALSE(named(all, "real-clock wait").matches("gone.wait(lock.native(), [&] { return held.empty(); });"));
  for (const char* line : {"std::this_thread::sleep_for(std::chrono::seconds(1));", "cv.wait_until(lock, deadline);", "future.wait_for(within);"})
    EXPECT_TRUE(named(all, "real-clock wait").matches(line)) << line;
  // Constants, functions and casts are not mutable statics; the variables are.
  for (const char* line : {"static constexpr size_t cluster = 5;", "static const std::string name = \"x\";", "static inline constexpr int n = 1;",
                           "static const char* digits = \"0123456789\";", "static constinit const int depth = 0;",
                           "static bool is_digit(char c) { return c >= '0' && c <= '9'; }", "static std::vector<std::string> names(const Tree& tree);",
                           "const auto n = static_cast<int>(x);", "static_assert(sizeof(int) == 4);", "constexpr int n = 1;",
                           "inline bool operator==(const A& a, const B& b) { return true; }", "  static constexpr dannan::sched::ThreadSafety safety = {};"})
    EXPECT_FALSE(named(all, "mutable static").matches(line)) << line;
  for (const char* line : {"static int calls = 0;", "thread_local int depth = 0;", "static Registry instance;", "  static std::atomic<uint64_t> next{1};",
                           "void f() { static bool once = false; }", "inline static std::vector<int> made[4];", "static std::function<void()> hook;"})
    EXPECT_TRUE(named(all, "mutable static").matches(line)) << line;
  // At namespace scope: constants, declarations, definitions of functions, and
  // anything indented are not mutable globals; the variables are.
  for (const char* line :
       {"const std::set<std::string> adapters = {", "constexpr int n = 1;", "extern int counter;", "using Names = std::vector<std::string>;", "class Store;",
        "struct Pattern {", "namespace ilmarinen::node {", "void f() {", "bool operator==(const A& a, const B& b);",
        "std::vector<std::string> service_sources(const std::filesystem::path& root) {", "Store::Store(Time& time) : _time(time) {}", "  int calls = 0;",
        "  std::string name;", "    total += n;", "}  // namespace ilmarinen::node",
        "ILM_REPO: the repository, as [HOST/]OWNER/REPO, for commands that otherwise work on", "template <typename T>", "static int calls = 0;"})
    EXPECT_FALSE(named(all, "mutable global").matches(line)) << line;
  for (const char* line : {"int calls = 0;", "std::atomic<uint64_t> next{1};", "Registry* instance = nullptr;", "std::function<void()> hook;",
                           "std::vector<int> made[4];", "auto handler = [](int n) { return n; };", "dannan::contract::Mutex _lock;"})
    EXPECT_TRUE(named(all, "mutable global").matches(line)) << line;
  // Which thread this is, a value, starts none.
  EXPECT_FALSE(named(all, "thread").matches("std::vector<std::thread::id> _running;"));
  EXPECT_TRUE(named(all, "thread").matches("std::thread worker; std::thread::id id;"));
}

TEST(IocCheck, CommentsAreNotSearched) {
  EXPECT_EQ(strip_comments("a; // getenv\nb;"), "a; \nb;");
  EXPECT_EQ(strip_comments("a; /* getenv\n fork() */ b;"), "a; \n b;");
  EXPECT_EQ(strip_comments("auto s = \"// not a comment\";"), "auto s = \"// not a comment\";");
  EXPECT_EQ(strip_comments("auto s = \"a \\\" // b\"; // c"), "auto s = \"a \\\" // b\"; ");
  // A quote as a character opens no string, and a digit separator no character.
  EXPECT_EQ(strip_comments("if (c == '\"') a; // getenv\nb;"), "if (c == '\"') a; \nb;");
  EXPECT_EQ(strip_comments("if (c == '\\'') a; // getenv\nb;"), "if (c == '\\'') a; \nb;");
  EXPECT_EQ(strip_comments("auto n = 1'000; // it's"), "auto n = 1'000; ");
}

TEST(IocCheck, NothingOutsideTheCompositionRootAndTheAdapters) {
  const std::filesystem::path root(ILMARINEN_SOURCE_DIR);
  const auto sources = service_sources(root);
  ASSERT_GT(sources.size(), 50u) << "the source tree was not found at " << root;
  for (const auto& adapter : adapters) EXPECT_TRUE(std::filesystem::exists(root / adapter)) << adapter << " is listed as an adapter and does not exist";

  const auto all = patterns();
  std::vector<std::string> hits;
  for (const auto& relative : sources) {
    if (adapters.count(relative) != 0) continue;
    std::ifstream in(root / relative, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    std::istringstream lines(strip_comments(text.str()));
    std::string line;
    for (int number = 1; std::getline(lines, line); ++number) {
      for (const auto& pattern : all) {
        if (pattern.matches(line)) hits.push_back(relative + ":" + std::to_string(number) + ": " + pattern.name + ": " + line);
      }
    }
  }
  std::string report;
  for (const auto& hit : hits) report += hit + "\n";
  EXPECT_TRUE(hits.empty()) << "outside the composition roots (tools/) and the adapters, nothing may name these:\n" << report;
}
