#!/bin/bash
# Builds the npm package in build/npm from a release's archives: npm/pack.sh VERSION ARCHIVES
set -euo pipefail

version=$1
archives=$(cd "$2" && pwd)
cd "$(dirname "$0")/.."
package=build/npm

rm -rf "$package"
mkdir -p "$package"/bin/{darwin,linux-x64,linux-arm64}
cp npm/{package.json,launch.js,README.md} LICENSE "$package"
unzip -p "$archives/txt-$version-macos-universal.zip" > "$package/bin/darwin/txt"
tar -xOzf "$archives/txt-$version-linux-x86_64.tar.gz" txt > "$package/bin/linux-x64/txt"
tar -xOzf "$archives/txt-$version-linux-arm64.tar.gz" txt > "$package/bin/linux-arm64/txt"
chmod +x "$package"/bin/*/txt "$package/launch.js"
cd "$package"
npm version "$version" --no-git-tag-version > /dev/null
