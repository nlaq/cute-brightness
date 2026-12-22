#!/bin/sh
# Builds cute-brightness-<version>.tar.gz in the repo root, with the
# top-level directory name the spec's %autosetup expects.
# Works with GNU tar (Linux, COPR) and bsdtar (macOS).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
ver=$(sed -n 's/^%global _version[[:space:]]*//p; s/^Version:[[:space:]]*//p' "$here/specs/cute-brightness.spec" | head -n1)
name=cute-brightness
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/$name-$ver"
tar -C "$here" -cf - --exclude=.git --exclude=.DS_Store --exclude='*.tar.gz' \
    --exclude='*.src.rpm' --exclude=make-tarball.sh --exclude=.copr-stage . | tar -C "$tmp/$name-$ver" -xf -
tar -C "$tmp" -czf "$tmp/$name-$ver.tar.gz" "$name-$ver"
mv "$tmp/$name-$ver.tar.gz" "$here/"
echo "$here/$name-$ver.tar.gz"
