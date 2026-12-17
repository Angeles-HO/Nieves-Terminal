#!/usr/bin/env bash
set -euo pipefail

repository="Angeles-HO/Nieves-Terminal"
api_url="https://api.github.com/repos/$repository/releases/latest"
temporary=

cleanup() {
    if [[ -n $temporary ]]; then
        rm -rf -- "$temporary"
    fi
}
trap cleanup EXIT

if ! command -v curl >/dev/null 2>&1; then
    printf 'Error: curl is required.\n' >&2
    exit 1
fi

python3 - <<'PY' >/dev/null 2>&1
import json
PY

release_json=$(mktemp)
if ! curl -fsSL "$api_url" -o "$release_json"; then
    rm -f -- "$release_json"
    printf 'Could not retrieve the latest Nieves Terminal release.\n' >&2
    exit 1
fi

if ! command -v python3 >/dev/null 2>&1; then
    rm -f -- "$release_json"
    printf 'Error: python3 is required.\n' >&2
    exit 1
fi

readarray -t release < <(python3 - "$release_json" <<'PY'
import json
import sys

with open(sys.argv[1], "r", encoding="utf-8") as stream:
    release = json.load(stream)
print(release.get("tag_name", ""))
for asset in release.get("assets", []):
    name = asset.get("name", "")
    if name.startswith("nieves-terminal-") and name.endswith(".tar.gz"):
        print(asset["browser_download_url"])
        break
PY
)
rm -f -- "$release_json"

tag=${release[0]:-}
package_url=${release[1]:-}
if [[ -z $tag || -z $package_url ]]; then
    printf 'The latest release does not contain a Nieves Terminal package.\n' >&2
    exit 1
fi

temporary=$(mktemp -d "${TMPDIR:-/tmp}/nieves-terminal-release.XXXXXX")
package="$temporary/nieves-terminal.tar.gz"
if ! curl -fL "$package_url" -o "$package"; then
    printf 'Could not download %s.\n' "$tag" >&2
    exit 1
fi

mkdir -p "$temporary/source"
tar -xzf "$package" -C "$temporary/source" --strip-components=1
cd "$temporary/source"
./scripts/build-install.sh
