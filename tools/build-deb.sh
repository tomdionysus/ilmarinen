#!/bin/sh
#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# Builds the Debian packages (ilmarinen, the node; ilm, the command line; and
# their debug symbols) on Debian trixie
# from a git checkout, natively for the machine's architecture, against the
# installed libdannan-dev and libdagda-dev. The packages are written to
# build-deb/.
#
#   sudo apt install dpkg-dev && sudo apt build-dep ./
#   tools/build-deb.sh [--stage <incoming>] [dpkg-buildpackage options]
#
# The version comes from `git describe`: the tag 0.1.0 gives 0.1.0, and a build
# three commits later 0.1.0+git3.gabc1234, which sorts after 0.1.0 and before
# 0.1.1; where no tag is reachable (develop), the tree's version and the
# commit, 0.1.0+git.gabc1234. Uncommitted changes add .dirty.
# DEB_BUILD_OPTIONS=nocheck skips the tests. As Lir's tools/build-deb.sh has it.
#
# A package published to the apt repository is a release (the stack's rule):
# a build is one only when HEAD is exactly at an x.y.z tag reachable from main,
# the tree is clean, and the tag is the version CMakeLists.txt says. Anything
# else is a snapshot, for testing and direct deployment only; it says so, and
# --stage (which copies the packages into <incoming>/ilmarinen) refuses it.

set -eu

top=$(git rev-parse --show-toplevel)
cd "$top"

stage=
if [ "${1:-}" = --stage ]; then
  [ $# -ge 2 ] || { echo "build-deb.sh: --stage needs the incoming directory" >&2; exit 2; }
  stage=$2
  shift 2
fi

project=$(sed -nE 's/^project\(ilmarinen VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' CMakeLists.txt)

if describe=$(git describe --tags --match '[0-9]*.[0-9]*.[0-9]*' --dirty 2>/dev/null); then
  version=$(echo "$describe" | sed -E 's/-([0-9]+)-g([0-9a-f]+)/+git\1.g\2/; s/-dirty$/.dirty/')
else
  describe=$(git describe --always --dirty)
  version="$project+git.g$(echo "$describe" | sed -E 's/-dirty$/.dirty/')"
fi
# A build of a tag is a release, and has to be the version the tree says.
case "$version" in
  *+git*) ;;
  "$project" | "$project".dirty) ;;
  *)
    echo "build-deb.sh: the tag says $describe and CMakeLists.txt says $project" >&2
    exit 1
    ;;
esac

# A release: an exact x.y.z tag, on main, a clean tree.
kind=snapshot
if tag=$(git describe --tags --exact-match --match '[0-9]*.[0-9]*.[0-9]*' HEAD 2>/dev/null) &&
  echo "$tag" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$' && [ "$version" = "$tag" ] &&
  [ -z "$(git status --porcelain)" ]; then
  main=$(git rev-parse --verify -q origin/main || git rev-parse --verify -q main || true)
  if [ -n "$main" ] && git merge-base --is-ancestor HEAD "$main"; then kind=release; fi
fi
if [ -n "$stage" ] && [ "$kind" != release ]; then
  echo "build-deb.sh: refusing to stage $version: only a clean build of an x.y.z tag on main is a release" >&2
  exit 1
fi
echo "build-deb.sh: building $version, a $kind"

# One job per CPU unless the caller says otherwise: on a shared build node, say
# parallel=<the cores claimed>.
case " ${DEB_BUILD_OPTIONS:-} " in
  *" parallel="*) ;;
  *) export DEB_BUILD_OPTIONS="${DEB_BUILD_OPTIONS:+$DEB_BUILD_OPTIONS }parallel=$(nproc)" ;;
esac

cat >debian/changelog <<END
ilmarinen ($version) trixie; urgency=medium

  * Built from $describe ($kind$( [ "$kind" = snapshot ] && echo ', not a release: never published')).

 -- tomdionysus <tomdionysus@users.noreply.github.com>  $(date -R)
END

dpkg-buildpackage -us -uc -b "$@"

mkdir -p build-deb
for f in ../ilmarinen_"$version"_*.deb ../ilmarinen-dbgsym_"$version"_*.deb ../ilm_"$version"_*.deb ../ilm-dbgsym_"$version"_*.deb \
  ../ilmarinen_"$version"_*.buildinfo ../ilmarinen_"$version"_*.changes; do
  if [ -e "$f" ]; then mv "$f" build-deb/; fi
done

# ilm is for a user's own machine, not a node: its package depends on no store.
set -- build-deb/ilm_"$version"_*.deb
[ -e "$1" ] || { echo "build-deb.sh: no ilm package was built" >&2; exit 1; }
depends=$(dpkg-deb -f "$1" Depends)
echo "build-deb.sh: ilm depends on: $depends"
case "$depends" in
  *dagda*)
    echo "build-deb.sh: ilm's package depends on Dagda" >&2
    exit 1
    ;;
esac
ls -l build-deb/*"$version"*
if [ -n "$stage" ]; then
  mkdir -p "$stage/ilmarinen"
  cp build-deb/*"$version"* "$stage/ilmarinen/"
  echo "build-deb.sh: staged release $version in $stage/ilmarinen"
elif [ "$kind" = snapshot ]; then
  echo "build-deb.sh: $version is a SNAPSHOT: for testing and direct deployment only, never the apt repository"
fi
