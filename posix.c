#define _GNU_SOURCE
#include "../host/services.h"
#include "scope.h"
#include "../json/host.h"
#ifdef __ANDROID__
#include "../host/android.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/file.h>
#endif
#include <sys/stat.h>
#include <unistd.h>

#define FILE_LIMIT PRIVATE_STORAGE_FILE_LIMIT
#define PATH_LIMIT 4096

static ZxValue field(ZxRuntime *runtime, ZxValue object, const char *key) {
  return object.type == ZX_OBJECT ? zx_get(runtime, object, zx_utf8(runtime, key))
                                  : zx_void();
}

static int flag(ZxValue value) {
  return value.type == ZX_BOOLEAN && zx_truth(value);
}

static int equal(ZxValue text, const char *literal) {
  if (text.type != ZX_STRING || text.heap->length != strlen(literal)) {
    return 0;
  }
  for (size_t i = 0; literal[i]; i++) {
    if (text.heap->text[i] != (unsigned char)literal[i]) {
      return 0;
    }
  }
  return 1;
}

static int component(ZxValue value, char name[129]) {
  int valid = value.type == ZX_STRING &&
              zx_private_storage_component(value.heap->text, value.heap->length, name);
#ifdef _WIN32
  return valid && _stricmp(name, ".ziran-private-lock");
#else
  return valid;
#endif
}

/* Replies are raw JSON data. A value with no RFC 8259 form is a defect in
 * this provider: fail with its name instead of dropping it. */
static ZxValue private_storage_wire(ZxRuntime *r, ZxValue data) {
  ZiranJsonHostResult written = ziran_json_host_write(r, data);
  if (written.error) {
    zx_error("private-storage JSON data: %s", written.error);
  }
  return written.value;
}

static ZxValue reply(ZxRuntime *runtime, int ok, const char *key, ZxValue value) {
  ZxValue keys[] = {zx_utf8(runtime, "ok"), zx_utf8(runtime, key ? key : "")};
  ZxValue values[] = {zx_boolean(ok), value};
  return private_storage_wire(runtime, zx_object(runtime, keys, values, key ? 2 : 1));
}

static ZxValue status(ZxRuntime *runtime, int ok) {
  return reply(runtime, ok, NULL, zx_void());
}

static int close_with_errno(int fd, int result) {
  int saved = errno;
  close(fd);
  errno = saved;
  return result;
}

#ifdef _WIN32
#include "windows-storage.h"
#else
/* A folder on the way is only passed: the user may not be allowed to list it. */
#ifdef O_PATH
#define PASS O_PATH
#else
#define PASS O_RDONLY
#endif

static int child_directory(int parent, const char *name, int create, int private,
                           int access) {
  if (create && mkdirat(parent, name, 0700) && errno != EEXIST) {
    return -1;
  }
  int fd = openat(parent, name, access | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) {
    return -1;
  }
  struct stat metadata;
  if (private && (fstat(fd, &metadata) || metadata.st_uid != geteuid() ||
                  (metadata.st_mode & 0777) != 0700)) {
    errno = EACCES;
    return close_with_errno(fd, -1);
  }
  return fd;
}

#ifndef __ANDROID__
static int absolute_directory(const char *path, int create, int private) {
  if (!path || path[0] != '/' || !path[1] || strlen(path) >= PATH_LIMIT) {
    errno = EINVAL;
    return -1;
  }
  char copy[PATH_LIMIT];
  strcpy(copy, path);
  int fd = open("/", PASS | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    return -1;
  }
  char *state = NULL;
  char *name = strtok_r(copy, "/", &state);
  if (!name) {
    errno = EINVAL;
    return close_with_errno(fd, -1);
  }
  while (name) {
    char *next = strtok_r(NULL, "/", &state);
    if (!strcmp(name, ".") || !strcmp(name, "..")) {
      errno = EINVAL;
      return close_with_errno(fd, -1);
    }
    int child =
        child_directory(fd, name, create, private && !next, next ? PASS : O_RDONLY);
    close_with_errno(fd, child);
    if (child < 0) {
      return -1;
    }
    fd = child;
    name = next;
  }
  return fd;
}

