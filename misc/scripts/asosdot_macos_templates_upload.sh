#!/bin/sh
# Sends the macOS export template built on this Mac to GitHub, so a Windows PC can fetch it with
# asosdot_fetch_macos_templates.py.
#
#   sh misc/scripts/asosdot_macos_templates_upload.sh                    send the installed template
#   sh misc/scripts/asosdot_macos_templates_upload.sh path/to/macos.zip  send that file
#
# It goes into a draft release of the Asosdot repository: only people who can push there see it, nothing
# is published. Each upload replaces the one before. Needs the GitHub CLI, signed in (once):
#   brew install gh
#   gh auth login
# Build the template first with asosdot_macos_templates.sh.

set -eu

CALLED_FROM="$(pwd)"
cd "$(dirname "$0")/../.."
ROOT="$(pwd)"
REPO="${ASOSDOT_REPO:-silasrenlow-web/Asosdot-Engine}"
# Not asosdot-macos-templates-*: a tag named like that starts the GitHub build workflow.
TAG="mac-template-transfer"

ZIP="${1:-}"
case "$ZIP" in
	-h|--help) sed -n '2,13p' "$0"; exit 0 ;;
	-*) echo "Unknown option: $ZIP (see --help)" >&2; exit 2 ;;
	""|/*) ;;
	*) ZIP="$CALLED_FROM/$ZIP" ;;
esac

if [ "$(uname -s)" != "Darwin" ]; then
	echo "This script is for macOS." >&2
	exit 1
fi

if [ -z "$ZIP" ]; then
	VERSION="$(python3 -c '
import runpy
v = runpy.run_path("version.py")
parts = [str(v["asosdot_major"]), str(v["asosdot_minor"])]
if v["asosdot_patch"]:
    parts.append(str(v["asosdot_patch"]))
print(".".join(parts) + "." + v["asosdot_status"])
')"
	ZIP="$HOME/Library/Application Support/Asosdot/export_templates/asosdot.$VERSION/macos.zip"
	[ -f "$ZIP" ] || ZIP="$ROOT/bin/macos.zip"
fi
if [ ! -f "$ZIP" ]; then
	echo "No template found. Build one first: sh misc/scripts/asosdot_macos_templates.sh" >&2
	exit 1
fi

if ! command -v gh >/dev/null 2>&1; then
	echo "The GitHub CLI is missing. Install it and sign in, then run this again:" >&2
	echo "  brew install gh" >&2
	echo "  gh auth login" >&2
	exit 1
fi
if ! gh auth status >/dev/null 2>&1; then
	echo "The GitHub CLI is not signed in. Run this, then try again:" >&2
	echo "  gh auth login" >&2
	exit 1
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# Ask the template itself which Asosdot it was built from: the checkout may have moved on since.
BINARY="macos_template.app/Contents/MacOS/godot_macos_release.universal"
if ! unzip -q -o "$ZIP" "$BINARY" -d "$WORK"; then
	echo "$ZIP is not a macOS export template." >&2
	exit 1
fi
chmod +x "$WORK/$BINARY"
BUILT="$("$WORK/$BINARY" --version 2>/dev/null | tail -n 1)" || true
[ -n "$BUILT" ] || BUILT="unknown version"
NOTES="macOS export template built on a Mac: $BUILT"

cp "$ZIP" "$WORK/macos.zip"
echo "Sending $ZIP ($BUILT) to $REPO..."
if PROBLEM="$(gh release view "$TAG" -R "$REPO" 2>&1 >/dev/null)"; then
	gh release upload "$TAG" "$WORK/macos.zip" -R "$REPO" --clobber
	gh release edit "$TAG" -R "$REPO" --notes "$NOTES" >/dev/null
else
	case "$PROBLEM" in
		*"release not found"*)
			gh release create "$TAG" "$WORK/macos.zip" -R "$REPO" --draft \
				--title "macOS export template (transfer)" --notes "$NOTES" >/dev/null
			;;
		*)
			echo "$PROBLEM" >&2
			exit 1
			;;
	esac
fi

echo "Sent. On the Windows PC, in the Asosdot folder, run:"
echo "  python misc/scripts/asosdot_fetch_macos_templates.py"
