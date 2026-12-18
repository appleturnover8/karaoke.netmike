#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
#
# publish.sh: builds a release of Net Mike from a clean checkout of the tag v<version>, and publishes it on GitHub:
#
#   - everything built from scratch: the libraries, testhub, netmiked and the examples (Release)
#   - testhub and netmiked as AppImages, for x86-64 Linux
#   - libnetmike, the hub with its C API, as a .tar.gz
#   - the phone app, built and signed with the release key (see docs/RELEASING.md)
#   - SHA256SUMS, and a page (README.md) with every file's SHA-256 and how to check a download
#
# The files are made in dist/release-v<version>/. The page and SHA256SUMS go to releases/v<version>/, and
# releases/README.md, the list of all releases, is brought up to date. Then it publishes: it commits releases/, pushes
# the branch and the tag to GitHub, uploads the files to a draft GitHub release, downloads them again to check them
# against SHA256SUMS, and only then makes the release public.
#
# Everything it needs, GitHub included, is checked first, so that it stops at the start, not halfway.
#
#   ./publish.sh                 build, and publish
#   ./publish.sh --trial         only build, from any working tree, into dist/trial-v<version>/
#   ./publish.sh --publish-only  publish what was built already, carrying on from where publishing stopped
#   ./publish.sh --force         replace releases/v<version>/ if it is there already

set -euo pipefail

REPO_URL=https://github.com/appleturnover8/karaoke.netmike
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
cd "$ROOT"

# ---- The tools that make the AppImages: fixed releases, checked against their SHA-256 ----
LINUXDEPLOY_URL=https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage
LINUXDEPLOY_SHA256=c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
APPIMAGETOOL_URL=https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage
APPIMAGETOOL_SHA256=ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
RUNTIME_URL=https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64
RUNTIME_SHA256=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d

MODE=release  # or trial, or publish-only
FORCE=0
for arg in "$@"; do
	case "$arg" in
		--trial) MODE=trial ;;
		--publish-only) MODE=publish-only ;;
		--force) FORCE=1 ;;
		-h|--help) sed -n '5,23p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "publish.sh: unknown option $arg (--help lists them)" >&2; exit 2 ;;
	esac
done

VERSION=$(sed -n 1p VERSION)
VERSION_CODE=$(sed -n 2p VERSION | awk '{print $2}')
TAG="v$VERSION"
WORK="$ROOT/build/publish"
TOOLS="${XDG_CACHE_HOME:-$HOME/.cache}/netmike-publish"
PAGE="releases/$TAG"  # The page and SHA256SUMS, in the repository (not for a trial)
# The files made: not in build/, which the phone app's clean deletes (phoneapp/build.gradle.kts)
if [ "$MODE" = trial ]; then OUT="$ROOT/dist/trial-$TAG"; else OUT="$ROOT/dist/release-$TAG"; fi
GH_REPO=appleturnover8/karaoke.netmike

step() { printf '\n\033[1m==> %s\033[0m\n' "$*"; }
die() { printf '\npublish.sh: %s\n' "$*" >&2; exit 1; }
# Once publishing has begun, a failure says how to carry on
PUBLISHING=0
trap 'status=$?; if [ "$status" != 0 ] && [ "$PUBLISHING" = 1 ]; then
	printf "\nPublishing stopped. Once the cause is fixed, ./publish.sh --publish-only carries on from where it stopped.\n" >&2
fi' EXIT

# The GitHub release of the tag: none, draft, public, or what went wrong asking
release_state() {
	local out
	if out=$(gh release view "$TAG" --repo "$GH_REPO" --json isDraft \
		--jq 'if .isDraft then "draft" else "public" end' 2>&1); then
		echo "$out"
	elif grep -qi 'not found' <<<"$out"; then
		echo none
	else
		echo "${out%%$'\n'*}"
	fi
}

# =====================================================================================================================
# 1. Checks: everything is looked at, and every problem listed, before anything is built
# =====================================================================================================================

step "Checking what the release needs"
problems=()
problem() { problems+=("$*"); }

