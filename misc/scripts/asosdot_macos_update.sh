#!/bin/sh
# Builds Asosdot Engine from this checkout and installs it as /Applications/Asosdot.app.
# The first run installs it, every later run updates it: run it again whenever you want the newest Asosdot.
#
#   sh misc/scripts/asosdot_macos_update.sh              pull, build if anything changed, install
#   sh misc/scripts/asosdot_macos_update.sh --no-pull    build and install what is checked out now
#   sh misc/scripts/asosdot_macos_update.sh --force      build and install even if nothing changed
#   sh misc/scripts/asosdot_macos_update.sh -- <args>    everything after -- goes to scons
#
# With no scons arguments it builds with vulkan=no: Asosdot uses Apple's own Metal renderer, so the MoltenVK/Vulkan
# SDK is not needed. Give your own arguments after -- (they replace that default) if you want something else.
#
# Needs: Xcode command line tools, python3, git and scons (brew install scons).
# The app is signed ad hoc (it is your own build, so macOS does not ask about it).

set -eu

cd "$(dirname "$0")/../.."
ROOT="$(pwd)"
APP_NAME="Asosdot.app"
# ASOSDOT_APPLICATIONS_DIR is only for trying the script out somewhere else.
DEST="${ASOSDOT_APPLICATIONS_DIR:-/Applications}/$APP_NAME"
PULL=1
FORCE=0

while [ $# -gt 0 ]; do
	case "$1" in
		--no-pull) PULL=0 ;;
		--force) FORCE=1 ;;
		--) shift; break ;;
		-h|--help) sed -n '2,15p' "$0"; exit 0 ;;
		*) echo "Unknown option: $1 (see --help)" >&2; exit 2 ;;
	esac
	shift
done

if [ "$(uname -s)" != "Darwin" ]; then
	echo "This script is for macOS." >&2
	exit 1
fi
for tool in git python3 codesign ditto; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "Missing tool: $tool" >&2
		[ "$tool" = "codesign" ] && echo "Install the Xcode command line tools: xcode-select --install" >&2
		exit 1
	fi
done

# Where scons is: on the PATH, as a python module, or in one of the usual places. SCONS=/path/to/scons overrides.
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
	echo "Cannot find scons. Install it with one of:" >&2
	echo "  brew install scons" >&2
	echo "  python3 -m pip install --user scons    (if pip refuses, use: pipx install scons)" >&2
	echo "or tell this script where it is: SCONS=/path/to/scons sh misc/scripts/asosdot_macos_update.sh" >&2
	exit 1
fi
echo "Using scons: $SCONS_CMD"

# Metal only unless told otherwise (no Vulkan SDK to install).
if [ $# -eq 0 ]; then
	set -- vulkan=no
fi

if pgrep -x Asosdot >/dev/null 2>&1; then
	echo "Asosdot is running. Quit it (Cmd+Q) and run this again." >&2
	exit 1
fi

BEFORE="$(git rev-parse HEAD)"
if [ "$PULL" -eq 1 ]; then
	if [ -n "$(git status --porcelain --untracked-files=no)" ]; then
		echo "You have changes of your own here, so nothing is pulled (commit or stash them, or use --no-pull)."
	else
		echo "Looking for a newer Asosdot..."
		git pull --ff-only
	fi
fi
AFTER="$(git rev-parse HEAD)"

if [ "$BEFORE" = "$AFTER" ] && [ "$FORCE" -eq 0 ] && [ -d "$DEST" ] && [ -f "$DEST/Contents/Resources/asosdot_commit.txt" ] \
	&& [ "$(cat "$DEST/Contents/Resources/asosdot_commit.txt")" = "$AFTER" ]; then
	echo "Already up to date ($(git log -1 --format='%h %s' | cut -c1-70))."
	exit 0
fi

JOBS="$(sysctl -n hw.ncpu)"
echo "Building Asosdot $(git rev-parse --short HEAD) with $JOBS jobs. The first build takes a long time, later ones are much faster."
# $SCONS_CMD is left unquoted on purpose: it can be "python3 -m SCons".
# shellcheck disable=SC2086
$SCONS_CMD platform=macos target=editor arch="$(uname -m)" generate_bundle=yes -j"$JOBS" "$@"

# generate_bundle names the .app after the binary; take the newest editor bundle.
BUNDLE="$(ls -dt "$ROOT"/bin/*macos_editor*.app 2>/dev/null | head -n 1)"
if [ -z "$BUNDLE" ] || [ ! -f "$BUNDLE/Contents/MacOS/Asosdot" ]; then
	echo "The build finished but no complete app bundle was made in bin/." >&2
	exit 1
fi

echo "Installing $DEST"
rm -rf "$DEST.new"
ditto "$BUNDLE" "$DEST.new"
mkdir -p "$DEST.new/Contents/Resources"
echo "$AFTER" > "$DEST.new/Contents/Resources/asosdot_commit.txt"
codesign --force --deep --sign - "$DEST.new"
rm -rf "$DEST"
mv "$DEST.new" "$DEST"
touch "$DEST"

echo "Done. Asosdot $(git log -1 --format='%h') is installed as $DEST. Open it from Launchpad or Spotlight."
echo "If the icon in the Dock or Finder still shows the old one, run: killall Dock"
