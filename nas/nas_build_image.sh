#!/bin/sh
# Build the NAS image for the DXP2800 (amd64) with the web app of a release built in, and push it
# to the NAS's registry (plain HTTP) as latest and as the version. Usage: sh nas_build_image.sh [version]  (default: newest tag)
set -e
cd "$(dirname "$0")"
# Newest release tag overall (not the newest one in the checked-out branch's history);
# versionsort.suffix sorts 1.0.0-beta.3 before 1.0.0
git fetch --tags --quiet 2>/dev/null || true
VERSION=${1:-$(git -c versionsort.suffix=- tag --list 'v*' --sort=-v:refname | head -n 1 | sed 's/^v//')}
echo "web app: v$VERSION"

podman build \
  --platform linux/amd64 \
  --format docker \
  --build-arg JR_VERSION="$VERSION" \
  -t dxp2800.local:5000/justride-nas:latest \
  -t dxp2800.local:5000/justride-nas:"$VERSION" .

# latest for compose.yaml, the version to go back to. Podman's VM can lose its way to the NAS
# (macOS Local Network permission: "connection refused" while the Mac itself reaches it); then
# the Mac pushes the saved image with skopeo.
IMG=dxp2800.local:5000/justride-nas
if ! { podman push --tls-verify=false "$IMG:latest" && podman push --tls-verify=false "$IMG:$VERSION"; }; then
  command -v skopeo >/dev/null || { echo "push failed; install skopeo (brew install skopeo) to push from the Mac" >&2; exit 1; }
  TAR=$(mktemp -t justride-nas).tar
  trap 'rm -f "$TAR"' EXIT
  podman save --format docker-archive -o "$TAR" "$IMG:$VERSION"
  for t in "$VERSION" latest; do skopeo copy --dest-tls-verify=false "docker-archive:$TAR" "docker://$IMG:$t"; done
fi