static int desktop_directory(const char *name, int create) {
  const char *xdg = getenv("XDG_DATA_HOME");
  char path[PATH_LIMIT];
  if (!xdg || !*xdg) {
    const char *home = getenv("HOME");
    if (!home || !*home ||
        snprintf(path, sizeof path, "%s/.local/share", home) >= (int)sizeof path) {
      errno = ENODEV;
      return -1;
    }
    xdg = path;
  }
  int base = absolute_directory(xdg, create, 0);
  if (base < 0) {
    return -1;
  }
  return close_with_errno(base, child_directory(base, name, create, 1, O_RDONLY));
}
#endif

static int tree_root(ZxRuntime *runtime, ZxValue tree, int predecessor, int create) {
#ifdef __ANDROID__
  const char *xdg = getenv("XDG_DATA_HOME");
  (void)runtime;
  (void)tree;
  (void)predecessor;
  (void)create;
  // Android may expose this sandbox through an alias such as /data/user/0.
  char *resolved = xdg ? realpath(xdg, NULL) : NULL;
  if (!resolved) {
    errno = ENODEV;
    return -1;
  }
  int fd = open(resolved, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  free(resolved);
  return fd;
#else
  if (predecessor) {
    return open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  }
  char name[129], override[129];
  if (!component(field(runtime, tree, "desktopDirectory"), name)) {
    errno = EINVAL;
    return -1;
  }
  if (component(field(runtime, tree, "desktopOverride"), override)) {
    const char *selected = getenv(override);
    if (selected && *selected) {
      return absolute_directory(selected, create, 1);
    }
  }
  return desktop_directory(name, create);
#endif
}
#endif

static int open_scope(ZxRuntime *runtime, ZxValue envelope, int predecessor,
                      int create) {
  ZxValue folders = field(runtime, envelope, "folders");
  if (folders.type != ZX_ARRAY ||
      folders.heap->length > PRIVATE_STORAGE_DIRECTORY_LIMIT ||
      (predecessor && folders.heap->length)) {
    errno = EINVAL;
    return -1;
  }
  char names[PRIVATE_STORAGE_DIRECTORY_LIMIT][129];
  for (size_t i = 0; i < folders.heap->length; i++) {
    if (!component(folders.heap->items[i], names[i])) {
      errno = EINVAL;
      return -1;
    }
  }
  int fd = tree_root(runtime, field(runtime, envelope, "tree"), predecessor, create);
  for (size_t i = 0; fd >= 0 && i < folders.heap->length; i++) {
    fd = close_with_errno(fd, child_directory(fd, names[i], create, 1, O_RDONLY));
  }
  return fd;
}

#ifndef _WIN32
static int private_file(const struct stat *metadata, int predecessor) {
  return S_ISREG(metadata->st_mode) && metadata->st_uid == geteuid() &&
         metadata->st_nlink == 1 && (predecessor || (metadata->st_mode & 0777) == 0600);
}

static int regular(int directory, const char *name, int predecessor) {
  int fd = openat(directory, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    return -1;
  }
  struct stat metadata;
  if (fstat(fd, &metadata) || !private_file(&metadata, predecessor) ||
      metadata.st_size < 0 || metadata.st_size > FILE_LIMIT) {
    errno = EACCES;
    return close_with_errno(fd, -1);
  }
  return fd;
}

/* The path of a directory opened and validated by the provider. */
static size_t directory_path(int directory, char path[PATH_LIMIT]) {
  char link[64];
  snprintf(link, sizeof link, "/proc/self/fd/%d", directory);
  ssize_t length = readlink(link, path, PATH_LIMIT);
  if (length <= 0 || length >= PATH_LIMIT || path[0] != '/') {
    return 0;
  }
  path[length] = 0;
  return (size_t)length;
}

static size_t private_parent(int directory, const char *name, char path[PATH_LIMIT]) {
  struct stat metadata;
  if (fstatat(directory, name, &metadata, AT_SYMLINK_NOFOLLOW) == 0) {
    if (!private_file(&metadata, 0)) {
      return 0;
    }
  } else if (errno != ENOENT) {
    return 0;
  }

  size_t length = directory_path(directory, path);
  return length + strlen(name) + 2 > PATH_LIMIT ? 0 : length;
}

static ZxValue document_path(ZxRuntime *runtime, int directory, const char *name) {
  char path[PATH_LIMIT];
  size_t length = private_parent(directory, name, path);
  if (!length) {
    return status(runtime, 0);
  }
  size_t name_length = strlen(name);
  path[length++] = '/';
  memcpy(path + length, name, name_length + 1);
  return reply(runtime, 1, "path", zx_utf8(runtime, path));
}

#endif

static void forget(char *bytes, size_t length) {
  volatile char *destination = bytes;
  while (length--) {
    *destination++ = 0;
  }
  free(bytes);
}

// Returns 1 for a complete read, 0 for missing, and -1 for an unreadable file.
static int read_text(int directory, const char *name, int predecessor, char **output,
                     size_t *length) {
  int fd = regular(directory, name, predecessor);
  if (fd < 0) {
    return errno == ENOENT ? 0 : -1;
  }
  char *bytes = malloc(FILE_LIMIT + 1);
  if (!bytes) {
    return close_with_errno(fd, -1);
  }
  size_t used = 0;
  while (used <= FILE_LIMIT) {
    ssize_t count = read(fd, bytes + used, FILE_LIMIT + 1 - used);
    if (count == 0) {
      close(fd);
      *output = bytes;
      *length = used;
      return 1;
    }
    if (count < 0 && errno != EINTR) {
      break;
    }
    if (count > 0) {
      used += (size_t)count;
    }
  }
  forget(bytes, used);
  return close_with_errno(fd, -1);
}

static ZxValue checked_text(ZxRuntime *runtime, const char *bytes, size_t length) {
  ZxValue text = zx_utf8_bytes(runtime, bytes ? bytes : "", length);
  size_t checked;
  char *encoded = zx_to_utf8_bytes(runtime, text, &checked);
  int ok = length == checked && (!length || !memcmp(bytes, encoded, length));
  forget(encoded, checked);
  return ok ? text : zx_void();
}

static ZxValue read_reply(ZxRuntime *runtime, int result, const char *bytes,
                          size_t length) {
  if (result < 0) {
    return status(runtime, 0);
  }
  ZxValue text = checked_text(runtime, bytes, length);
  if (text.type != ZX_STRING) {
    return status(runtime, 0);
  }
  ZxValue keys[] = {zx_utf8(runtime, "ok"), zx_utf8(runtime, "missing"),
                    zx_utf8(runtime, "text")};
  ZxValue values[] = {zx_boolean(1), zx_boolean(!result), text};
  return private_storage_wire(runtime, zx_object(runtime, keys, values, 3));
}

static int write_text(ZxRuntime *runtime, int directory, const char *name,
                      const char *bytes, size_t length) {
  unsigned char random[16];
  if (length > FILE_LIMIT || !runtime->random_bytes ||
      !runtime->random_bytes(runtime->host, random, sizeof random)) {
    return 0;
  }
  char temporary[48] = ".ziran-write-";
  for (size_t i = 0; i < sizeof random; i++) {
    snprintf(temporary + 13 + i * 2, 3, "%02x", random[i]);
  }
#ifdef _WIN32
  return write_windows(directory, name, temporary, bytes, length);
#else
  int fd = openat(directory, temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    return 0;
  }
  size_t used = 0;
  while (used < length) {
    ssize_t count = write(fd, bytes + used, length - used);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      break;
    }
    used += (size_t)count;
  }
  int ok = used == length && !fchmod(fd, 0600) && !fsync(fd);
  if (close(fd)) {
    ok = 0;
  }
  ok = ok && !renameat(directory, temporary, directory, name) && !fsync(directory);
  if (!ok) {
    unlinkat(directory, temporary, 0);
  }
  return ok;
#endif
}

