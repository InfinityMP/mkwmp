#!/bin/sh
# Manual release, run on the MacBook. Nothing is released by CI.
#
#   tools/release/release.sh draft    build the server (kept on this Mac for publish, not uploaded) and create the
#                                     DRAFT release v<version>
#   (Windows then builds the MKWMP mod for mkw-recomp (native/: the plugin, voice chat, the camera, the updater) and
#   uploads it to the draft as one working file (tools/release/windows.ps1 has the detail):
#      tools/release/windows.ps1 -Zig <zig.exe>
#   -> mkwmp-mod-build.zip)
#   tools/release/release.sh publish  download the working file, build the two zips (make_zips.py), write and sign
#                                     SHA256SUMS over them, upload, delete the working file, check that the release
#                                     holds exactly its four assets, publish (a test version, -rc.N, as a GitHub
#                                     PRERELEASE that is never "Latest": see "Test versions" below)
#   tools/release/release.sh publish --dry-run
#                                     the same up to the upload, nothing uploaded, deleted or published: lists the
#                                     assets the release would have
#
# The release, from 1.7.0, is exactly four assets (the MKWMP launcher was retired in 1.6.5 and is no longer built):
#   mkwmp-mod-<version>.zip           the mod for mkw-recomp's mods/ folder (docs/MKW-RECOMP.md), what players install
#                                     and what the mod's own updater takes
#   mkwmp-server-<version>.zip        the server: server (Linux, static), server.exe (Windows)
#   SHA256SUMS, SHA256SUMS.sig        the two zips' hashes, "# mkwmp <version>", signed with the release key
#
# <version> is VERSION's (the repository's root); the tag is v<version>. rust/Cargo.toml's version follows it when the
# server changed, set before draft.
#
# Test versions (the mod's alpha update channel; tools/release/README.md): a version X.Y.Z-rc.N, and no other
# -suffix, is cut with the same three steps as a GitHub prerelease, never "Latest", under the tag
# alpha-v<version> (alpha-v1.7.1-rc.1). The mod's updater reads both forms, by its channel.
#
# Env: MKWMP_RELEASE_KEY = path of the release signing seed (never in the repo).
set -eu
cd "$(dirname "$0")/../.."
export PATH="$HOME/.rustup/toolchains/stable-aarch64-apple-darwin/bin:$HOME/.cargo/bin:$PATH"
version="$(tr -d ' \t\r\n' < VERSION)"
[ -n "$version" ] || { echo "no version in VERSION" >&2; exit 1; }
# A stable release: v<version>, "Latest". A test version (-rc.N): alpha-v<version>, a prerelease, never "Latest".
if printf '%s\n' "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$'; then
  tag="v$version"; pre="--latest"
elif printf '%s\n' "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+-rc\.(0|[1-9][0-9]*)$'; then
  tag="alpha-v$version"; pre="--prerelease --latest=false"
else
  echo "version $version: a release is X.Y.Z, a test version X.Y.Z-rc.N (VERSION)" >&2; exit 1
fi
out="rust/target/release-assets/$tag"
zips="mkwmp-server-$version.zip mkwmp-mod-$version.zip"
# Everything the published release holds, sorted as `sort` sorts it.
want="$(printf '%s\n' $zips SHA256SUMS SHA256SUMS.sig | sort)"
# Uploaded by Windows for make_zips.py only: deleted before publishing, so never an asset nor in SHA256SUMS.
work="mkwmp-mod-build.zip"

