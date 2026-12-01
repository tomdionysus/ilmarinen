#!/bin/sh
#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# Fetches @lugh/admin-ui, the stack's admin UI shell, at Lugh's pinned tag into
# admin/vendor/lugh-admin-ui, where admin/package.json takes it by file path
# (Lugh's CHANGELOG, 0.7.0). It is source, compiled by the admin app's Vite;
# nothing of it is committed here. As CMake takes Dannan and Dagda, it comes
# from the sibling checkout when there is one, else from Lugh's public
# repository (ILMARINEN_LUGH_REPOSITORY to name another). The directory records
# the tag it holds: a moved pin fetches again, an unmoved one does nothing.

set -eu

tag=0.7.0

top=$(cd "$(dirname "$0")/.." && pwd)
vendor=$top/admin/vendor
dest=$vendor/lugh-admin-ui

if [ -f "$dest/.lugh-tag" ] && [ "$(cat "$dest/.lugh-tag")" = "$tag" ]; then
  exit 0
fi

repo=${ILMARINEN_LUGH_REPOSITORY:-}
if [ -z "$repo" ]; then
  if [ -d "$top/../lugh/.git" ]; then
    repo=file://$(cd "$top/../lugh" && pwd)
  else
    repo=https://github.com/tomdionysus/lugh.git
  fi
fi

mkdir -p "$vendor"
work=$(mktemp -d "$vendor/.fetch.XXXXXX")
trap 'rm -rf "$work"' EXIT
git -c advice.detachedHead=false clone --quiet --branch "$tag" "$repo" "$work/lugh"
rm -rf "$dest"
cp -R "$work/lugh/lugh/ui" "$dest"
echo "$tag" > "$dest/.lugh-tag"
echo "@lugh/admin-ui $tag from $repo"