need_cmd() {  # command, what to install
	command -v "$1" >/dev/null 2>&1 || problem "the command '$1' is missing (Debian, Ubuntu: $2)"
}
need_pc() {  # pkg-config module (with a version, if any), what to install
	command -v pkg-config >/dev/null 2>&1 || return 0  # Reported with the commands
	pkg-config --exists "$1" 2>/dev/null || problem "the library $1 is missing (Debian, Ubuntu: $2)"
}
version_at_least() { [ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -1)" = "$2" ]; }

[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || problem "VERSION's first line is not x.y.z: '$VERSION'"
git rev-parse --git-dir >/dev/null 2>&1 || die "$ROOT is not a git checkout"

# ---- For building ----
if [ "$MODE" != publish-only ]; then
	[ "$(uname -s)" = Linux ] && [ "$(uname -m)" = x86_64 ] || problem "this makes x86-64 Linux AppImages: run it on x86-64 Linux"

	for c in git curl sha256sum numfmt stat objdump tar gzip awk sed sort install; do need_cmd "$c" "coreutils, curl, binutils, tar"; done
	need_cmd cmake "cmake"
	need_cmd ninja "ninja-build"
	need_cmd c++ "build-essential"
	need_cmd pkg-config "pkg-config"
	need_cmd java "openjdk-17-jdk or newer"
	need_cmd keytool "openjdk-17-jdk or newer"

	need_pc "libpipewire-0.3 >= 0.3.50" "libpipewire-0.3-dev"
	need_pc "openssl >= 3" "libssl-dev"
	need_pc "avahi-client" "libavahi-client-dev"
	need_pc "portaudio-2.0" "portaudio19-dev"
	need_pc "ncursesw" "libncurses-dev"

	# CMake: the phone app's build asks for one exact version (androidApp/build.gradle.kts), found on PATH
	GRADLE_CMAKE=$(sed -n 's/^ *version = "\([0-9.]*\)".*/\1/p' phoneapp/androidApp/build.gradle.kts | head -1)
	if command -v cmake >/dev/null 2>&1; then
		HAVE_CMAKE=$(cmake --version | sed -n '1s/^cmake version \([0-9.]*\).*/\1/p')
		version_at_least "$HAVE_CMAKE" 3.28 || problem "CMake $HAVE_CMAKE is too old: 3.28 or newer is needed"
		[ -z "$GRADLE_CMAKE" ] || [ "$HAVE_CMAKE" = "$GRADLE_CMAKE" ] \
			|| problem "the phone app's build wants CMake $GRADLE_CMAKE (androidApp/build.gradle.kts), and PATH has $HAVE_CMAKE"
	fi
	if command -v java >/dev/null 2>&1; then
		JAVA_MAJOR=$(java -version 2>&1 | sed -n '1s/.*version "\([0-9]*\).*/\1/p')
		[ "${JAVA_MAJOR:-0}" -ge 17 ] 2>/dev/null || problem "Java ${JAVA_MAJOR:-?} is too old: the phone app needs 17 or newer"
	fi

	# Android SDK, its NDK and apksigner
	SDK=$(sed -n 's/^sdk\.dir=//p' phoneapp/local.properties 2>/dev/null || true)
	SDK=${SDK:-${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}}
	NDK_VERSION=$(sed -n 's/^ *ndkVersion = "\([0-9.]*\)".*/\1/p' phoneapp/androidApp/build.gradle.kts | head -1)
	APKSIGNER=""
	if [ -z "$SDK" ] || [ ! -d "$SDK" ]; then
		problem "no Android SDK: set sdk.dir in phoneapp/local.properties, or ANDROID_HOME (see phoneapp/README.md)"
	else
		[ -z "$NDK_VERSION" ] || [ -d "$SDK/ndk/$NDK_VERSION" ] \
			|| problem "the Android NDK $NDK_VERSION is missing: $SDK/cmdline-tools/latest/bin/sdkmanager \"ndk;$NDK_VERSION\""
		for d in $(ls -d "$SDK"/build-tools/*/ 2>/dev/null | sort -V -r); do
			if [ -x "$d/apksigner" ]; then APKSIGNER="$d/apksigner"; break; fi
		done
		[ -n "$APKSIGNER" ] || problem "apksigner is missing: install the Android SDK's build-tools"
	fi

	# The release key (docs/RELEASING.md): there, and its password right
	KEY_SHA256=""
	prop() { sed -n "s/^$1=//p" phoneapp/keystore.properties | head -1; }
	if [ ! -f phoneapp/keystore.properties ]; then
		problem "phoneapp/keystore.properties is missing: without the release key the app would be signed with the debug key (docs/RELEASING.md)"
	elif command -v keytool >/dev/null 2>&1; then
		STORE=$(prop storeFile)
		case "$STORE" in /*) ;; *) STORE="$ROOT/phoneapp/$STORE" ;; esac
		if [ ! -f "$STORE" ]; then
			problem "the release key $STORE (storeFile in phoneapp/keystore.properties) is not there"
		else
			# Passed in the environment, not on the command line, where other users could see it
			KEY_SHA256=$(NETMIKE_STOREPASS="$(prop storePassword)" keytool -list -v -keystore "$STORE" \
				-storepass:env NETMIKE_STOREPASS -alias "$(prop keyAlias)" 2>/dev/null \
				| sed -n 's/^[[:space:]]*SHA256: //p' | tr -d ':' | tr 'A-F' 'a-f' || true)
			[ -n "$KEY_SHA256" ] || problem "cannot open the release key $STORE with the password and alias in phoneapp/keystore.properties"
		fi
	fi

	# The source: a clean checkout of the tag, with its submodules (F-Droid builds the same, and compares)
	if git submodule status | grep -q '^[-+U]'; then
		problem "the submodules are not checked out as committed: git submodule update --init --recursive"
	fi
	if [ "$MODE" = release ]; then
		[ -z "$(git status --porcelain)" ] || problem "the working tree has changes or new files: a release is built from a clean checkout (or use --trial)"
		[ "$(git describe --exact-match --tags HEAD 2>/dev/null || true)" = "$TAG" ] \
			|| problem "HEAD is not tagged $TAG: commit, tag it (git tag $TAG), and run this again (or use --trial)"
		[ "$FORCE" = 1 ] || [ ! -e "$PAGE" ] || problem "$PAGE is there already: --force replaces it"
	fi
	[ -f fastlane/metadata/android/en-US/images/icon.png ] || problem "the icon fastlane/metadata/android/en-US/images/icon.png is missing"

	# The AppImage tools: downloaded once into $TOOLS, and checked every time
	fetch_tool() {  # file name, URL, SHA-256
		local file="$TOOLS/$1"
		if [ ! -f "$file" ] && command -v curl >/dev/null 2>&1; then
			mkdir -p "$TOOLS"
			echo "Downloading $1"
			curl -fsSL -o "$file.part" "$2" && mv "$file.part" "$file" || { rm -f "$file.part"; problem "cannot download $2"; return; }
		fi
		if [ -f "$file" ] && [ "$(sha256sum "$file" | cut -d' ' -f1)" != "$3" ]; then
			problem "$file does not have the SHA-256 it should ($3): delete it, and it is downloaded again"
			return
		fi
		chmod +x "$file" 2>/dev/null || true
	}
	fetch_tool linuxdeploy-x86_64.AppImage "$LINUXDEPLOY_URL" "$LINUXDEPLOY_SHA256"
	fetch_tool appimagetool-x86_64.AppImage "$APPIMAGETOOL_URL" "$APPIMAGETOOL_SHA256"
	fetch_tool runtime-x86_64 "$RUNTIME_URL" "$RUNTIME_SHA256"
fi

# ---- For publishing what --publish-only publishes: built already, and the same as releases/v<version>/SHA256SUMS ----
if [ "$MODE" = publish-only ]; then
	if [ ! -f "$PAGE/SHA256SUMS" ] || [ ! -f "$OUT/SHA256SUMS" ]; then
		problem "there is no release $VERSION to publish: $PAGE/SHA256SUMS and $OUT/ come from ./publish.sh"
	elif ! cmp -s "$PAGE/SHA256SUMS" "$OUT/SHA256SUMS" || ! (cd "$OUT" && sha256sum --quiet -c SHA256SUMS >/dev/null 2>&1); then
		problem "the files in $OUT are not the ones $PAGE/SHA256SUMS lists: build them again (./publish.sh --force)"
	fi
	git rev-parse -q --verify "refs/tags/$TAG" >/dev/null || problem "there is no tag $TAG here"
	git merge-base --is-ancestor "$TAG" HEAD 2>/dev/null || problem "the tag $TAG is not in the history of HEAD"
fi

# ---- For publishing: git and GitHub ----
if [ "$MODE" != trial ]; then
	BRANCH=$(git symbolic-ref -q --short HEAD || true)
	[ -n "$BRANCH" ] || problem "HEAD is not on a branch, so there is nowhere to commit the release's page: git switch master"
	[ -n "$(git config user.name)" ] && [ -n "$(git config user.email)" ] \
		|| problem "git does not know who you are, to commit the release's page: git config user.name / user.email"
	case "$(git remote get-url origin 2>/dev/null)" in
		*github.com[:/]"$GH_REPO" | *github.com[:/]"$GH_REPO".git) ;;
		*) problem "the remote 'origin' is not $REPO_URL" ;;
	esac
	if ! command -v gh >/dev/null 2>&1; then
		problem "the command 'gh' is missing, to publish on GitHub (Debian, Ubuntu: gh; then gh auth login)"
	elif ! gh auth status --hostname github.com >/dev/null 2>&1; then
		problem "gh is not logged in to GitHub: gh auth login"
	elif [ "$(gh api "repos/$GH_REPO" --jq .permissions.push 2>/dev/null)" != true ]; then
		problem "the GitHub account gh uses cannot push to $GH_REPO"
	else
		STATE=$(release_state)
		case "$STATE" in
			none) ;;
			draft|public) [ "$MODE" = publish-only ] \
				|| problem "GitHub has a release $TAG already ($STATE): ./publish.sh --publish-only finishes publishing it, or change VERSION" ;;
			*) problem "cannot ask GitHub about the release $TAG: $STATE" ;;
		esac
	fi
	# GitHub's branch and tag: the push must only add to them
	if REMOTE=$(git ls-remote origin "refs/heads/$BRANCH" "refs/tags/$TAG" 2>/dev/null); then
		theirs=$(awk -v r="refs/heads/$BRANCH" '$2 == r { print $1 }' <<<"$REMOTE")
		[ -z "$theirs" ] || [ -z "$BRANCH" ] || git merge-base --is-ancestor "$theirs" HEAD 2>/dev/null \
			|| problem "GitHub's $BRANCH has commits that are not here: git pull, and run this again"
		theirs=$(awk -v r="refs/tags/$TAG" '$2 == r { print $1 }' <<<"$REMOTE")
		ours=$(git rev-parse -q --verify "refs/tags/$TAG" || true)
		[ -z "$theirs" ] || [ "$theirs" = "$ours" ] || problem "GitHub's tag $TAG is not the one here"
	else
		problem "cannot reach the repository on GitHub: git ls-remote origin"
	fi
fi

if [ "${#problems[@]}" -gt 0 ]; then
	printf '\nNothing was done. Fix these first:\n' >&2
	printf '  - %s\n' "${problems[@]}" >&2
	exit 1
fi

# =====================================================================================================================
# Publishing: the page committed, the branch and the tag pushed, the files uploaded to a draft release, downloaded
# again and checked, and then the release made public. Each step looks at what is done already, so that it can carry on.
# =====================================================================================================================

publish() {
	PUBLISHING=1
	local names uploads state check="$WORK/check-$TAG"
	mapfile -t names < <(awk '{ print $2 }' "$PAGE/SHA256SUMS"; echo SHA256SUMS)
	uploads=("${names[@]/#/$OUT/}")

	if [ -n "$(git status --porcelain -- releases/)" ]; then
		step "Committing the release's page"
		git add -- releases/
		git commit -q -m "Release $VERSION$([ "${STATE:-none}" = none ] || echo ": its page updated")" -- releases/
		git log -1 --oneline
	fi

	step "Pushing $BRANCH and the tag $TAG to GitHub"
	git push --atomic origin "$BRANCH" "refs/tags/$TAG"

	state=$(release_state)
	case "$state" in
		none)
			step "Uploading the files to a new GitHub release: a draft, that only you can see for now"
			gh release create "$TAG" --repo "$GH_REPO" --draft --verify-tag --title "Net Mike $VERSION" \
				--notes-file "$PAGE/README.md" "${uploads[@]}" ;;
		draft)
			step "Uploading the files to the draft GitHub release $TAG"
			gh release edit "$TAG" --repo "$GH_REPO" --title "Net Mike $VERSION" --notes-file "$PAGE/README.md" >/dev/null
			gh release upload "$TAG" --repo "$GH_REPO" --clobber "${uploads[@]}" ;;
		public)
			# Its files stay as they are; its text follows the page in the repository
			step "The GitHub release $TAG is public already: its text brought up to date, and its files checked"
			gh release edit "$TAG" --repo "$GH_REPO" --title "Net Mike $VERSION" --notes-file "$PAGE/README.md" >/dev/null ;;
		*)
			die "cannot ask GitHub about the release $TAG: $state" ;;
	esac

	step "Checking the files on GitHub: downloaded again, against SHA256SUMS"
	rm -rf "$check"
	mkdir -p "$check"
	gh release download "$TAG" --repo "$GH_REPO" --dir "$check"
	[ "$(ls -A "$check" | sort)" = "$(printf '%s\n' "${names[@]}" | sort)" ] \
		|| die "the GitHub release $TAG has other files than ${names[*]}: $(ls -A "$check" | tr '\n' ' ')"
	if ! cmp -s "$check/SHA256SUMS" "$PAGE/SHA256SUMS" || ! (cd "$check" && sha256sum --quiet -c SHA256SUMS); then
		[ "$state" != public ] || PUBLISHING=0
		die "the files on GitHub are not the ones built$([ "$state" = public ] && echo ", and the release is public: look at it on $REPO_URL/releases/tag/$TAG")"
	fi
	echo "All ${#names[@]} files on GitHub are the ones built."

	if [ "$state" != public ]; then
		step "Making the release public"
		gh release edit "$TAG" --repo "$GH_REPO" --draft=false >/dev/null
	fi
	PUBLISHING=0
	step "Published: $REPO_URL/releases/tag/$TAG"
}

if [ "$MODE" = publish-only ]; then
	echo "All there: Net Mike $VERSION, built, in $OUT; GitHub's release: $STATE"
	publish
	exit 0
fi
echo "All there: Net Mike $VERSION (version code $VERSION_CODE), CMake ${HAVE_CMAKE}, Java ${JAVA_MAJOR}, NDK ${NDK_VERSION}"
echo "Release key certificate SHA-256: $KEY_SHA256"

COMMIT=$(git rev-parse HEAD)
SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)
export SOURCE_DATE_EPOCH
export APPIMAGE_EXTRACT_AND_RUN=1  # The tools and the test runs need no FUSE

# =====================================================================================================================
# 2. The phone app, signed with the release key: first, because its clean deletes build/ (phoneapp/build.gradle.kts)
# =====================================================================================================================

step "Building the phone app (release, signed)"
(cd phoneapp && ./gradlew --no-daemon clean :androidApp:assembleRelease)
APK=phoneapp/androidApp/build/outputs/apk/release/androidApp-release.apk
[ -f "$APK" ] || die "$APK was not built"
# Every signer's certificate (apksigner calls them "Signer #1" or "V2 Signer", by its version): only the release key
APK_SHA256=$("$APKSIGNER" verify --print-certs "$APK" 2>/dev/null \
	| sed -n 's/^.*[Ss]igner.* certificate SHA-256 digest: //p' | sort -u) || die "apksigner says the app's signature is not valid"
[ "$APK_SHA256" = "$KEY_SHA256" ] || die "the app is signed with ${APK_SHA256:-nothing}, not the release key $KEY_SHA256"
echo "Signed with the release key ($APK_SHA256)"

rm -rf "$WORK/cmake" "$WORK/install" "$WORK/appimage" "$WORK/capi" "$OUT"
mkdir -p "$WORK" "$OUT"

# =====================================================================================================================
# 3. Everything else, built from scratch
# =====================================================================================================================

step "Building the libraries, testhub, netmiked and the examples"
cmake -S . -B "$WORK/cmake" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
	-DNETMIKE_BUILD_TESTHUB=ON -DNETMIKE_BUILD_DAEMON=ON -DNETMIKE_BUILD_CAPI=ON -DNETMIKE_BUILD_EXAMPLES=ON \
	-DNETMIKE_BUILD_PHONE=ON
cmake --build "$WORK/cmake" -j
DESTDIR="$WORK/install" cmake --install "$WORK/cmake" >/dev/null
for f in "$WORK/cmake/testhub/testhub" "$WORK/cmake/daemon/netmiked"; do
	[ -x "$f" ] || die "$f was not built"
done

# =====================================================================================================================
# 4. AppImages
# =====================================================================================================================

ICON="$WORK/appimage/netmike.png"
GLIBC_NEEDED=""
make_appimage() {  # name, title, comment, executable, linuxdeploy options...
	local name=$1 title=$2 comment=$3 exe=$4
	shift 4
	step "Making the $name AppImage"
	local appdir="$WORK/appimage/$name.AppDir" desktop="$WORK/appimage/$name.desktop"
	mkdir -p "$appdir/usr/bin"
	install -m 755 "$exe" "$appdir/usr/bin/$name"
	cat >"$desktop" <<-EOF
		[Desktop Entry]
		Type=Application
		Name=$title
		Comment=$comment
		Exec=$name
		Icon=netmike
		Terminal=true
		Categories=AudioVideo;Audio;
	EOF
	"$TOOLS/linuxdeploy-x86_64.AppImage" --appdir "$appdir" --executable "$appdir/usr/bin/$name" \
		--desktop-file "$desktop" --icon-file "$ICON" "$@" >"$WORK/appimage/$name-linuxdeploy.log" 2>&1 \
		|| { tail -20 "$WORK/appimage/$name-linuxdeploy.log"; die "linuxdeploy failed for $name"; }
	local image="$OUT/$name-$VERSION-x86_64.AppImage"
	ARCH=x86_64 VERSION="$VERSION" "$TOOLS/appimagetool-x86_64.AppImage" --no-appstream \
		--runtime-file "$TOOLS/runtime-x86_64" "$appdir" "$image" >"$WORK/appimage/$name-appimagetool.log" 2>&1 \
		|| { tail -20 "$WORK/appimage/$name-appimagetool.log"; die "appimagetool failed for $name"; }
	"$image" --help >/dev/null || die "$image does not run"
	echo "Made $(basename "$image"); it runs"
	# The newest glibc any of its programs or libraries needs: the oldest Linux it runs on
	local g
	g=$(find "$appdir" -type f \( -name '*.so*' -o -path '*/usr/bin/*' \) -exec objdump -T {} + 2>/dev/null \
		| grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -V | tail -1)
	if [ -z "$GLIBC_NEEDED" ] || version_at_least "$g" "$GLIBC_NEEDED"; then GLIBC_NEEDED=$g; fi
}
mkdir -p "$WORK/appimage"
cp fastlane/metadata/android/en-US/images/icon.png "$ICON"
# Left to the system, because they must match what runs there: PipeWire (its plugins and daemon), ALSA and JACK
make_appimage testhub "Net Mike Test Hub" "Try Net Mike phones without a game" "$WORK/cmake/testhub/testhub" \
	--exclude-library 'libjack.so*' --exclude-library 'libpipewire-0.3.so*'
make_appimage netmiked "Net Mike Daemon" "Phones as microphones for every application" "$WORK/cmake/daemon/netmiked" \
	--exclude-library 'libpipewire-0.3.so*'

# A user service for ~/.local/bin/netmiked: the release page makes it a link to the AppImage unpacked in
# ~/.local/lib/netmiked. Not the AppImage itself: it mounts itself with FUSE, through the setuid fusermount3, which the
# service's NoNewPrivileges forbids, and its FUSE server would take twice the memory of netmiked, for as long as it runs.
sed -e 's|^ExecStart=.*|ExecStart=%h/.local/bin/netmiked|' \
	-e 's|^# The Net Mike Daemon.*|# The Net Mike Daemon, as ~/.local/bin/netmiked, for one user: systemctl --user enable --now netmiked|' \
	daemon/netmiked.service.in >"$OUT/netmiked.service"

# =====================================================================================================================
# 5. libnetmike: the hub with its C API
# =====================================================================================================================

step "Packing libnetmike (the C API)"
CAPI_NAME="libnetmike-$VERSION-linux-x86_64"
CAPI="$WORK/capi/$CAPI_NAME"
mkdir -p "$CAPI/lib/pkgconfig" "$CAPI/include"
LIBDIR=$(dirname "$(find "$WORK/install" -name 'libnetmike.so*' | head -1)")
[ -d "$LIBDIR" ] || die "libnetmike was not installed"
cp -a "$LIBDIR"/libnetmike.so* "$CAPI/lib/"
# Wherever it is unpacked: pkg-config puts the folder it finds netmike.pc in for ${pcfiledir}
[ -f "$LIBDIR/pkgconfig/netmike.pc" ] || die "netmike.pc was not installed"
sed -e 's|^prefix=.*|prefix=${pcfiledir}/../..|' -e 's|^libdir=.*|libdir=${prefix}/lib|' \
	-e 's|^includedir=.*|includedir=${prefix}/include|' "$LIBDIR/pkgconfig/netmike.pc" >"$CAPI/lib/pkgconfig/netmike.pc"
cp capi/netmike.h "$CAPI/include/"
cp LICENSE "$CAPI/"
# The same bytes from the same source: names sorted, times and owners fixed
tar --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner -C "$WORK/capi" -cf - "$CAPI_NAME" \
	| gzip -n >"$OUT/$CAPI_NAME.tar.gz"

# =====================================================================================================================
# 6. The app, checksums, and the release's page
# =====================================================================================================================

cp "$APK" "$OUT/netmike-$VERSION.apk"
step "Writing SHA256SUMS and the release page"
FILES=("netmike-$VERSION.apk" "netmiked-$VERSION-x86_64.AppImage" "testhub-$VERSION-x86_64.AppImage"
	"$CAPI_NAME.tar.gz" "netmiked.service")
(cd "$OUT" && sha256sum -- "${FILES[@]}" >SHA256SUMS)
sum_of() { awk -v f="$1" '$2 == f { print $1 }' "$OUT/SHA256SUMS"; }
size_of() { numfmt --to=iec-i --suffix=B "$(stat -c %s "$OUT/$1")"; }
# Links that work both in the repository and as the GitHub release's notes: so not relative
DOWNLOAD="$REPO_URL/releases/download/$TAG"
SOURCE="$REPO_URL/blob/$TAG"
row() { printf '| [%s](%s/%s) | %s | %s |\n' "$1" "$DOWNLOAD" "$1" "$2" "$(size_of "$1")"; }
TODAY=$(date -u +%F)
CHANGES="fastlane/metadata/android/en-US/changelogs/$VERSION_CODE.txt"

{
	if [ "$MODE" = trial ]; then
		printf '> **A TRIAL BUILD, not a release:** built by `publish.sh --trial` from %s.\n\n' \
			"$([ -z "$(git status --porcelain)" ] && echo "commit $COMMIT" || echo "a working tree with changes, on commit $COMMIT")"
	fi
	cat <<-EOF
		# Net Mike $VERSION

		**Released:** $TODAY, from the tag \`$TAG\` (commit \`$COMMIT\`).

	EOF
	if [ -f "$CHANGES" ]; then printf '%s\n\n' "$(cat "$CHANGES")"; fi
	cat <<-EOF
		## Downloads

		From the GitHub release [$TAG]($REPO_URL/releases/tag/$TAG):

		| File | What it is | Size |
		|---|---|---|
	EOF
	row "netmike-$VERSION.apk" "The phone app, for Android 8 or newer (64-bit ARM phones and tablets)"
	row "netmiked-$VERSION-x86_64.AppImage" "\`netmiked\`, the Net Mike Daemon: phones as microphones for every application, through PipeWire"
	row "testhub-$VERSION-x86_64.AppImage" "\`testhub\`: try phones without a game, with a live monitor of their pitch"
	row "$CAPI_NAME.tar.gz" "\`libnetmike\`: the hub as a shared library with a C API, for games ([docs/API.md]($SOURCE/docs/API.md))"
	row "netmiked.service" "A systemd user service for \`netmiked\`, unpacked from the AppImage (see Installing)"
	row "SHA256SUMS" "The SHA-256 of each file, below"
	cat <<-EOF

		## SHA-256

		\`\`\`
		$(cat "$OUT/SHA256SUMS")
		\`\`\`

		## Checking a download

		A file is the one released here if its SHA-256 is the one above. In a terminal, in the folder with the download:

		| System | Command |
		|---|---|
		| Linux | \`sha256sum -c SHA256SUMS --ignore-missing\` (with \`SHA256SUMS\` downloaded too): each file says \`OK\` |
		| Linux, one file | \`sha256sum netmike-$VERSION.apk\` |
		| macOS | \`shasum -a 256 netmike-$VERSION.apk\` |
		| Windows (PowerShell) | \`Get-FileHash netmike-$VERSION.apk -Algorithm SHA256\` (it prints capitals; the letters are the same) |

		Compare all 64 characters. A difference of even one means the file is damaged or is not this release: delete it.

		A checksum shows that a download arrived as it was published. That it was published by Net Mike's author is
		shown by where it comes from. The SHA-256 above are also kept in the repository, in
		[\`releases/$TAG/SHA256SUMS\`]($REPO_URL/blob/master/releases/$TAG/SHA256SUMS), where any change to them shows
		in its history. GitHub shows each download's SHA-256 too, on the release. And the app shows it by the key that
		signed it.

		**The app's signature.** Every Net Mike app is signed with the same key, whose certificate's SHA-256 is:

		    $KEY_SHA256

		With the Android SDK's \`apksigner\`: \`apksigner verify --print-certs netmike-$VERSION.apk\` prints it, after
		"certificate SHA-256 digest". Android itself checks it on every update: it will not install an update
		signed with another key over the app. F-Droid builds the app from the same source and publishes it only if its
		build is identical to this one.

		## Installing

		**The phone app.** Open \`netmike-$VERSION.apk\` on the phone, and allow your browser or file manager to install
		apps when Android asks. Or, with the phone connected over USB: \`adb install -r netmike-$VERSION.apk\`.

		**The AppImages** run on x86-64 Linux with glibc $GLIBC_NEEDED or newer (\`ldd --version\` says which you have).
		Make one executable and run it:

		    chmod +x testhub-$VERSION-x86_64.AppImage
		    ./testhub-$VERSION-x86_64.AppImage

		An AppImage needs FUSE 2 (Debian, Ubuntu: \`libfuse2\`); without it, run it with \`--appimage-extract-and-run\`.

		\`netmiked\` needs PipeWire as the sound server ([daemon/README.md]($SOURCE/daemon/README.md)). To try it, run
		the AppImage. To run it as a service, at every login, unpack it once: the service then runs without FUSE, which
		its security settings would not allow, and in a third of the memory:

		    chmod +x netmiked-$VERSION-x86_64.AppImage
		    ./netmiked-$VERSION-x86_64.AppImage --appimage-extract     # unpacks into squashfs-root/
		    rm -rf ~/.local/lib/netmiked && mkdir -p ~/.local/lib ~/.local/bin
		    mv squashfs-root ~/.local/lib/netmiked
		    ln -sf ~/.local/lib/netmiked/AppRun ~/.local/bin/netmiked
		    install -D -m 644 netmiked.service ~/.config/systemd/user/netmiked.service
		    systemctl --user daemon-reload
		    systemctl --user enable --now netmiked
		    ~/.local/bin/netmiked --pair      # the pairing QR code

		To update it, do the same with the new AppImage, then \`systemctl --user restart netmiked\`.

		**libnetmike** links OpenSSL 3, Opus and Avahi from the system (Debian, Ubuntu: \`libssl3 libopus0
		libavahi-client3\`). \`include/netmike.h\` is its header. Unpacked anywhere, pkg-config finds it with
		\`PKG_CONFIG_PATH=<folder>/lib/pkgconfig pkg-config --cflags --libs netmike\`.

		[All releases]($REPO_URL/blob/master/releases/README.md)
	EOF
} >"$OUT/README.md"

# The page and its checksums in the repository, and the list of all releases, newest first (not for a trial)
if [ "$MODE" = release ]; then
	rm -rf "$PAGE"
	mkdir -p "$PAGE"
	cp "$OUT/README.md" "$OUT/SHA256SUMS" "$PAGE/"
	{
		cat <<-'EOF'
			# Releases

			The files are on GitHub, in [Releases](https://github.com/appleturnover8/karaoke.netmike/releases). Each release's
			page here lists them with their SHA-256, and says how to check a download and how to install.

		EOF
		rows=$(for d in $(ls -d releases/v*/ 2>/dev/null | sed 's|releases/||; s|/$||' | sort -V -r); do
			date=$(sed -n 's/^\*\*Released:\*\* \([0-9-]*\).*/\1/p' "releases/$d/README.md" 2>/dev/null)
			printf '| [Net Mike %s](%s/README.md) | %s | [%s](%s/releases/tag/%s) |\n' "${d#v}" "$d" "${date:-?}" "$d" \
				"$REPO_URL" "$d"
		done)
		if [ -n "$rows" ]; then printf '| Release | Date | Downloads |\n|---|---|---|\n%s\n' "$rows"; else echo "None yet."; fi
	} >releases/README.md
fi

# =====================================================================================================================
# 7. Done, and published
# =====================================================================================================================

step "Built: $OUT"
(cd "$OUT" && ls -l)
echo
cat "$OUT/SHA256SUMS"
if [ "$MODE" = trial ]; then
	echo
	echo "A trial: nothing committed or published. A release: commit, tag $TAG, and run ./publish.sh."
	exit 0
fi
publish
