#!/bin/sh
#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# One CI step on Debian 13, as the nodes have it, in GitHub's runner, a local
# container or a build node; .github/workflows/ci.yml runs each as its own job.
#
#   tools/ci.sh check      the header block on every source, and clang-format
#   tools/ci.sh release    g++ release build, warnings as errors, the stack's Boost
#                          only (pinned-boost), and the tests
#   tools/ci.sh clang      the same with clang++ (and -Wthread-safety)
#   tools/ci.sh asan       AddressSanitizer and UndefinedBehaviorSanitizer
#   tools/ci.sh tsan       ThreadSanitizer
#   tools/ci.sh coverage   a coverage build's tests; lcov report build-ci/coverage.info
#   tools/ci.sh fuzz       each libFuzzer target (ilmarinen/fuzz/) from its seeds, under ASan and
#                          UBSan, ILMARINEN_FUZZ_SECONDS each (default 60); a finding lands in
#                          build-ci/fuzz/findings/
#   tools/ci.sh admin      the admin frontend (admin/): its dependencies, typecheck, the page
#                          and the Tir Admin plugin built, and both tested in Chromium,
#                          which is installed for the user who runs this if it is not there;
#                          and the admin's client against a real ilmarinend, built first
#   tools/ci.sh ilm-alone <dir>
#                          that build-ci/<dir>/ilm loads no Dagda library (release and
#                          clang run it too)
#
# Ilmarinen exports no library, so there is no library package step.
#
# Builds go under build-ci/ (ILMARINEN_CI_OUT to move it), one job per CPU
# (ILMARINEN_CI_JOBS to set it: no more than the cores claimed on a shared build
# node). release, clang and coverage link the installed Dannan and Dagda
# (libdannan-dev, libdagda-dev). asan, tsan and fuzz build both from source,
# instrumented, fetched at their pinned tags from the sibling checkouts when
# there are any, else from their public repositories (ILMARINEN_DANNAN_REPOSITORY
# and ILMARINEN_DAGDA_REPOSITORY to name others).
# Needs g++ cmake ninja-build libdannan-dev libdagda-dev dannan-boost1.92-dev libssl-dev zlib1g-dev
# libyaml-cpp-dev libgtest-dev openssl, and for its step clang, clang-format, lcov or nodejs
# and npm.

set -eu

top=$(cd "$(dirname "$0")/.." && pwd)
out=${ILMARINEN_CI_OUT:-$top/build-ci}
jobs=${ILMARINEN_CI_JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)}
step=${1:-}
if [ -z "${ILMARINEN_DANNAN_REPOSITORY:-}" ]; then
  if [ -d "$top/../dannan/.git" ]; then
    ILMARINEN_DANNAN_REPOSITORY=$top/../dannan
  else
    ILMARINEN_DANNAN_REPOSITORY=https://github.com/tomdionysus/dannan.git
  fi
fi
if [ -z "${ILMARINEN_DAGDA_REPOSITORY:-}" ]; then
  if [ -d "$top/../dagda/.git" ]; then
    ILMARINEN_DAGDA_REPOSITORY=$top/../dagda
  else
    ILMARINEN_DAGDA_REPOSITORY=https://github.com/tomdionysus/dagda.git
  fi
fi

# Warnings are errors in every build but the sanitizers': instrumented, g++
# warns inside libstdc++ and Asio, not in Ilmarinen. The release and clang
# steps hold the warning gate.
configure() {
  dir="$1"
  shift
  cmake -S "$top" -B "$out/$dir" -G Ninja -DILMARINEN_BUILD_TESTING=ON -DILMARINEN_WARNINGS_AS_ERRORS=ON \
    -DILMARINEN_DANNAN_REPOSITORY="$ILMARINEN_DANNAN_REPOSITORY" -DILMARINEN_DAGDA_REPOSITORY="$ILMARINEN_DAGDA_REPOSITORY" "$@"
  cmake --build "$out/$dir" -j "$jobs"
}

# Fails unless the sanitizer build's libdannan and libdagda call the runtime: a
# gate that links an uninstrumented library checks only Ilmarinen.
instrumented() {
  for name in libdannan libdagda; do
    library=$(find "$out/$1" -name "$name.so.*" -type f | head -n 1)
    count=$(nm -D --undefined-only "$library" | grep -c "$2" || true)
    echo "$library: $count $2 symbols"
    [ "$count" -gt 0 ]
  done
}

