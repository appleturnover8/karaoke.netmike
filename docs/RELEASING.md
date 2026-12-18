# Releasing Net Mike

How to make a release: the phone app, `testhub` and `netmiked` as AppImages, and `libnetmike`, as a
[GitHub release](https://github.com/appleturnover8/karaoke.netmike/releases), with a page that gives the files' SHA-256,
kept in [`releases/`](../releases/README.md). The app's release is also one that
[F-Droid](https://f-droid.org) can publish. F-Droid builds each release from source, checks that its build is identical
to the APK released here, and then publishes that APK, signed with our key. So the same APK comes from both places, and
an update from one installs over the other.

The app's ID is `io.github.appleturnover8.netmike`. Neither it nor the signing key can change once the app is
published: Android would see a different app.

## Once: the release key

Make the key, outside the repository:

    keytool -genkeypair -keystore ~/netmike-release.jks -alias netmike -keyalg RSA -keysize 4096 -validity 10000 \
        -dname "CN=appleturnover8"

Anyone can read the `-dname` in the released APK. **Back up the key and its password**: without them there can be no
more updates.

Describe it in `phoneapp/keystore.properties` (ignored by git; never commit it):

    storeFile=/path/to/netmike-release.jks
    storePassword=...
    keyAlias=netmike
    keyPassword=...

The release build uses the key if that file exists, and the debug key if not. The recipe below needs the SHA-256 of its
certificate, in lower case without colons. `apksigner` (in the Android SDK's `build-tools`) prints it that way:

    apksigner verify --print-certs androidApp-release.apk

## Once: the submodules

F-Droid wants the native libraries as git submodules, not downloads, so that its scanner sees them. These are the
same releases [`NetMikeDeps.cmake`](../cmake/NetMikeDeps.cmake) downloads when the submodules are not checked out:

| Submodule | Repository | Release | Commit |
|---|---|---|---|
| `3rdparty/mbedtls` | https://github.com/Mbed-TLS/mbedtls | 3.6.8 | `82e69999f91126589a28b70dd75b69fbcabe2711` |
| `3rdparty/nlohmann_json` | https://github.com/nlohmann/json | 3.11.3 | `9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03` |
| `3rdparty/libdatachannel` | https://github.com/paullouisageneau/libdatachannel | 0.25.0 | `af4d275e6a61ba3da7ed83dec8d2edb63f51a2bc` |
| `3rdparty/opus` | https://github.com/xiph/opus | 1.5.2 | `ddbe48383984d56acd9e1ab6a090c54ca6b735a6` |

To update a library, change both its submodule and its archive and hash in `NetMikeDeps.cmake`.

## Each release

1. Set the version in [`VERSION`](../VERSION): `x.y.z` on the first line, and `versionCode` on the second, which is
   x * 10000 + y * 100 + z. The build stops if they do not agree.
2. Say what is new in `fastlane/metadata/android/en-US/changelogs/<versionCode>.txt`, in at most 500 characters.
3. Commit, and tag the commit `v<x.y.z>`.
4. With the tag checked out on its branch, and nothing changed or added, run [`publish.sh`](../publish.sh):

       git submodule update --init --recursive
       ./publish.sh

   It checks first that everything it needs is there, and lists what is missing without doing anything: tools,
   libraries, the Android SDK and NDK, the release key, a clean checkout of the tag, and GitHub (`gh`, GitHub's
   command line, logged in with `gh auth login`, with no release of this version there yet, and GitHub's branch
   behind this one). Then it:

   - builds everything from scratch, makes the AppImages (with tools it downloads once, into
     `~/.cache/netmike-publish`, and checks against their SHA-256), signs the app, and checks that the app is signed
     with the release key. The files, `SHA256SUMS` and the release's page (`README.md`) go to `dist/release-v<x.y.z>/`
   - puts the page and `SHA256SUMS` in `releases/v<x.y.z>/`, brings [`releases/README.md`](../releases/README.md) up
     to date, and commits them: "Release <x.y.z>"
   - pushes the branch and the tag to GitHub
   - uploads the files to a draft GitHub release, which only you see, with the page as its text
   - downloads them again, and checks them against `SHA256SUMS`
   - makes the release public

   If publishing stops (the network, say), `./publish.sh --publish-only` carries on from where it stopped, with the
   files built already. `./publish.sh --trial` only builds, from any checkout, into `dist/trial-v<x.y.z>/`.

F-Droid finds the new tag by itself, and takes the APK from the GitHub release.

The builds are reproducible: the same source gives the same files, byte for byte, as long as the tools are the same.

The AppImages need the glibc of the machine that built them, or newer: the release page says which. Build on the
oldest distribution they should run on.

The app's description, icon and screenshots on F-Droid are in
[`fastlane/metadata/android/en-US/`](../fastlane/metadata/android/en-US). F-Droid only looks there.

## Once: submitting the app to F-Droid

Fork [fdroiddata](https://gitlab.com/fdroid/fdroiddata), and in a new branch add this as
`metadata/io.github.appleturnover8.netmike.yml`, with the full hash of the tagged commit and the SHA-256 of the key's
certificate filled in, and the version if it has changed:

```yaml
Categories:
  - Multimedia
License: GPL-3.0-or-later
AuthorName: appleturnover8
AuthorEmail: krt@krt.com.au
SourceCode: https://github.com/appleturnover8/karaoke.netmike
IssueTracker: https://github.com/appleturnover8/karaoke.netmike/issues

AutoName: Net Mike

RepoType: git
Repo: https://github.com/appleturnover8/karaoke.netmike.git
Binaries: https://github.com/appleturnover8/karaoke.netmike/releases/download/v%v/netmike-%v.apk

Builds:
  - versionName: 1.0.2
    versionCode: 10002
    commit: FULL_COMMIT_HASH
    subdir: phoneapp/androidApp
    submodules: true
    sudo:
      - apt-get update
      - apt-get install -y cmake ninja-build
    gradle:
      - yes
    scandelete:
      - 3rdparty/libdatachannel/deps/libsrtp/fuzzer
      - 3rdparty/libdatachannel/deps/usrsctp/fuzzer
      - 3rdparty/mbedtls/framework/data_files
      - 3rdparty/mbedtls/programs/fuzz
    ndk: 29.0.14206865

AllowedAPKSigningKeys: CERTIFICATE_SHA256

AutoUpdateMode: Version
UpdateCheckMode: Tags ^v[0-9.]+$
UpdateCheckData: VERSION|versionCode (\d+)|VERSION|^([\d.]+)
CurrentVersion: 1.0.2
CurrentVersionCode: 10002
```

`scandelete` removes the libraries' test data, which F-Droid's scanner takes for programs. The app does not use it.

Check it with F-Droid's tools, then open a merge request titled "New app: Net Mike" and fill in its checklist:

    fdroid readmeta
    fdroid rewritemeta io.github.appleturnover8.netmike
    fdroid checkupdates --allow-dirty io.github.appleturnover8.netmike
    fdroid lint io.github.appleturnover8.netmike
    fdroid build -v -l io.github.appleturnover8.netmike

F-Droid asks for at least 3 months of public development, or evidence that people use the app. The repository has been
public since 2026-12-04.
