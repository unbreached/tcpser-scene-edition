#!/bin/sh
# Build the selected Git revision in isolation. No installed files are touched.
# Run from the source repository with: sh tools/package.sh [v1.6.0]
set -eu
cd "$(dirname "$0")/.."
rev=$(git rev-parse --verify "${1:-HEAD}^{tree}")
work=$(mktemp -d "${TMPDIR:-/tmp}/tcpser-dist.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
export COPYFILE_DISABLE=1
mkdir "$work/src"
git archive --format=tar -o "$work/tree.tar" "$rev"
tar -xf "$work/tree.tar" -C "$work/src"
make -C "$work/src" DEF=-g0 check-docs
version=$("$work/src/tcpser" version | awk 'NR == 1 {print $2}')
test -n "$version"
name=tcpser-scene-edition-$version
os=$(uname -s | tr '[:upper:]' '[:lower:]')
if [ "$os" = darwin ]; then os=macos; fi
bundle=$name-$os-$(uname -m)
mkdir -p dist
out=dist/$version
if [ -e "$out" ]; then
  echo "Output already exists at $out" >&2
  exit 1
fi
mkdir "$work/out"
git archive --format=tar.gz --prefix="$name/" -o "$work/out/$name-source.tar.gz" "$rev"
(
  cd "$work/src"
  mkdir "../$bundle"
  cp -R tcpser CHANGES LICENSE README.md data docs man samples c64 "../$bundle/"
  cp samples/loopback.conf "../$bundle/tcpser.conf"
  cd "../$bundle"
  ./tcpser check --config tcpser.conf
  cd ..
  tar -czf "out/$bundle.tar.gz" "$bundle"
  cd out
  if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 ./*.tar.gz > SHA256SUMS
  else
    sha256sum ./*.tar.gz > SHA256SUMS
  fi
)
mv "$work/out" "$out"
echo "Created $out"
