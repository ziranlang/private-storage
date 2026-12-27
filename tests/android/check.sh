#!/bin/sh
# Compile against Android's platform API. Execution requires the physical test device.
set -eu
cd "$(dirname "$0")/../.."
sdk=${ANDROID_HOME:-"$HOME/Android/Sdk"}
classes=$(mktemp -d "${TMPDIR:-/tmp}/private-preferences.XXXXXXXX")
trap 'rm -rf "$classes"' EXIT
javac -J-XX:ActiveProcessorCount=1 -J-Xmx128m --release 11 -encoding UTF-8 \
  -classpath "$sdk/platforms/android-35/android.jar" -d "$classes" \
  java/PredecessorPreferences.java java/PrivatePreferences.java java/RecordingFiles.java tests/android/PreferencesProbe.java

if [ "${1:-}" = --apk ]; then
  tools="$sdk/build-tools/35.0.0"
  platform="$sdk/platforms/android-35/android.jar"
  "$tools/d8" --thread-count 1 --min-api 24 --lib "$platform" --output "$classes" \
    "$classes"/com/ziran/modules/*.class
  "$tools/aapt2" link -I "$platform" --manifest tests/android/AndroidManifest.xml \
    -o "$classes/probe.apk"
  (cd "$classes" && zip -q -0 probe.apk classes.dex)
  "$tools/zipalign" -f 4 "$classes/probe.apk" "$classes/aligned.apk"
  "$tools/apksigner" sign --ks "$HOME/.android/debug.keystore" --ks-key-alias androiddebugkey \
    --ks-pass env:ANDROID_DEBUG_STORE_PASSWORD --v4-signing-enabled false \
    --out "$classes/signed.apk" "$classes/aligned.apk"
  "$tools/apksigner" verify --verbose "$classes/signed.apk"
  "$tools/zipalign" -c 4 "$classes/signed.apk"
  mkdir -p build
  mv "$classes/signed.apk" build/PreferencesProbe.apk
fi
