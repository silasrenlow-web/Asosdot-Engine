#!/bin/sh
# Builds Asosdot's macOS export templates on this Mac and installs them for the Asosdot editor here.
# Use it when GitHub has no Mac runner free, or to export with exactly what is checked out now.
#
#   sh misc/scripts/asosdot_macos_templates.sh               build release + debug, install
#   sh misc/scripts/asosdot_macos_templates.sh --no-debug    release only (Export With Debug then fails)
#   sh misc/scripts/asosdot_macos_templates.sh -- <args>     everything after -- goes to scons
#
# Apple Silicon only (arm64): Asosdot's Metal renderer exists for arm64 only, so an Intel slice built here
# would have no Metal. Exported games run on every Apple Silicon Mac. For Intel Macs too, use the GitHub
# workflow asosdot_macos_templates.yml (universal). The binaries are wrapped as one-slice universal files,
# so an export preset set to universal or to arm64 both work.
#
# Makes bin/macos.zip and copies it to
#   ~/Library/Application Support/Asosdot/export_templates/asosdot.<version>/macos.zip
# Needs what asosdot_macos_update.sh needs: Xcode command line tools, python3 and scons.
# It does not pull: run asosdot_macos_update.sh first to get the newest Asosdot.

set -eu

cd "$(dirname "$0")/../.."
ROOT="$(pwd)"
DEBUG=1

while [ $# -gt 0 ]; do
	case "$1" in
		--no-debug) DEBUG=0 ;;
		--) shift; break ;;
		-h|--help) sed -n '2,17p' "$0"; exit 0 ;;
		*) echo "Unknown option: $1 (see --help)" >&2; exit 2 ;;
	esac
	shift
done

if [ "$(uname -s)" != "Darwin" ]; then
	echo "This script is for macOS." >&2
	exit 1
fi
if [ "$(uname -m)" != "arm64" ]; then
	echo "This script builds Apple Silicon templates and needs an Apple Silicon Mac." >&2
	exit 1
fi
for tool in python3 lipo strip zip; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "Missing tool: $tool (install the Xcode command line tools: xcode-select --install)" >&2
		exit 1
	fi
done

# Same scons lookup as asosdot_macos_update.sh. SCONS=/path/to/scons overrides.
SCONS_CMD="${SCONS:-}"
if [ -z "$SCONS_CMD" ]; then
	if command -v scons >/dev/null 2>&1; then
		SCONS_CMD="scons"
	elif python3 -c "import SCons" >/dev/null 2>&1; then
		SCONS_CMD="python3 -m SCons"
	else
		for candidate in "$HOME"/Library/Python/*/bin/scons /opt/homebrew/bin/scons /usr/local/bin/scons "$HOME/.local/bin/scons"; do
			if [ -x "$candidate" ]; then
				SCONS_CMD="$candidate"
				break
			fi
		done
	fi
fi
if [ -z "$SCONS_CMD" ]; then
	echo "Cannot find scons. Install it with: brew install scons" >&2
	exit 1
fi

# Metal only unless told otherwise (no Vulkan SDK needed); the same flags as the GitHub workflow.
if [ $# -eq 0 ]; then
	set -- vulkan=no
fi

# The folder the editor reads templates from: asosdot.<major>.<minor>[.<patch>].<status> from version.py.
VERSION="$(python3 -c '
import runpy
v = runpy.run_path("version.py")
parts = [str(v["asosdot_major"]), str(v["asosdot_minor"])]
if v["asosdot_patch"]:
    parts.append(str(v["asosdot_patch"]))
print(".".join(parts) + "." + v["asosdot_status"])
')"
DEST="$HOME/Library/Application Support/Asosdot/export_templates/asosdot.$VERSION"

TARGETS="template_release"
[ "$DEBUG" -eq 1 ] && TARGETS="template_release template_debug"

JOBS="$(sysctl -n hw.ncpu)"
for target in $TARGETS; do
	echo "Building $target (arm64) of Asosdot $(git rev-parse --short HEAD 2>/dev/null || echo '?') with $JOBS jobs..."
	# $SCONS_CMD is left unquoted on purpose: it can be "python3 -m SCons".
	# shellcheck disable=SC2086
	$SCONS_CMD platform=macos target="$target" arch=arm64 module_text_server_fb_enabled=yes debug_symbols=no -j"$JOBS" "$@"
	BIN="$ROOT/bin/asosdot.macos.$target.arm64"
	if [ ! -f "$BIN" ]; then
		echo "The build finished but $BIN is missing." >&2
		exit 1
	fi
	lipo -create "$BIN" -output "$ROOT/bin/asosdot.macos.$target.universal"
	strip "$ROOT/bin/asosdot.macos.$target.universal"
	chmod +x "$ROOT/bin/asosdot.macos.$target.universal"
done

echo "Packaging bin/macos.zip"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
cp -R "$ROOT/misc/dist/macos_template.app" "$WORK/"
mkdir -p "$WORK/macos_template.app/Contents/MacOS"
cp "$ROOT/bin/asosdot.macos.template_release.universal" "$WORK/macos_template.app/Contents/MacOS/godot_macos_release.universal"
if [ "$DEBUG" -eq 1 ]; then
	cp "$ROOT/bin/asosdot.macos.template_debug.universal" "$WORK/macos_template.app/Contents/MacOS/godot_macos_debug.universal"
fi
chmod +x "$WORK"/macos_template.app/Contents/MacOS/godot_macos_*
rm -f "$ROOT/bin/macos.zip"
(cd "$WORK" && zip -q -9 -r -y "$ROOT/bin/macos.zip" macos_template.app)

echo "Installing $DEST/macos.zip"
mkdir -p "$DEST"
cp "$ROOT/bin/macos.zip" "$DEST/macos.zip"
[ -f "$DEST/version.txt" ] || echo "asosdot.$VERSION" > "$DEST/version.txt"

echo "Done. $("$ROOT/bin/asosdot.macos.template_release.universal" --version 2>/dev/null | tail -n 1)"
echo "Export with the macOS preset in Asosdot. Exported games run on Apple Silicon Macs."