static ZxValue modify_locked(ZxRuntime *runtime, int directory, const char *name,
                             ZxValue text, ZxValue old, int absent, int compare,
                             int remove) {
  int exists;
  if (compare) {
    char *current = NULL;
    size_t length = 0;
    exists = read_text(directory, name, 0, &current, &length);
    int matches = exists == 0 && absent;
    if (exists == 1 && !absent) {
      size_t wanted_length;
      char *wanted = zx_to_utf8_bytes(runtime, old, &wanted_length);
      matches = length == wanted_length && !memcmp(current, wanted, length);
      forget(wanted, wanted_length);
    }
    forget(current, length);
    if (exists < 0) {
      return status(runtime, 0);
    }
    if (!matches) {
      return reply(runtime, 1, "conflict", zx_boolean(1));
    }
  } else {
    int fd = regular(directory, name, 0);
    exists = fd >= 0;
    if (exists) {
      close(fd);
    } else if (errno != ENOENT) {
      return status(runtime, 0);
    }
  }
  if (remove) {
#ifdef _WIN32
    return status(runtime, !exists || remove_windows(directory, name));
#else
    return status(runtime,
                  !exists || (!unlinkat(directory, name, 0) && !fsync(directory)));
#endif
  }
  size_t length;
  char *bytes = zx_to_utf8_bytes(runtime, text, &length);
  int ok = write_text(runtime, directory, name, bytes, length);
  forget(bytes, length);
  return status(runtime, ok);
}

