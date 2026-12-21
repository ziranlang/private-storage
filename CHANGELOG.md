# Changelog

## [Unreleased]

- Read and write service JSON with the raw `ziran/json` host codec instead of
  the runner's JavaScript `JSON`. Malformed requests fail as before; a reply
  value with no JSON form is now a named error rather than silently omitted.

- Pin `storage c099c5dc`.

- Pin `storage d99f7b37`, `host 48b66f11`.
