# Contributing to Ilmarinen

Everyone taking part in Ilmarinen follows the
[Code of Conduct](CODE_OF_CONDUCT.md).

## Read first

`TODO/ACTIVE.md` is the plan and `TODO/COMPLETED.md` is the record. Ilmarinen
is a distributed git server, a hosted system on a stack with one set of
conventions: Dannan the network layer (`../dannan`), Dagda the store
(`../dagda`) and Lugh the directory (`../lugh`). Hosted systems use Dannan as
their network layer and Dagda for what they persist, and no code is duplicated
between the projects. Ilmarinen links Dannan and Dagda; an optional Lugh plugin
may sign people on through Lugh, and Ilmarinen builds without it. The
specification it is built from is `TODO/2026-11-28-concept.md`.

`../dannan/CONTRIBUTING.md` is the reference text for the conventions the
projects share. This file follows it in everything but the project's name,
its "Read first", how it is built and tested, and what Dannan alone has.

Every change is checked against the stack's premise: no node is special;
Ilmarinen replicates and persists nothing itself, which is Dagda's; membership
and placement are Dannan's; nothing stands in for a primitive that has not
shipped; nothing acknowledges a guarantee it does not have. A change that
cannot be made that way yet is not made yet.

The four laws and five disciplines (`docs/principles-and-laws.md`, stated
for a git server, with the numbers every project in the stack cites them
by) govern every change here, cited by number. A change that
touches scheduling, admission, priority, retry or recovery says which law it
serves and which discipline it follows.

## Branches

- `main` is the last stable state. Nothing is committed to it directly; stable
  states reach it by merging `develop`.
- `develop` is where work happens.
- Work that needs isolation branches off `develop` as `feature/<short-name>` and
  merges back into `develop`.

## Tags and releases

- Tags are exactly `x.y.z` semver: annotated, no `v` prefix, no suffix, cut from
  `main`.
- The tag, the CMake `project(... VERSION ...)` and `ilmarinend --version` are
  the same number.

## Commits

- Subjects are short imperative prose, under 72 characters. No emoji, no ticket
  prefixes.
- Keep unrelated changes in separate commits: a move, a rename, a fix and a feature
  are four commits. A commit that moves files does not change their content.
- A commit message ends with its last line of prose. No tool attribution trailers.

## Building and testing

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DILMARINEN_BUILD_TESTING=ON \
  -DILMARINEN_WARNINGS_AS_ERRORS=ON
cmake --build build -j8
./build/ilmarinen_tests
```

Dannan and Dagda are fetched into the build tree at the tags pinned in
`CMakeLists.txt` (`ILMARINEN_DANNAN_TAG`, `ILMARINEN_DAGDA_TAG`), from the
checkouts at `../dannan` and `../dagda` or from the repositories
`-DILMARINEN_DANNAN_REPOSITORY` and `-DILMARINEN_DAGDA_REPOSITORY` name, each a
path or a URL. Building Ilmarinen never touches the sibling checkouts.
`-DILMARINEN_SYSTEM_DEPENDENCIES=ON` builds against the installed packages
instead and defines the install rules.

Run the test binary rather than `ctest`. `tools/ci.sh <step>` is one CI step
on Debian 13, as the nodes have it: `check` (the header block and the
format), `release`, `clang`, `asan`, `tsan` (both with Dannan and Dagda
instrumented through `DANNAN_SANITIZE`), `coverage`, `fuzz` (each libFuzzer
target of `ilmarinen/fuzz/`, with clang, for `ILMARINEN_FUZZ_SECONDS`) and
`admin` (the frontend's typecheck and build). Ilmarinen exports no library,
so there is no `package` step. Every parser of untrusted bytes has a fuzz
target, listed in `ILMARINEN_FUZZ_TARGETS` and smoked by `ilmarinen_tests`
on every run. Hosted CI (`.github/workflows/ci.yml`) runs each on a push to `main` or
`develop` and on a pull request, never for a change to markdown alone, with
release and ASan on x86-64 and on arm64, and a build and test on macOS; a
newer push cancels the run it supersedes. CodeQL analyses each push to `main`
and once a week.

The project's own sessions build and test on the shared build servers only,
never on the workstation: claim cores on the board, run `tools/ci.sh <step>`
with `ILMARINEN_CI_JOBS` no more than the cores claimed, under `nice 19`, and
release the claim when the job ends. Hosted CI runs the suite under ASan and
UBSan on each push to `develop` and `main`; on the build servers sanitizers run
at the release gate, or to hunt a bug that cannot be pinned any other way, and
TSan runs nowhere else. What hosted CI cannot
reach (a cluster of real machines serving the real git client) is a gate run
by hand.

Write tests from the design, git's protocol documents and the laws, not from
the current behaviour. A test is never deleted.

## The admin frontend

`admin/` is `ilmarinen-admin`: Ilmarinen's administration screens over
`ilmarinend`'s REST API, on the stack's component library `tir-admin-ui`,
taken at a tag. One route table (`app/screens.tsx`) has two roots: the page of
its own (`app/main.tsx`), and the plugin (`app/plugin.tsx`) that Tir Admin's
console loads. React Router is used as a library, not as a framework.

```
cd admin
npm ci
npm run typecheck
npm run build                     # build/page, and build/plugin with its manifest
npx playwright install chromium   # once
npm test                          # the built files, in Chromium
```

The build runs on Node.js 20.19 and later; the tests need 22.12 or later.
Move the library to another tag with `npm install --save-exact
github:tomdionysus/tir-admin-ui#<tag>`: after an edit of `package.json` alone
npm keeps the old commit and does not say so.