case "${1:-}" in
draft)
  mkdir -p "$out/server"
  # The server (bin `server` of the crate mkwmp): static on Linux. Left in $out/server for publish.
  cargo zigbuild --release --manifest-path rust/Cargo.toml -p mkwmp --target x86_64-pc-windows-gnu
  cargo zigbuild --release --manifest-path rust/Cargo.toml -p mkwmp --target x86_64-unknown-linux-musl
  cp rust/target/x86_64-pc-windows-gnu/release/server.exe "$out/server/server.exe"
  cp rust/target/x86_64-unknown-linux-musl/release/server "$out/server/server"
  # The release's notes: only this version's section, the top of notes.md up to its first "---" (the older
  # versions' sections below it stay in the file, never in the release).
  awk '/^---[[:space:]]*$/ { exit } { print }' tools/release/notes.md > "$out/notes.md"
  grep -q "mkwmp $version" "$out/notes.md" || { echo "tools/release/notes.md: the top section is not mkwmp $version" >&2; exit 1; }
  # A draft is private and creates no tag; publishing tags the commit below.
  gh release view "$tag" >/dev/null 2>&1 || gh release create "$tag" --draft $pre \
    --target "$(git rev-parse HEAD)" --title "mkwmp $version" --notes-file "$out/notes.md"
  echo "draft $tag ready, servers in $out/server; Windows runs tools/release/windows.ps1 next (the working file $work)"
  ;;
publish)
  dry=""
  [ "${2:-}" = "--dry-run" ] && dry=1
  : "${MKWMP_RELEASE_KEY:?set MKWMP_RELEASE_KEY to the release seed file}"
  for b in server server.exe; do
    [ -f "$out/server/$b" ] || { echo "no $out/server/$b: run release.sh draft on this Mac first" >&2; exit 1; }
  done
  rm -rf "$out/dl" && mkdir -p "$out/dl"
  # A draft has no tag yet, so `gh release download <tag>` can't find it: fetch by asset id.
  rel="$(gh api "repos/{owner}/{repo}/releases" --jq ".[] | select(.tag_name == \"$tag\") | .id" | head -1)"
  [ -n "$rel" ] || { echo "no release $tag (release.sh draft makes it)" >&2; exit 1; }
  id="$(gh api "repos/{owner}/{repo}/releases/$rel/assets" --jq ".[] | select(.name == \"$work\") | .id")"
  [ -n "$id" ] || { echo "missing the working file $work (tools/release/windows.ps1 uploads it)" >&2; exit 1; }
  gh api -H "Accept: application/octet-stream" "repos/{owner}/{repo}/releases/assets/$id" > "$out/dl/$work"
  cp "$out/server/server" "$out/server/server.exe" "$out/dl/"
  python3 tools/release/make_zips.py "$version" "$out/dl"
  (cd "$out/dl" && python3 "$OLDPWD/tools/release/sign_sums.py" "$version" "$MKWMP_RELEASE_KEY" $zips)
  if [ -n "$dry" ]; then
    echo "dry run: nothing uploaded; the release $tag would hold:"
    (cd "$out/dl" && ls -l $zips SHA256SUMS SHA256SUMS.sig)
    exit 0
  fi
  (cd "$out/dl" && gh release upload "$tag" --clobber $zips SHA256SUMS SHA256SUMS.sig)
  # Exactly the four assets besides the working file, or not published (an asset an older draft left).
  have="$(gh api "repos/{owner}/{repo}/releases/$rel/assets" --jq '.[].name' | grep -vx "$work" | sort)"
  if [ "$have" != "$want" ]; then
    printf 'the draft %s holds:\n%s\nnot the four assets:\n%s\ndelete the others, then run publish again\n' "$tag" "$have" "$want" >&2
    exit 1
  fi
  gh api -X DELETE "repos/{owner}/{repo}/releases/assets/$id"
  gh release edit "$tag" --draft=false $pre
  # A test version must never be what "Latest" (deploy-mkwmp-server.sh, README's download links) points at.
  case "$tag" in alpha-*)
    latest="$(gh api "repos/{owner}/{repo}/releases/latest" --jq .tag_name 2>/dev/null || true)"
    [ "$latest" != "$tag" ] || { echo "$tag is marked Latest: fix it now (gh release edit $tag --prerelease --latest=false)" >&2; exit 1; }
    ;;
  esac
  echo "published $tag"
  ;;
*)
  sed -n '2,31p' "$0"; exit 2 ;;
esac
