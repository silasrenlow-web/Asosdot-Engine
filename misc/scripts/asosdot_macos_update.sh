#!/bin/sh
# Builds Asosdot Engine from this checkout and installs it as /Applications/Asosdot.app.
# The first run installs it, every later run updates it: run it again whenever you want the newest Asosdot.
#
#   sh misc/scripts/asosdot_macos_update.sh              pull, build if anything changed, install
#   sh misc/scripts/asosdot_macos_update.sh --no-pull    build and install what is checked out now
#   sh misc/scripts/asosdot_macos_update.sh --force      build and install even if nothing changed
#   sh misc/scripts/asosdot_macos_update.sh -- <args>    everything after -- goes to scons
#
# Needs: Xcode command line tools, python3 and scons (pip3 install scons), and git.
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
		-h|--help) sed -n '2,12p' "$0"; exit 0 ;;
		*) echo "Unknown option: $1 (see --help)" >&2; exit 2 ;;
	esac
	shift
done

if [ "$(uname -s)" != "Darwin" ]; then
	echo "This script is for macOS." >&2
	exit 1
fi
for tool in git python3 scons codesign ditto; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "Missing tool: $tool" >&2
		[ "$tool" = "scons" ] && echo "Install it with: pip3 install scons" >&2
		[ "$tool" = "codesign" ] && echo "Install the Xcode command line tools: xcode-select --install" >&2
		exit 1
	fi
done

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
scons platform=macos target=editor arch="$(uname -m)" generate_bundle=yes -j"$JOBS" "$@"

# generate_bundle names the .app after the binary; take the newest editor bundle.
BUNDLE="$(ls -dt "$ROOT"/bin/*macos_editor*.app 2>/dev/null | head -n 1)"
if [ -z "$BUNDLE" ] || [ ! -f "$BUNDLE/Contents/MacOS/Asosdot" ]; then
	echo "The build finished but no complete app bundle was made in bin/." >&2
	exit 1
fi

echo "Installing $DEST"
rm -rf "$DEST.new"
ditto "$BUNDLE" "$DEST.new"
echo "$AFTER" > "$DEST.new/Contents/Resources/asosdot_commit.txt"
codesign --force --deep --sign - "$DEST.new"
rm -rf "$DEST"
mv "$DEST.new" "$DEST"
touch "$DEST"

echo "Done. Asosdot $(git log -1 --format='%h') is installed as $DEST. Open it from Launchpad or Spotlight."
echo "If the icon in the Dock or Finder still shows the old one, run: killall Dock"