`npm run dev` serves it for development; `ILMARINEN_URL` names a running
node to forward `/api` to.

## Dependencies

Dannan, Dagda, Boost (Asio) and OpenSSL 3, plus GoogleTest for the test
build. yaml-cpp comes with Dannan, whose settings reader `ilmarinend` uses.
The frontend's are in `admin/package.json`. Prefer writing something by hand
over adding a library, and say so if a dependency really is the right call;
every added dependency is recorded in the README's install line.

## Layout

One layout for all the projects, as `../dannan/CONTRIBUTING.md` "Layout"
gives it, with `<p>` = `ilmarinen`: the library target `ilmarinen` in
`ilmarinen/`, public headers in `ilmarinen/include/ilmarinen/`, subsystems in
`ilmarinen/<subsystem>/`, interfaces in `ilmarinen/contract/`, tests in
`ilmarinen/test/` (one binary `ilmarinen_tests`, fixtures in
`ilmarinen/test/fixtures/`), fuzz targets in `ilmarinen/fuzz/`, tools in
`tools/` (`tools/ilmarinend.cpp` builds `ilmarinend`). No presets. Ilmarinen
adds `admin/`, the frontend.

## Shared code

What more than one project needs lives once, in the lowest project that
needs it, and the others link it. Ilmarinen links Dannan's crypto primitives,
durable files, byte codec, thread-safety contract, time sources, logging,
settings reader, listeners and connectors, Status surface, node-program
helper and test fixtures, and Dagda's objects, heads, claims, leases and
spaces. It writes none of its own. When Ilmarinen finds itself writing
something another project has, or needs, it asks that project's session
instead.

## Errors

An operation that could not happen throws (`std::invalid_argument` for a
caller's mistake, `std::runtime_error` or a named subclass for bytes or a
system that refused). An operation that happened returns its result, and one
that happened on more than one node returns its evidence (who answered, what
failed and why), never a bare boolean. A read that finds nothing succeeds
with an empty value.

## Style

- Formatting is `.clang-format` (Google base, 160 columns): run `clang-format -i`
  on the files you changed. Two-space indent, `#pragma once`, braces on the same
  line, headers `.h`.
- `snake_case` for functions, methods, variables and files; `PascalCase` for
  types; private and protected members prefixed with `_`. Namespaces are
  `ilmarinen::<subsystem>`.
- Every source file starts with the Ilmarinen header block (any source file has
  it; `tools/ci.sh check` checks it).
- No emoji anywhere.
- Dependency injection over globals; the only process global is the io context.
- Each component logs through its own scoped logger.
- Thread-safety annotations on every guarded member; contracts declare their waits
  and thread safety beside each operation.
- Comments are sparse and explain intent, not mechanics.

## Plan

`TODO/ACTIVE.md` is the plan and `TODO/COMPLETED.md` is the record. Move items
across as they land, with the gate counts.
