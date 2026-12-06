# Ilmarinen - The Forge

[![CI](https://github.com/tomdionysus/ilmarinen/actions/workflows/ci.yml/badge.svg)](https://github.com/tomdionysus/ilmarinen/actions/workflows/ci.yml)
[![codecov](https://codecov.io/gh/tomdionysus/ilmarinen/graph/badge.svg)](https://codecov.io/gh/tomdionysus/ilmarinen)
[![CodeQL](https://github.com/tomdionysus/ilmarinen/actions/workflows/codeql.yml/badge.svg)](https://github.com/tomdionysus/ilmarinen/actions/workflows/codeql.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

Ilmarinen is a distributed git server: a cluster of trusted machines that the
standard git client sees as one server. Clone from any node, push to any
node, and the cluster holds the repositories with no leader and no node whose
loss stops it. It is built on
[Dannan](https://github.com/tomdionysus/dannan), the distributed system and
network layer, and [Dagda](https://github.com/tomdionysus/dagda), the store,
which holds the repositories and Ilmarinen's configuration alike.

It has two components:

- `ilmarinend`, the daemon, one on every node;
- `ilmarinen-admin` (`admin/`), a React administration interface over the
  daemon's REST API.

## Status

**Ilmarinen does not serve git yet.** `ilmarinend` starts as a node of a
Dannan cluster and serves nothing, and the admin frontend is an empty app.
What exists is the git object model and the wire protocol's parsers and
encoders, tested and fuzzed, with nothing yet joining them to storage or a
listener. Progress is tracked in [`TODO/ACTIVE.md`](TODO/ACTIVE.md).

What it is being built to do:

- users and repositories as GitHub and GitLab have them;
- users identified by their SSH keys;
- private and public repositories;
- a web administration interface, every function of which is also a RESTful
  API.

## Building from source

On Linux (Debian trixie), with g++ or clang++, CMake, Ninja, OpenSSL, yaml-cpp,
GoogleTest and the stack's Boost, `dannan-boost1.92-dev` (Boost 1.92.0 exactly,
under `/opt/dannan/boost-1.92.0`, which Dannan finds; Ilmarinen takes Boost only
through Dannan):

```sh
sudo apt install g++ cmake ninja-build git dannan-boost1.92-dev libssl-dev zlib1g-dev libyaml-cpp-dev libgtest-dev
cmake -S . -B build -G Ninja -DILMARINEN_BUILD_TESTING=ON
cmake --build build
./build/ilmarinen_tests
./build/ilmarinend --version
```

Dannan and Dagda are fetched at their pinned tags
(`-DILMARINEN_DANNAN_REPOSITORY` and `-DILMARINEN_DAGDA_REPOSITORY` name
where from); `-DILMARINEN_SYSTEM_DEPENDENCIES=ON` uses the installed packages
instead and adds the install rules. `tools/ci.sh <step>` runs each CI step,
sanitizers included.

The admin frontend needs Node.js 20 or later, and Lugh's `@lugh/admin-ui`,
fetched at its pinned tag (from `../lugh` when there is one):

```sh
tools/fetch-admin-ui.sh
cd admin
npm ci
npm run build
```

## Build options

| Option | Default | Meaning |
|---|---|---|
| `ILMARINEN_BUILD_TESTING` | `OFF` | Build `ilmarinen_tests` (GoogleTest) |
| `ILMARINEN_WARNINGS_AS_ERRORS` | `OFF` | Treat compiler warnings as errors |
| `ILMARINEN_BUILD_FUZZING` | `OFF` | Build each fuzz target as a libFuzzer binary, with clang |
| `ILMARINEN_SYSTEM_DEPENDENCIES` | `OFF` | Build against the installed Dannan and Dagda and define the install rules |
| `DANNAN_SANITIZE` | empty | `address` (ASan with UBSan) or `thread` (TSan), for every target, Dannan and Dagda included |

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md); everyone taking part follows the
[Code of Conduct](CODE_OF_CONDUCT.md). The laws every change is held to are
in [`docs/principles-and-laws.md`](docs/principles-and-laws.md).

## License

GPLv3; see [LICENSE](LICENSE).
