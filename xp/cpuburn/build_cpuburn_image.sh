#!/usr/bin/env bash
# Reproducibly fetch (or validate) the pinned upstream solskogen/cpuburn-test
# commit and build a 1.44 MiB accuracy-mode floppy image with the curated
# xp-p4 ONLY workload list.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PIN_FILE="$SCRIPT_DIR/UPSTREAM_PIN"
WORKLOADS_FILE="$SCRIPT_DIR/workloads.json"

# shellcheck source=/dev/null
source "$PIN_FILE"

WORK_DIR=""
OUT_IMAGE=""
SOURCE_DIR=""
CC_OVERRIDE=""
CROSS_COMPILE_OVERRIDE=""

usage() {
    cat <<USAGE
Usage: $0 --work-dir DIR --out-image FILE [options]

Options:
  --work-dir DIR         Working directory for build intermediates and manifest
  --out-image FILE       Output path for the 1.44 MiB bootable floppy image
  --source-dir DIR       Use an existing cpuburn-test git checkout (commit still verified)
  --workloads FILE       Override workloads.json path (default: xp/cpuburn/workloads.json)
  --cc COMPILER          Override CC passed to upstream make (e.g., gcc or clang)
  --cross-compile PREFIX Override CROSS_COMPILE passed to upstream make
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --work-dir) WORK_DIR="$2"; shift 2 ;;
        --out-image) OUT_IMAGE="$2"; shift 2 ;;
        --source-dir) SOURCE_DIR="$2"; shift 2 ;;
        --workloads) WORKLOADS_FILE="$2"; shift 2 ;;
        --cc) CC_OVERRIDE="$2"; shift 2 ;;
        --cross-compile) CROSS_COMPILE_OVERRIDE="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

if [ -z "$WORK_DIR" ] || [ -z "$OUT_IMAGE" ]; then
    usage >&2
    exit 2
fi

mkdir -p "$WORK_DIR" "$(dirname "$OUT_IMAGE")"
WORK_DIR="$(cd "$WORK_DIR" && pwd)"
OUT_IMAGE="$(cd "$(dirname "$OUT_IMAGE")" && pwd)/$(basename "$OUT_IMAGE")"

if [ -z "$SOURCE_DIR" ]; then
    SOURCE_DIR="$WORK_DIR/cpuburn-test-src"
    if [ ! -d "$SOURCE_DIR/.git" ]; then
        git init "$SOURCE_DIR" >/dev/null
        git -C "$SOURCE_DIR" remote add origin "$UPSTREAM_REPO"
    fi
    git -C "$SOURCE_DIR" fetch --depth 1 origin "$UPSTREAM_COMMIT"
    git -C "$SOURCE_DIR" checkout --detach --force "$UPSTREAM_COMMIT" >/dev/null 2>&1
else
    SOURCE_DIR="$(cd "$SOURCE_DIR" && pwd)"
fi

ACTUAL_COMMIT="$(git -C "$SOURCE_DIR" rev-parse HEAD)"
if [ "$ACTUAL_COMMIT" != "$UPSTREAM_COMMIT" ]; then
    echo "ERROR: cpuburn-test commit mismatch!" >&2
    echo "  expected: $UPSTREAM_COMMIT" >&2
    echo "  actual:   $ACTUAL_COMMIT" >&2
    exit 1
fi

ACTUAL_VERSION="$(tr -d '\r\n' < "$SOURCE_DIR/VERSION")"
if [ "$ACTUAL_VERSION" != "$UPSTREAM_VERSION" ]; then
    echo "ERROR: cpuburn-test VERSION mismatch (expected $UPSTREAM_VERSION, got $ACTUAL_VERSION)" >&2
    exit 1
fi

ONLY_LIST="$(python3 - "$WORKLOADS_FILE" <<'PY'
import json, sys
data = json.load(open(sys.argv[1], "r", encoding="utf-8"))
names = []
seen = set()
for cat, items in data["categories"].items():
    for name in items:
        if name in seen:
            raise SystemExit(f"Duplicate workload name in manifest: {name}")
        seen.add(name)
        names.append(name)
if not names:
    raise SystemExit("No workloads selected in manifest")
print(",".join(names))
PY
)"

SUITE="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["build_settings"]["suite"])' "$WORKLOADS_FILE")"
ROUNDS="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["build_settings"]["rounds"])' "$WORKLOADS_FILE")"
HEAVY_SCALE="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["build_settings"]["heavy_scale"])' "$WORKLOADS_FILE")"

BUILD_OBJ_DIR="$WORK_DIR/cpuburn-build"
mkdir -p "$BUILD_OBJ_DIR"

MAKE_ARGS=(
    -C "$SOURCE_DIR"
    "BUILD=$BUILD_OBJ_DIR"
    "IMAGE=$OUT_IMAGE"
    "SUITE=$SUITE"
    "ROUNDS=$ROUNDS"
    "HEAVY_SCALE=$HEAVY_SCALE"
    "ONLY=$ONLY_LIST"
)
if [ -n "$CC_OVERRIDE" ]; then
    MAKE_ARGS+=("CC=$CC_OVERRIDE")
fi
if [ -n "$CROSS_COMPILE_OVERRIDE" ]; then
    MAKE_ARGS+=("CROSS_COMPILE=$CROSS_COMPILE_OVERRIDE")
fi

echo "Building cpuburn-test $ACTUAL_VERSION ($ACTUAL_COMMIT) SUITE=$SUITE ROUNDS=$ROUNDS HEAVY_SCALE=$HEAVY_SCALE"
make "${MAKE_ARGS[@]}"

IMG_SIZE="$(wc -c < "$OUT_IMAGE" | tr -d '[:space:]')"
if [ "$IMG_SIZE" -ne 1474560 ]; then
    echo "ERROR: expected 1474560-byte 1.44 MiB floppy image, got $IMG_SIZE bytes" >&2
    exit 1
fi

IMG_SHA256="$(python3 - "$OUT_IMAGE" <<'PY'
import hashlib, pathlib, sys
print(hashlib.sha256(pathlib.Path(sys.argv[1]).read_bytes()).hexdigest())
PY
)"

MANIFEST_OUT="$WORK_DIR/build-manifest.json"
python3 - "$MANIFEST_OUT" "$WORKLOADS_FILE" "$UPSTREAM_REPO" "$ACTUAL_COMMIT" \
    "$ACTUAL_VERSION" "$UPSTREAM_LICENSE" "$OUT_IMAGE" "$IMG_SIZE" "$IMG_SHA256" \
    "$SUITE" "$ROUNDS" "$HEAVY_SCALE" "$ONLY_LIST" <<'PY'
import json, sys
(
    out_path, workloads_path, repo, commit, version, lic,
    img_path, img_size, img_sha256, suite, rounds, heavy_scale, only_list
) = sys.argv[1:]
manifest = {
    "upstream_repo": repo,
    "upstream_commit": commit,
    "upstream_version": version,
    "upstream_license": lic,
    "image_path": img_path,
    "image_size_bytes": int(img_size),
    "image_sha256": img_sha256,
    "suite": suite,
    "rounds": int(rounds),
    "heavy_scale": int(heavy_scale),
    "workloads_file": workloads_path,
    "selected_workloads": only_list.split(","),
    "selected_count": len(only_list.split(",")),
}
with open(out_path, "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2)
    f.write("\n")
PY

echo "Built $OUT_IMAGE ($IMG_SIZE bytes, sha256=$IMG_SHA256)"
echo "Manifest written to $MANIFEST_OUT"
