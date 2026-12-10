# Private storage source review

This review traces the guest document adapter, Linux and Android filesystem
provider, browser IndexedDB provider, service registration, and package
manifest. The report records the reviewed revisions and source fingerprints.

The host chooses each document tree and passes a scoped client into the
application. Both providers validate names and preserve the predecessor
scope as read-only. Linux opens the validated directories and file relative
to directory descriptors and checks ownership and mode. Native compare and
write holds the directory lock through comparison and mutation. Replacements
sync a new 0600 file, rename it, and sync the directory. An unsuccessful
final sync can leave the change visible with its crash durability uncertain.
On Android the application files directory is supplied by the platform.
[Android app-specific files](https://developer.android.com/training/data-storage/app-specific)

The browser provider reads the original IDBFS database schema. Compare and
write reads the current row and applies the mutation in one IndexedDB
transaction. The completion handler settles a successful mutation after
commit and refreshes the writing provider's local view. Other current
providers refresh on a notification when BroadcastChannel is available.
Browser policy still governs the life of the storage bucket.
[Indexed Database API](https://w3c.github.io/IndexedDB/),
[IDBFS v21 provider source](https://raw.githubusercontent.com/emscripten-core/emscripten/3.1.56/src/library_idbfs.js),
[Storage Standard](https://storage.spec.whatwg.org/)

The provider stores plaintext and relies on Linux user permissions, the
Android application sandbox, or the browser origin. The host's decision to
expose a document client grants its scope. Each provider's operation and size
checks protect document format. Trusted callers still control aggregate
storage and the number of active scopes.

A local native integration check exercised scoped storage, read-only predecessor
migration and layout state (`6141cfa03734571b85efb05fd78c0a0ac7ef`). The browser integration check exercised malformed row handling, durable compare
and write, and isolation using Chromium and the original IDBFS store
(`a54bded2e75a214c51c3563f7333a5a178c7`).

The Android predecessor provider opens a named shared preference file when
its corresponding document is absent from the app files directory. It strips
the configured prefix and suffix, validates both names, and bounds the result
by its UTF-8 size. The predecessor participant only reads. The private Android
emulator check seeded previous settings and a previous version of a document.
It confirmed that the document took precedence and that migrated preferences,
UTF-8, theme and output file modes matched the expected application state
(`f8de92c9aef8d9bbf0de296f6be83ccaba7e`).

The manifest follow-up reviewed `8acca46`. Its Storage pin incorporates the
reviewed crypto revision used for account document names. The subsequent
Storage commit `147959f` only records the review. The Private Storage
provider sources matched their review hashes.

The Android host dependency follow-up reviewed `685d60b`.
The shared host resolves app Java classes through the application class
loader on native-created threads. The provider source files matched
their review hashes and the manifest pins match the current cohort.

The package dependency follow-up reviewed `b2e0a46`. The
manifest aligns the exact dependency commits with the shared C bytes
revision. The previously reviewed provider source hashes matched.

The SDK follow-up reviewed `8c57f6d`. The package manifest pins match the
SDK cohort. The existing provider source hashes match the preceding review.

The declaration refresh advances the peer manifest pins for
ziran/host@3e9b517b8be8, ziran/storage@e626bcebd723.

Source follow-up at `e7bb206`. Compared scope.ts with its prior reviewed
fingerprint. The only source change is the import of fixed host or UI
bindings from the canonical core. The called binding, arguments, and
provider implementations are identical.

Verified exact SDK peer pins for ziran/storage@1cb610c4ab74. The storage C
port retains the typed document, account-scope and compare-and-write
contracts used by this module.

The review at `19e928d` followed the scoped transport through C registration,
Lua and ZX value conversion, and the filesystem and browser dispatchers. The
transport uses the runtime's Lua sequence length and enforces the same
16-folder limit as the POSIX provider. The Android provider calls the
read-only Java preferences participant only after a predecessor file is
reported missing in the application files directory.

The native document path operation validates an existing entry's type, owner,
link count and 0600 mode. It allows a new file in a validated scope. The
provider closes the directory descriptor after turning it into a pathname. A
native document library resolves that pathname again and controls file size,
permissions and its write protocol. This operation belongs in the trusted
host. Guests receive the host-mediated document client. The browser and
predecessor scopes reject native path requests.

The Linux sanitizer check exercised native path resolution, the Lua and ZX
scope inputs, the folder limit and a 0600 text round trip
(`e65e13f7cf5fe8a17336c01e0a29fd99bf7c`). The earlier native CLI check exercised
the XDG and override paths, predecessor file reads, directory mode, and
rejection of invalid path and file kinds (`40c6014c326fb164e3ec084186a613c77212`).
The browser provider fixture verified that native path requests fail before
mount setup (`2d2430c048107adaf361e2b91d6ac9d39bcf`).
The Android ARM64 NDK checked the current C client and provider sources
(`a59f1902745044d8746dde18838c26bfe5b1`).

The follow-up at `4a7bcd9` reviewed the dependency on Storage `45c5983`.
Storage now decodes Lua text before constructing a document request or scope
hash. The TypeScript document operations and compare-and-write semantics used
here keep the same wire format and provider ownership. All Private Storage
provider sources matched their preceding fingerprints.

The follow-up at `9d60174` reviewed the dependency on Storage `630e211`.
Private Storage binds `storage.documentClient` for the scoped JSON service.
Storage selects the new frame format only for `storage.localDocuments`.
The Linux UBSan fixture exercised both dependencies through the same scoped
provider. Its checks covered missing records, 0600 files, UTF-8 and embedded
NUL, compare conflicts, replacement, removal, independent scopes and
read-only predecessor files (`dd59593003368a9fca63beb05af690fc60e2`).
The current compiler also built the ZX entry and verified its three exported
declarations (`b55eb2757c8d92734d54205027fe5dd26d9a`).

The manifest follow-up at `38576cfc4bb0` verified the description edit.
All other manifest fields and reviewed source fingerprints matched.

The dependency follow-up at `05b6deaeb029` selects Storage `2317e56`,
the reviewed C browser provider. All other manifest fields and reviewed
source fingerprints matched. Normal linked WebAssembly storage suites matched
the TypeScript reference on 36, 38 and 37 assertions in private Chromium.
