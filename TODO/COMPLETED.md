# Ilmarinen - Completed Work

The record, newest first.

## 2026-11-29: step 0, the skeleton

Set up from the specification (`2026-11-28-concept.md`) and
`/Users/tom/devroot/CLAUDE-STYLE-2026.md`, with Lir as the sibling copied
from and Lugh for the fetch of Dagda and the frontend's toolchain.

What exists:

- The rules: `CLAUDE.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `LICENSE`
  (GPLv3), `.clang-format` (the stack dialect), `.gitignore`.
- The plan: `ACTIVE.md`, this file, and the specification moved here from
  `docs/concept.md` (`docs/` holds current facts only).
- `docs/principles-and-laws.md`, the copy Dannan, Dagda and Lir carry.
- The build: `CMakeLists.txt` (0.1.0; Dannan `0.12.1` and Dagda `0.4.0`
  fetched at their tags, Dannan with `OVERRIDE_FIND_PACKAGE` so Dagda's
  `find_package(dannan)` takes it; `ILMARINEN_BUILD_TESTING`,
  `ILMARINEN_WARNINGS_AS_ERRORS`, `ILMARINEN_SYSTEM_DEPENDENCIES`,
  `DANNAN_SANITIZE`), the static library `ilmarinen` (`ilmarinen/version.cpp`
  and the generated `ilmarinen/version.h`), and `ilmarinend`
  (`tools/ilmarinend.cpp`) on Dannan's node-program helper, serving nothing.
- The tests: `ilmarinen_tests`, three tests in two files
  (`version_test.cpp`: the library reports the headers' version, which is
  x.y.z; `tools_ilmarinend_test.cpp`: `ilmarinend --version` prints the
  project's number and exits 0).
- CI: `tools/ci.sh` (`check`, `release`, `clang`, `asan`, `tsan`,
  `coverage`, `admin`), `.github/workflows/ci.yml` and `codeql.yml`,
  `.github/dependabot.yml`, `codecov.yml`. No `package` step (no exported
  library) and no `fuzz` step yet (no parser yet).
- The frontend: `admin/`, an empty React Router single-page app (a home
  placeholder and a not-found screen), with `typecheck` and `build` scripts.
  No `package-lock.json` yet: it is written by the first `npm install`, on a
  build node.

Gate (a build node, 2026-11-29, Debian 13 arm64, 4 cores): `tools/ci.sh
release` 3 of 3, warnings as errors; `tools/ci.sh clang` 3 of 3, with
`-Wthread-safety`, no warnings; `npm install` then `tools/ci.sh admin`:
typecheck clean, build clean (the single-page app,
`build/client/index.html`). `tools/ci.sh check` was not run there: nothing
is tracked yet and it checks `git ls-files`. On the workstation
`clang-format --dry-run -Werror` is clean on the four C++ sources, the
header block is on every source, `sh -n tools/ci.sh` passes, and the YAML
and JSON files parse. `admin/package-lock.json` came from that
`npm install`.

Finding: `npm audit` reports 3 high severity vulnerabilities in
`react-router` and `@react-router/node` 7.13.2 (fixed after 7.14.1), the
version pinned from Lugh's dashboard. Waiting on Tom (`ACTIVE.md`).

Not committed: Tom has not asked for a commit. The branch is `develop`,
with no commits.

Handoff: the next step is the design (`ACTIVE.md`, step 1), which waits on
the questions under "Waiting on Tom".
