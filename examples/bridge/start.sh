#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "$0")/../.."
work=runs/spieltest-wind5
scene=scene
if [[ ${1:-} == --draw ]]; then
    scene=banks
    shift
fi
mkdir -p "$work"
draft=$work/$scene.json
if [[ ! -e $draft ]]; then
    cp -n -- "examples/bridge/$scene.json" "$draft"
fi
if [[ ! -e $draft.views.json ]]; then
    cp -n -- examples/bridge/views.json "$draft.views.json"
fi
if [[ ! -x build/release/bin/wind_editor ]]; then
    echo "Bitte zuerst die Release-Version von wind_editor bauen." >&2
    exit 1
fi
exec build/release/bin/wind_editor "$draft" --height 720 "$@"
