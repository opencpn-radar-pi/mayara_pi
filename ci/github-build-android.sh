#!/usr/bin/env bash
#
# Build the Android plugin (arm64 or armhf) on a GitHub-hosted Ubuntu runner.
#
#   ci/github-build-android.sh arm64|armhf
#
# Replaces ci/circleci-build-android-*.sh, which come from the FE2 template and
# assume the CircleCI image: the NDK under /home/circleci/android-sdk, a pip
# --user cmake, apt packages removed to make room for it. GitHub's runner has
# cmake and the Android SDK with several NDKs already, so all this needs is the
# OpenCPN Android support package (prebuilt wxQt and Qt for each ABI) and the
# NDK the job names in NDK_HOME (default: the runner's latest).

set -euo pipefail

abi="${1:?usage: $0 arm64|armhf}"
case "$abi" in
  arm64)
    toolchain=cmake/android-aarch64-toolchain.cmake
    wx_config=androideabi-qt-arm64
    wxqt_build=build_android_release_64_static_O3
    qt_build=build_arm64/qtbase
    export OCPN_TARGET=android-arm64
    ;;
  armhf)
    toolchain=cmake/android-armhf-toolchain.cmake
    wx_config=androideabi-qt-armhf
    wxqt_build=build_android_release_19_static_O3
    qt_build=build_arm32_19_O3/qtbase
    export OCPN_TARGET=android-armhf
    ;;
  *)
    echo "unknown ABI: $abi" >&2
    exit 1
    ;;
esac

git submodule update --init opencpn-libs

# The NDK. The toolchain files read NDK_HOME.
if [ -z "${NDK_HOME:-}" ]; then
  NDK_HOME="${ANDROID_NDK_LATEST_HOME:-}"
fi
if [ -z "$NDK_HOME" ] || [ ! -d "$NDK_HOME" ]; then
  echo "No NDK found. Installed under ${ANDROID_HOME:-?}/ndk:" >&2
  ls "${ANDROID_HOME:-/nonexistent}/ndk" >&2 || true
  exit 1
fi
export NDK_HOME
echo "Using NDK $NDK_HOME"
ls "${ANDROID_HOME:-/nonexistent}/ndk" || true

# Prebuilt wxQt and Qt for Android, as the FE2 scripts fetch them, but from a
# fixed commit (master's head since 2023-09) rather than whatever master is, so
# the same plugin revision always builds against the same libraries.
ocpn_android_common=0bb3fe2ac79c25ed1a2d7943732203c2a4010035
# A copy left by another build (the CircleCI scripts fetch master) is replaced
# unless it carries this commit's marker.
if [ "$(cat OCPNAndroidCommon-master/.mayara-pin 2>/dev/null)" != "$ocpn_android_common" ]; then
  rm -rf OCPNAndroidCommon-master
  wget -q "https://github.com/bdbcat/OCPNAndroidCommon/archive/$ocpn_android_common.zip" \
    -O OCPNAndroidCommon.zip
  unzip -qq -o OCPNAndroidCommon.zip
  mv "OCPNAndroidCommon-$ocpn_android_common" OCPNAndroidCommon-master
  echo "$ocpn_android_common" >OCPNAndroidCommon-master/.mayara-pin
  rm -f OCPNAndroidCommon.zip
fi

sudo apt-get -q update
sudo apt-get -y -q install gettext

# A tag or the default branch is a release build, anything else debug -- what
# the FE2 scripts meant to do (their test of "$(BUILD_TYPE)" ran a command).
if [ -z "${BUILD_TYPE:-}" ]; then
  # A detached HEAD has no current branch; that must not equal an unknown
  # default branch.
  branch="$(git branch --show-current)"
  default_branch="$(git remote show origin 2>/dev/null |
    sed -n 's/.*HEAD branch: //p')"
  if [ -n "$(git tag --points-at HEAD)" ] ||
    { [ -n "$branch" ] && [ "$branch" = "$default_branch" ]; }; then
    BUILD_TYPE=Release
  else
    BUILD_TYPE=Debug
  fi
fi

rm -rf build
mkdir build
cd build
cmake -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
  -D_wx_selected_config="$wx_config" \
  -DwxQt_Build="$wxqt_build" \
  -DQt_Build="$qt_build" \
  -DOCPN_Android_Common=OCPNAndroidCommon-master \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  ..
make -j"$(nproc)" VERBOSE=1
make package