#ifndef _WIN32
static int lock_directory(int directory) {
  int locked;
  do {
    locked = flock(directory, LOCK_EX);
  } while (locked && errno == EINTR);
  return !locked;
}
#endif

static ZxValue compare_and_modify(ZxRuntime *runtime, int directory, const char *name,
                                  ZxValue request, int compare, int remove) {
  ZxValue text = field(runtime, request, "text");
  ZxValue expected = field(runtime, request, "expected");
  ZxValue missing = field(runtime, expected, "missing");
  ZxValue old = field(runtime, expected, "text");
  int absent = flag(missing);
  if ((!remove && text.type != ZX_STRING) ||
      (compare && !(absent ? old.type == ZX_VOID
                           : missing.type == ZX_VOID && old.type == ZX_STRING))) {
    return status(runtime, 0);
  }
#ifdef _WIN32
  HANDLE lock = lock_windows(directory);
  if (lock == INVALID_HANDLE_VALUE) {
    return status(runtime, 0);
  }
#else
  if (!lock_directory(directory)) {
    return status(runtime, 0);
  }
#endif
  ZxValue result =
      modify_locked(runtime, directory, name, text, old, absent, compare, remove);
#ifdef _WIN32
  CloseHandle(lock);
#endif
  return result;
}

#ifdef __ANDROID__
typedef struct {
  ZxJavaService *predecessor;
  ZxJavaService *preferences;
  ZxJavaService *recording;
} AndroidStorage;

static void dispose_android_storage(void *context) {
  AndroidStorage *storage = context;
  zx_java_dispose(storage->recording);
  zx_java_dispose(storage->preferences);
  zx_java_dispose(storage->predecessor);
  free(storage);
}

static ZxValue read_preference(ZxRuntime *runtime, ZxJavaService *service,
                               ZxValue envelope, const char *name) {
  ZxValue tree = field(runtime, envelope, "tree");
  ZxValue source = field(runtime, tree, "androidPredecessor");
  if (source.type == ZX_VOID) {
    return read_reply(runtime, 0, NULL, 0);
  }
  char file[129], prefix[129], suffix[129];
  if (!component(field(runtime, source, "file"), file) ||
      !component(field(runtime, source, "prefix"), prefix) ||
      !component(field(runtime, source, "suffix"), suffix)) {
    return status(runtime, 0);
  }
  size_t length = strlen(name), head = strlen(prefix), tail = strlen(suffix);
  if (length <= head + tail || strncmp(name, prefix, head) ||
      strcmp(name + length - tail, suffix)) {
    return read_reply(runtime, 0, NULL, 0);
  }
  ZxValue keys[] = {zx_utf8(runtime, "file"), zx_utf8(runtime, "key")};
  ZxValue values[] = {zx_utf8(runtime, file),
                      zx_utf8_bytes(runtime, name + head, length - head - tail)};
  ZxValue request = private_storage_wire(runtime, zx_object(runtime, keys, values, 2));
  ZxValue reply = zx_java_call(runtime, service, request);
  return reply.type == ZX_STRING ? reply : status(runtime, 0);
}
#endif

#if defined(__linux__) && !defined(__ANDROID__)
#include "linux-preferences.h"
#include "linux-recordings.h"
#endif

