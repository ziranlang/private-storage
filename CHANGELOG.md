# Changelog

## [Unreleased]

- Private recording files work on Linux below the app’s data folder, with the same requests and path checks as on Android.

- Read the installed Android application’s package name for explicit intents.

- Read binary recordings in bounded blocks, write clips and repair Android logs in the app’s private no-backup directory.

- Read and edit private preferences and resolve database paths on Android and on Linux with an explicit app ID.

- Read and write service JSON with the raw `ziran/json` host codec instead of
  the runner's JavaScript `JSON`. Malformed requests fail as before; a reply
  value with no JSON form is now a named error rather than silently omitted.

- Open a data folder below folders that the user may not list, on Linux.

- Pin `storage c099c5dc`.

- Pin `storage d99f7b37`, `host 48b66f11`.
