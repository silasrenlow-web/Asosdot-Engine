#!/bin/sh
# Builds Asosdot's iOS export template (iPhone and iPad) on this Mac and installs it for the Asosdot editor here.
#
#   sh misc/scripts/asosdot_ios_templates.sh               build release + debug, install
#   sh misc/scripts/asosdot_ios_templates.sh --no-debug    release only, half the time (Export With Debug then fails)
#   sh misc/scripts/asosdot_ios_templates.sh --check       only look whether this Mac has all it needs
#   sh misc/scripts/asosdot_ios_templates.sh -- <args>     everything after -- goes to scons
#
# For real devices only (arm64, A12 chip or newer: iPhone XR, XS and later). The simulator has no Metal renderer.
#
# Makes bin/ios.zip and copies it to
#   ~/Library/Application Support/Asosdot/export_templates/asosdot.<version>/ios.zip
# Needs the whole Xcode from the App Store with its iOS platform (the command line tools are not enough), python3 and
# scons. It does not pull.

set -eu

cd "$(dirname "$0")/../.."
ROOT="$(pwd)"
DEBUG=1
CHECK_ONLY=0

while [ $# -gt 0 ]; do
	case "$1" in
		--no-debug) DEBUG=0 ;;
		--check) CHECK_ONLY=1 ;;
		--) shift; break ;;
		-h|--help) sed -n '2,15p' "$0"; exit 0 ;;
		*) echo "Unknown option: $1 (see --help)" >&2; exit 2 ;;
	esac
	shift
done

if [ "$(uname -s)" != "Darwin" ]; then
	echo "This script is for macOS: Apple allows building for iOS only there." >&2
	exit 1
fi
if ! command -v python3 >/dev/null 2>&1; then
	echo "Missing tool: python3 (install the Xcode command line tools: xcode-select --install)" >&2
	exit 1
fi

# The whole Xcode, not only the command line tools.
DEVELOPER_DIR_NOW="$(xcode-select -p 2>/dev/null || true)"
case "$DEVELOPER_DIR_NOW" in
	*.app/Contents/Developer) ;;
	*)
		if [ -d /Applications/Xcode.app ]; then
			echo "Xcode is installed, but this Mac still uses the command line tools. Run this, then try again:" >&2
			echo "  sudo xcode-select -s /Applications/Xcode.app/Contents/Developer" >&2
		else
			echo "Xcode is missing. Get it from the App Store, open it once and let it install the iOS platform." >&2
		fi
		exit 1
		;;
esac
if ! xcodebuild -version >/dev/null 2>&1; then
	echo "Xcode is not ready yet: open it once, or its license is not accepted. Run this, then try again:" >&2
	echo "  sudo xcodebuild -runFirstLaunch" >&2
	exit 1
fi
if ! SDK="$(xcrun --sdk iphoneos --show-sdk-path 2>/dev/null)" || [ ! -d "$SDK" ]; then
	echo "Xcode has no iOS platform yet. Run this (several GB), then try again:" >&2
	echo "  xcodebuild -downloadPlatform iOS" >&2
	exit 1
fi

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

FREE_GB="$(df -g "$ROOT" | awk 'NR==2 {print $4}')"
echo "$(xcodebuild -version | tr '\n' ' ')- iOS SDK $(xcrun --sdk iphoneos --show-sdk-version) - $FREE_GB GB free"
if [ "$FREE_GB" -lt 8 ]; then
	echo "The disk is nearly full. This needs about 8 GB." >&2
	exit 1
fi
if [ "$CHECK_ONLY" -eq 1 ]; then
	echo "This Mac has all it needs."
	exit 0
fi

# Metal only unless told otherwise, as on the Mac: no Vulkan SDK needed.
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

# Only what is built now goes into the template, never a library from an older Asosdot.
rm -f "$ROOT"/bin/libgodot.ios.template_*.arm64.a "$ROOT"/bin/libgodot_camera.ios.template_*.arm64.a

JOBS="$(sysctl -n hw.ncpu)"
for target in $TARGETS; do
	echo "Building $target (iOS, arm64) of Asosdot $(git rev-parse --short HEAD 2>/dev/null || echo '?') with $JOBS jobs..."
	# $SCONS_CMD is left unquoted on purpose: it can be "python3 -m SCons".
	# shellcheck disable=SC2086
	$SCONS_CMD platform=ios target="$target" arch=arm64 module_text_server_fb_enabled=yes debug_symbols=no -j"$JOBS" "$@"
	if [ ! -f "$ROOT/bin/libgodot.ios.$target.arm64.a" ]; then
		echo "The build finished but bin/libgodot.ios.$target.arm64.a is missing." >&2
		exit 1
	fi
done

python3 misc/scripts/asosdot_ios_package.py --bin "$ROOT/bin" --out "$ROOT/bin/ios.zip"

echo "Installing $DEST/ios.zip"
mkdir -p "$DEST"
cp "$ROOT/bin/ios.zip" "$DEST/ios.zip"
[ -f "$DEST/version.txt" ] || echo "asosdot.$VERSION" > "$DEST/version.txt"

echo "Done. Export with the iOS preset in Asosdot, then open the Xcode project it makes."