static ZxValue call(ZxRuntime *runtime, void *context, ZxValue input) {
#ifndef __ANDROID__
  (void)context;
#endif
  ZiranJsonHostResult parsed = ziran_json_host_read(runtime, input);
  if (parsed.error) {
    return status(runtime, 0);
  }
  ZxValue envelope = parsed.value;
#ifdef __ANDROID__
  AndroidStorage *storage = context;
  if (field(runtime, envelope, "recording").type != ZX_VOID) {
    if (envelope.heap->length == 1) {
      ZxValue result = zx_java_call(runtime, storage->recording, input);
      if (result.type == ZX_STRING) {
        return result;
      }
    }
    return reply(runtime, 0, "error",
                 zx_utf8(runtime, "Invalid recording request or unavailable provider"));
  }
  // Scoped transports always wrap their operation in request. Never unwrap a
  // preference command from one, even if its predecessor flag is false.
  if (field(runtime, envelope, "preferences").type != ZX_VOID) {
    if (envelope.heap->length != 1) {
      return status(runtime, 0);
    }
    ZxValue result = zx_java_call(runtime, storage->preferences, input);
    return result.type == ZX_STRING ? result : status(runtime, 0);
  }
#elif defined(__linux__)
  ZxValue recording = field(runtime, envelope, "recording");
  if (recording.type != ZX_VOID) {
    return envelope.heap->length == 1 && recording.type == ZX_OBJECT
               ? linux_recording(runtime, recording)
               : recording_error(runtime, "Invalid recording request");
  }
  ZxValue preferences = field(runtime, envelope, "preferences");
  if (preferences.type != ZX_VOID) {
    return envelope.heap->length == 1 && preferences.type == ZX_OBJECT &&
                   bounded_wire(runtime, input)
               ? linux_preferences(runtime, preferences)
               : status(runtime, 0);
  }
#endif
  ZxValue request = field(runtime, envelope, "request");
  ZxValue operation = field(runtime, request, "op");
  int predecessor = flag(field(runtime, envelope, "predecessor"));
  int ready = equal(operation, "ready"), reading = equal(operation, "read");
  int path = equal(operation, "documentPath");
  int compare = equal(operation, "casWrite") || equal(operation, "casRemove");
  int remove = equal(operation, "remove") || equal(operation, "casRemove");
  int mutate = compare || remove || equal(operation, "write");
  char name[129];
  if ((!ready && !component(field(runtime, request, "name"), name)) ||
      (!ready && !reading && ((!mutate && !path) || predecessor))) {
    return status(runtime, 0);
  }
  int directory = open_scope(runtime, envelope, predecessor,
                             path || (mutate && (!remove || compare)));
  if (ready) {
    int ok = directory >= 0 || errno == ENOENT;
    if (directory >= 0) {
      close(directory);
    }
    return reply(runtime, ok, "ready", zx_boolean(ok));
  }
  if (directory < 0) {
    return reading ? read_reply(runtime, errno == ENOENT ? 0 : -1, NULL, 0)
                   : status(runtime, remove && !compare && errno == ENOENT);
  }
  ZxValue result;
  if (path) {
    result = document_path(runtime, directory, name);
  } else if (reading) {
    size_t length = 0;
    char *bytes = NULL;
    int read = read_text(directory, name, predecessor, &bytes, &length);
#ifdef __ANDROID__
    if (read == 0 && predecessor) {
      close(directory);
      return read_preference(runtime, storage->predecessor, envelope, name);
    }
#endif
    result = read_reply(runtime, read, bytes, length);
    forget(bytes, length);
  } else {
    result = compare_and_modify(runtime, directory, name, request, compare, remove);
  }
  close(directory);
  return result;
}

void zx_private_storage_prepare(ZxRuntime *runtime, void *platform) {
#ifdef __ANDROID__
  AndroidStorage *storage = malloc(sizeof(*storage));
  if (!storage) {
    zx_error("cannot allocate Android private storage");
  }
  storage->predecessor =
      zx_java_service(platform, "com/ziran/modules/PredecessorPreferences");
  storage->recording = zx_java_service(platform, "com/ziran/modules/RecordingFiles");
  storage->preferences =
      zx_java_service(platform, "com/ziran/modules/PrivatePreferences");
  zx_register_service(runtime, "private-storage", call, storage,
                      dispose_android_storage);
#else
  (void)platform;
  zx_register_service(runtime, "private-storage", call, NULL, NULL);
#endif
}
