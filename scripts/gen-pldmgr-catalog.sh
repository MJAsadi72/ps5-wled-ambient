#!/usr/bin/env bash
# Writes a PS5 Payload Manager custom-source catalog (payloads.json) for one
# release of this repo to stdout. See the schema:
#   https://github.com/itsPLK/ps5-payload-manager/blob/main/CUSTOM_REPOSITORIES.md
#
#   scripts/gen-pldmgr-catalog.sh <tag> <sha256-of-release-elf>
#
# The tag must match VERSION in the Makefile (the release workflow checks this
# before building). RELEASE_DATE overrides the last_update date (YYYY-MM-DD).
set -euo pipefail

TAG="${1:?usage: gen-pldmgr-catalog.sh <tag> <sha256>}"
SHA256="${2:?usage: gen-pldmgr-catalog.sh <tag> <sha256>}"
if [[ ! "$TAG" =~ ^v[0-9] ]]; then
  echo "tag must look like vX.Y.Z, got '$TAG'" >&2
  exit 2
fi
if [[ ! "$SHA256" =~ ^[0-9a-f]{64}$ ]]; then
  echo "sha256 must be 64 hex characters, got '$SHA256'" >&2
  exit 2
fi

REPO="MJAsadi72/ps5-wled-ambient"
REPO_URL="https://github.com/$REPO"
VERSION="${TAG#v}"
DATE="${RELEASE_DATE:-$(date -u +%F)}"

cat <<EOF
{
  "name": "PS5 WLED Ambient",
  "payloads": [
    {
      "id": "wledambient",
      "name": "WledAmbient",
      "filename": "WledAmbient-${VERSION}-ps5.elf",
      "url": "${REPO_URL}/releases/download/${TAG}/WledAmbient-${VERSION}-ps5.elf",
      "description": "Console-only ambilight for jailbroken PS5s: captures the screen and streams the edge colours to WLED over DDP. Built-in Web UI on port 8240; needs a WLED device on the LAN.",
      "version": "${VERSION}",
      "last_update": "${DATE}",
      "category": "Utilities & Tools",
      "checksum": "${SHA256}",
      "author": "MJAsadi72",
      "source": "${REPO_URL}",
      "details_url": "https://raw.githubusercontent.com/${REPO}/${TAG}/README.md"
    }
  ]
}
EOF
