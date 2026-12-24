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

It has three components:

- `ilmarinend`, the daemon, one on every node;
- `ilm`, the command line, which works with a forge as `gh` does with GitHub
  ([`docs/ilm.md`](docs/ilm.md));
- `ilmarinen-admin` (`admin/`), a React administration interface over the
  daemon's REST API.

## Status

Version 0.1.0 serves git over smart HTTP (HTTPS) from every node of a
cluster: clone, fetch and push with the standard git client, over protocol
v2 and v0, with Git LFS. Users, personal access tokens and public and private
repositories are made through the REST API (`docs/api.md`), and the cluster
is installed from the Debian package behind HAProxy (`docs/install.md`). What
each release brings is in [`CHANGELOG.md`](CHANGELOG.md).

Not yet: SSH (users identified by their SSH keys), which comes in 0.2.0, and
the administration interface, which is a placeholder; then the forge's pull
requests and issues. Progress is tracked in
[`TODO/ACTIVE.md`](TODO/ACTIVE.md).

## Project map

[`LLMS.yaml`](LLMS.yaml) describes this project for people and for AI agents:
what it is, how to integrate with it, the standards it follows and where the
documentation is.

## Building from source

On Linux (Debian trixie), with g++ or clang++, CMake, Ninja, OpenSSL, yaml-cpp,
GoogleTest and the Tir stack's Boost, `dannan-boost1.92-dev` (Boost 1.92.0 exactly,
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
instead and adds the install rules. `tools/ci.sh <step>` runs each CI step:
`release`, `clang` and `coverage` against the installed `libdannan-dev` and
`libdagda-dev`, the sanitizers and fuzzing against sources instrumented alike.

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