# Fails if ilmarinend, or the libdannan or libdagda it loads, was compiled against any Boost
# but the stack's: Boost comes only through dannan::dannan, at Dannan's exact
# pin, and Debian's own copy under /usr/include must never be compiled in.
pinned_boost() {
  libraries=$(ldd "$out/$1/ilmarinend" | sed -n 's/^[[:space:]]*lib\(dannan\|dagda\)\.so[^ ]* => \(\/[^ ]*\).*/\2/p')
  # Both must resolve, or the check proves nothing.
  [ "$(echo "$libraries" | grep -c .)" -eq 2 ]
  for file in "$out/$1/ilmarinend" $libraries; do
    count=$(strings -a "$file" | grep -c '/usr/include/boost/' || true)
    echo "$file: $count paths under /usr/include/boost"
    [ "$count" -eq 0 ]
  done
}

# Fails if ilm, the command line for a user's own machine, loads Dagda: it
# needs only the libraries it calls, and its package depends on no store.
ilm_alone() {
  needed=$(readelf -d "$out/$1/ilm" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
  counted "libraries ilm loads" "$needed"
  echo "$needed"
  ! echo "$needed" | grep -q '^libdagda'
}

# Prints how many names the list $2 holds, and fails when it holds none: a step
# that read nothing, in a tree without its .git say, has proved nothing.
counted() {
  count=$(echo "$2" | grep -c . || true)
  echo "$1: $count"
  [ "$count" -gt 0 ]
}

case "$step" in
  pinned-boost)
    pinned_boost "${2:?the build directory under build-ci/}"
    ;;
  ilm-alone)
    ilm_alone "${2:?the build directory under build-ci/}"
    ;;
  check)
    cd "$top"
    sources=$(git ls-files '*.h' '*.cpp' '*.h.in')
    counted "files read for the header block" "$sources"
    missing=0
    for f in $sources; do
      if ! head -3 "$f" | grep -qx '// Ilmarinen - The Forge'; then
        echo "no header block: $f"
        missing=1
      fi
    done
    [ "$missing" = 0 ]
    # The CMake templates (*.h.in) are left out: clang-format splits their @VAR@ substitutions.
    sources=$(git ls-files '*.h' '*.cpp')
    counted "files read by clang-format" "$sources"
    echo "$sources" | xargs clang-format --dry-run -Werror
    ;;
  release)
    configure release -DCMAKE_BUILD_TYPE=Release -DILMARINEN_SYSTEM_DEPENDENCIES=ON
    pinned_boost release
    ilm_alone release
    "$out/release/ilmarinen_tests"
    ;;
  clang)
    CXX=clang++ configure clang -DCMAKE_BUILD_TYPE=Release -DILMARINEN_SYSTEM_DEPENDENCIES=ON
    pinned_boost clang
    ilm_alone clang
    "$out/clang/ilmarinen_tests"
    ;;
  asan)
    # DANNAN_SANITIZE instruments Ilmarinen, Dannan and Dagda alike; the check
    # proves it before the suite runs.
    configure asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DILMARINEN_WARNINGS_AS_ERRORS=OFF -DDANNAN_SANITIZE=address
    instrumented asan __asan_
    ASAN_OPTIONS=detect_stack_use_after_return=1 UBSAN_OPTIONS=print_stacktrace=1 "$out/asan/ilmarinen_tests"
    ;;
  tsan)
    configure tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DILMARINEN_WARNINGS_AS_ERRORS=OFF -DDANNAN_SANITIZE=thread
    instrumented tsan __tsan_
    suppressions=$(cat "$out/tsan/tsan-suppressions.path")
    options="halt_on_error=1 second_deadlock_stack=1 suppressions=$suppressions"
    # One test runs in a process of its own with the lock-order detector off and
    # race detection on. Its repository of more than 4096 packs has Dagda hold
    # every one of an object lock's 64 stripes and one lock more, and the
    # detector tracks at most 64 locks held by a thread
    # (sanitizer_deadlock_detector.h:67): past that it hangs in its own check.
    # Dagda's own gate has run two of its cases so since its 0.1.3. Every other
    # test runs with the detector on.
    alone=ServeTest.ARepositoryOfMoreThan4096PacksIsListedAndCloned
    # A filter that names no test passes, so the name is looked up first.
    counted "tests run with the lock-order detector off" "$("$out/tsan/ilmarinen_tests" --gtest_filter="$alone" --gtest_list_tests | grep '^  ')"
    TSAN_OPTIONS="$options detect_deadlocks=0" "$out/tsan/ilmarinen_tests" --gtest_filter="$alone"
    TSAN_OPTIONS="$options" "$out/tsan/ilmarinen_tests" --gtest_filter="-$alone"
    ;;
  coverage)
    configure coverage -DCMAKE_BUILD_TYPE=Debug -DILMARINEN_SYSTEM_DEPENDENCIES=ON -DCMAKE_CXX_FLAGS=--coverage -DCMAKE_EXE_LINKER_FLAGS=--coverage -DCMAKE_SHARED_LINKER_FLAGS=--coverage
    find "$out/coverage" -name '*.gcda' -delete
    (cd "$out/coverage" && ./ilmarinen_tests)
    ignore=inconsistent,inconsistent,mismatch,negative,unused
    lcov --quiet --capture --directory "$out/coverage" --ignore-errors "$ignore" --output-file "$out/all.info"
    lcov --quiet --extract "$out/all.info" "$top/ilmarinen/*" --ignore-errors "$ignore" --output-file "$out/library.info"
    lcov --quiet --remove "$out/library.info" "$top/ilmarinen/test/*" --ignore-errors "$ignore" --output-file "$out/coverage.info"
    rm "$out/all.info" "$out/library.info"
    lcov --summary "$out/coverage.info" --ignore-errors "$ignore"
    ;;
  fuzz)
    CXX=clang++ configure fuzz -DCMAKE_BUILD_TYPE=RelWithDebInfo -DILMARINEN_BUILD_TESTING=OFF -DILMARINEN_BUILD_FUZZING=ON \
      -DILMARINEN_WARNINGS_AS_ERRORS=OFF -DDANNAN_SANITIZE=address
    mkdir -p "$out/fuzz/findings"
    targets=$(sed -n 's/^set(ILMARINEN_FUZZ_TARGETS \(.*\))/\1/p' "$top/CMakeLists.txt")
    counted "fuzz targets" "$targets"
    # The targets side by side, one process each and at most $jobs at once:
    # libFuzzer's -fork mode leaks in its own driver, which would hide a leak
    # in Ilmarinen's code.
    pids=""
    running=0
    failed=0
    for target in $targets; do
      mkdir -p "$out/fuzz/corpus/$target"
      "$out/fuzz/ilmarinen_fuzz_$target" -max_total_time="${ILMARINEN_FUZZ_SECONDS:-60}" -max_len=65536 -timeout=10 \
        -artifact_prefix="$out/fuzz/findings/$target-" "$out/fuzz/corpus/$target" > "$out/fuzz/$target.log" 2>&1 &
      pids="$pids $!"
      running=$((running + 1))
      if [ "$running" -ge "$jobs" ]; then
        for pid in $pids; do
          wait "$pid" || failed=1
        done
        pids=""
        running=0
      fi
    done
    for pid in $pids; do
      wait "$pid" || failed=1
    done
    for target in $targets; do
      echo "== $target"
      tail -n 3 "$out/fuzz/$target.log"
    done
    if [ "$failed" != 0 ]; then
      grep -h -A 30 '^==[0-9]*==ERROR\|deadly signal\|uncaught exception' "$out"/fuzz/*.log || true
      exit 1
    fi
    ;;
  admin)
    # The contract test (admin/test/contract.test.ts) runs the admin's client against a real
    # ilmarinend: the release build's, made here first if the release step has not.
    cmake -S "$top" -B "$out/release" -G Ninja -DCMAKE_BUILD_TYPE=Release -DILMARINEN_SYSTEM_DEPENDENCIES=ON \
      -DILMARINEN_BUILD_TESTING=ON -DILMARINEN_WARNINGS_AS_ERRORS=ON \
      -DILMARINEN_DANNAN_REPOSITORY="$ILMARINEN_DANNAN_REPOSITORY" -DILMARINEN_DAGDA_REPOSITORY="$ILMARINEN_DAGDA_REPOSITORY"
    cmake --build "$out/release" -j "$jobs" --target ilmarinend
    export ILMARINEND="$out/release/ilmarinend"
    cd "$top/admin"
    npm ci
    npm run typecheck
    npm run build
    npx playwright install chromium
    npm test
    ;;
  *)
    echo "usage: tools/ci.sh check|release|clang|asan|tsan|coverage|fuzz|admin|ilm-alone <dir>" >&2
    exit 2
    ;;
esac
