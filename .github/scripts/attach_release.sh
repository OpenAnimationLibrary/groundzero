#!/usr/bin/env bash
# Shared by the two serialized publishers. Never run files from an archive.
set -euo pipefail
case "$PLATFORM" in
  windows) kind=Windows-x64.zip ;;
  macos) kind=macOS-arm64.dmg ;;
  *) echo "::error::Unknown release platform"; exit 1 ;;
esac
shopt -s nullglob dotglob
archives=(out/GroundZero-*-"$kind")
files=(out/*)
if [[ ${#archives[@]} != 1 || ${#files[@]} != 2 ]]; then
  echo "::error::Expected exactly one $kind archive and its SHA-256"
  exit 1
fi
archive=${archives[0]}
for file in "$archive" "$archive.sha256"; do
  if [[ ! -f "$file" || ! -s "$file" || -L "$file" ]]; then
    echo "::error::Missing or invalid $kind download"
    exit 1
  fi
done
# Compare both name and digest, so the sidecar cannot select another file.
(cd out && sha256sum -- "${archive#out/}" | cmp - "${archive#out/}.sha256")

# Retry idempotent requests only. In particular, do not create duplicate drafts.
retry() {
  local attempt status
  for attempt in 1 2 3; do
    "$@" && return 0
    status=$?
    if ((attempt < 3)); then sleep $((attempt * 20)); fi
  done
  return "$status"
}

alpha=false
if [[ "$RELEASE_TAG" =~ ^v[0-9]+\.[0-9]+\.[0-9]+-alpha\.[0-9]+$ ]]; then
  alpha=true
fi
# A pre-existing lightweight or annotated tag must resolve to the built commit.
refs=$(gh api "repos/$GH_REPO/git/matching-refs/tags/$RELEASE_TAG" --jq '.[].ref')
tag_exists=false
if grep -Fxq "refs/tags/$RELEASE_TAG" <<< "$refs"; then
  tag_exists=true
  target=$(gh api "repos/$GH_REPO/commits/refs/tags/$RELEASE_TAG" --jq .sha)
  if [[ "$target" != "$BUILD_SHA" ]]; then
    echo "::error::The release tag points to a different commit"
    exit 1
  fi
fi

# A second platform may finish first. Only resume automatic publication
# for a draft the workflow itself created for this exact source revision.
managed=false
if info=$(gh release view "$RELEASE_TAG" --json isDraft,targetCommitish,body \
    --jq '[.isDraft,.targetCommitish,((.body // "") | contains("<!-- groundzero-auto-alpha:v1 -->"))] | @tsv' 2>view-error.log); then
  IFS=$'\t' read -r draft target managed <<< "$info"
  if [[ "$draft" == true ]]; then
    if [[ "$target" != "$BUILD_SHA" ]]; then
      managed=false
      target=$(gh api "repos/$GH_REPO/commits/$target" --jq .sha)
      if [[ "$target" != "$BUILD_SHA" ]]; then
        echo "::error::The draft targets another commit"
        exit 1
      fi
    fi
    retry python3 .github/scripts/release_notes.py --tag "$RELEASE_TAG" \
      --target "$BUILD_SHA" --existing-only --output release-notes.md
    retry gh release edit "$RELEASE_TAG" --target "$BUILD_SHA" --notes-file release-notes.md
  elif [[ "$draft" != false || "$tag_exists" != true ]]; then
    echo "::error::Cannot verify the published release tag"
    exit 1
  fi
elif grep -q 'release not found' view-error.log; then
  {
    echo "GroundZero $RELEASE_TAG, built from commit $BUILD_SHA."
    echo
    echo "Download the archive for your system and its SHA-256 file below. The archives are unsigned."
    echo "Windows x64 uses a ZIP. Extract it into a new folder. Open **Windows > Screen Recorder** to record with consent."
    echo "The macOS disk image, when available, supports Apple silicon."
    echo
    if [[ "$alpha" == true ]]; then
      echo "**Alpha for testing.** Work on copies of scenes and levels. Older versions may not read new scene data."
      echo '<!-- groundzero-auto-alpha:v1 -->'
    fi
    echo "[Build]($GITHUB_SERVER_URL/$GITHUB_REPOSITORY/actions/runs/$BUILD_RUN)"
  } > release-notes.md
  retry python3 .github/scripts/release_notes.py --tag "$RELEASE_TAG" \
    --target "$BUILD_SHA" --intro-file release-notes.md --output release-notes.md
  gh release create "$RELEASE_TAG" --draft --latest=false --target "$BUILD_SHA" \
    --title "GroundZero $RELEASE_TAG" --notes-file release-notes.md
  draft=true
  managed=true
else
  cat view-error.log >&2
  exit 1
fi

if [[ "$draft" == true ]]; then
  retry gh release upload "$RELEASE_TAG" "$archive" "$archive.sha256" --clobber
  if [[ "$PLATFORM" == windows && "$alpha" == true && "$managed" == true ]]; then
    gh release edit "$RELEASE_TAG" --draft=false --prerelease --latest=false
  fi
else
  # Allow the other platform to add its pair. Never overwrite a public download.
  gh release upload "$RELEASE_TAG" "$archive" "$archive.sha256"
fi
echo "Release: $GITHUB_SERVER_URL/$GITHUB_REPOSITORY/releases/tag/$RELEASE_TAG" >> "$GITHUB_STEP_SUMMARY"
