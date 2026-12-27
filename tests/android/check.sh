#!/bin/sh
# Compile against Android's platform API. Execution requires the physical test device.
set -eu
cd "$(dirname "$0")/../.."
sdk=${ANDROID_HOME:-"$HOME/Android/Sdk"}
classes=$(mktemp -d "${TMPDIR:-/tmp}/private-preferences.XXXXXXXX")
trap 'rm -rf "$classes"' EXIT
javac -J-XX:ActiveProcessorCount=1 -J-Xmx128m --release 11 -encoding UTF-8 \
  -classpath "$sdk/platforms/android-35/android.jar" -d "$classes" \
  java/PredecessorPreferences.java java/PrivatePreferences.java tests/android/PreferencesProbe.java
