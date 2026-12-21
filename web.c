#include "platform/web/service.h"
#include "scope.h"
#include "../json/host.h"

#include <emscripten.h>
#include <inttypes.h>
#include <stdlib.h>

enum { OPENING, READY, FAILED };

enum { PENDING, DONE, REJECTED, CONFLICT };

enum {
  NAME_SIZE = PRIVATE_STORAGE_NAME_LIMIT + 1,
  PATH_SIZE = (PRIVATE_STORAGE_DIRECTORY_LIMIT + 2) * NAME_SIZE + 1,
  FILE_MODE = 0100600,
  DIRECTORY_MODE = 0040700,
  KIND_MASK = 0170000,
  SETTLED_KEEP = 4096
};

typedef struct {
  int mode;
  ptrdiff_t length;
  char *bytes;
} Row;

typedef struct {
  char name[NAME_SIZE];
  Row row;
} File;

typedef struct {
  File *items;
  size_t count, capacity;
} Files;

typedef struct Snapshot Snapshot;

struct Snapshot {
  Snapshot *next;
  char *directory;
  int state;
  Files files;
};

typedef struct Mount Mount;

struct Mount {
  Mount *next;
  char name[NAME_SIZE + 1];
  int state;
  Snapshot *snapshots;
};

typedef struct {
  Snapshot *snapshot;
  Files files;
  char name[NAME_SIZE];
} Scan;

typedef struct Write Write;

struct Write {
  Write *next, **previous;
  Mount *mount;
  Snapshot *snapshot;
  uint64_t id;
  int expectation, outcome;
  char *expected;
  size_t expected_length;
  Row replacement, result;
  int has_result;
  size_t parent_end;
  char name[NAME_SIZE];
  char path[PATH_SIZE];
};

typedef struct {
  uint64_t id;
  int state;
} Status;

static struct {
  Mount *mounts;
  Write *pending;
  Status settled[SETTLED_KEEP];
  size_t settled_next, active;
  uint64_t sequence;
  int disposed;
  uint16_t *request, *response;
  size_t request_capacity, response_capacity;
} store;

extern void zx_private_storage_adapter_init(void);
extern int zx_private_storage_adapter_mount(Mount *, const char *, int);
extern void zx_private_storage_adapter_close(void);
extern int zx_private_storage_adapter_scan(Mount *, Scan *, const char *, size_t);
extern int zx_private_storage_adapter_write(Mount *, Write *, const char *, size_t);
extern void zx_private_storage_adapter_directory(Write *, const char *, size_t);
extern void zx_private_storage_adapter_put(Write *, const char *, size_t, int,
                                           const char *, size_t);
extern void zx_private_storage_adapter_remove(Write *, const char *);
extern void zx_private_storage_adapter_abort(Write *);
extern void zx_private_storage_adapter_post(const char *, const char *);

static void *resize(void *memory, size_t count, size_t unit) {
  void *result = realloc(memory, count * unit);
  if (!result) {
    abort();
  }
  return result;
}

static void *allocate(size_t size) {
  void *result = calloc(1, size);
  if (!result) {
    abort();
  }
  return result;
}

// IndexedDB copies each eligible Uint8Array into a row buffer owned by C.
EMSCRIPTEN_KEEPALIVE char *zx_private_storage_web_row_bytes(size_t length) {
  return resize(NULL, length ? length : 1, 1);
}

static void clear_files(Files *files) {
  for (size_t i = 0; i < files->count; i++) {
    free(files->items[i].row.bytes);
  }
  free(files->items);
}

static void clear_mounts(void) {
  while (store.mounts) {
    Mount *mount = store.mounts;
    store.mounts = mount->next;
    while (mount->snapshots) {
      Snapshot *snapshot = mount->snapshots;
      mount->snapshots = snapshot->next;
      clear_files(&snapshot->files);
      free(snapshot->directory);
      free(snapshot);
    }
    free(mount);
  }
}

static void transaction_finished(void) {
  if (!--store.active && store.disposed) {
    clear_mounts();
  }
}

// Cursor order and strcmp agree for the accepted ASCII names.
static size_t find_file(const Files *files, const char *name) {
  size_t low = 0, high = files->count;
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (strcmp(files->items[middle].name, name) < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

static int has_file(const Files *files, size_t index, const char *name) {
  return index < files->count && !strcmp(files->items[index].name, name);
}

static void insert_file(Files *files, size_t index, const char *name, Row row) {
  if (files->count == files->capacity) {
    files->capacity = files->capacity ? files->capacity * 2 : 8;
    files->items = resize(files->items, files->capacity, sizeof *files->items);
  }
  File *item = files->items + index;
  memmove(item + 1, item, (files->count - index) * sizeof *item);
  strcpy(item->name, name);
  item->row = row;
  files->count++;
}

static void update_file(Files *files, const char *name, int present, Row row) {
  size_t index = find_file(files, name);
  if (has_file(files, index, name)) {
    File *item = files->items + index;
    free(item->row.bytes);
    if (present) {
      item->row = row;
    } else {
      memmove(item, item + 1, (--files->count - index) * sizeof *item);
    }
  } else if (present) {
    insert_file(files, index, name, row);
  }
}

static Mount *find_mount(const char *name) {
  Mount *mount = store.mounts;
  while (mount && strcmp(mount->name, name)) {
    mount = mount->next;
  }
  return mount;
}

static Snapshot *find_snapshot(Mount *mount, const char *directory) {
  Snapshot *snapshot = mount->snapshots;
  while (snapshot && strcmp(snapshot->directory, directory)) {
    snapshot = snapshot->next;
  }
  return snapshot;
}

static void scan_directory(Mount *mount, Snapshot *snapshot) {
  if (mount->state != READY || store.disposed) {
    return;
  }
  Scan *scan = allocate(sizeof *scan);
  scan->snapshot = snapshot;
  if (zx_private_storage_adapter_scan(mount, scan, snapshot->directory,
                                      PRIVATE_STORAGE_FILE_LIMIT)) {
    store.active++;
  } else {
    snapshot->state = FAILED;
    free(scan);
  }
}

EMSCRIPTEN_KEEPALIVE void zx_private_storage_web_mounted(Mount *mount, int ok) {
  mount->state = ok ? READY : FAILED;
  for (Snapshot *s = mount->snapshots; s; s = s->next) {
    scan_directory(mount, s);
  }
}

EMSCRIPTEN_KEEPALIVE void zx_private_storage_web_invalidate(Mount *mount, int key) {
  size_t length = zx_web_text_length(key);
  uint16_t units[PATH_SIZE];
  if (length >= PATH_SIZE) {
    zx_web_text_release(key);
    return;
  }
  zx_web_text_units(key, units);
  zx_web_text_release(key);
  char directory[PATH_SIZE];
  for (size_t i = 0; i < length; i++) {
    if (!units[i] || units[i] > 127) {
      return;
    }
    directory[i] = (char)units[i];
  }
  directory[length] = 0;
  Snapshot *snapshot = find_snapshot(mount, directory);
  if (snapshot) {
    scan_directory(mount, snapshot);
  }
}

// A positive result skips the subdirectory, -1 accepts a file, and 0 ignores it.
EMSCRIPTEN_KEEPALIVE int zx_private_storage_web_scan_key(Scan *scan, int key) {
  size_t length = zx_web_text_length(key);
  uint16_t small[NAME_SIZE];
  uint16_t *units = length <= NAME_SIZE ? small : resize(NULL, length, sizeof *units);
  zx_web_text_units(key, units);
  zx_web_text_release(key);
  size_t first = 0;
  while (first < length && units[first] != '/') {
    first++;
  }
  int result = first < length ? (int)first + 1
               : zx_private_storage_component(units, length, scan->name) ? -1
                                                                         : 0;
  if (units != small) {
    free(units);
  }
  return result;
}

EMSCRIPTEN_KEEPALIVE void
zx_private_storage_web_scan_row(Scan *scan, int mode, char *bytes, ptrdiff_t length) {
  insert_file(&scan->files, scan->files.count, scan->name, (Row){mode, length, bytes});
}

EMSCRIPTEN_KEEPALIVE void zx_private_storage_web_scanned(Scan *scan, int ok) {
  Snapshot *snapshot = scan->snapshot;
  snapshot->state = ok ? READY : FAILED;
  if (ok) {
    clear_files(&snapshot->files);
    snapshot->files = scan->files;
  } else {
    clear_files(&scan->files);
  }
  free(scan);
  transaction_finished();
}

static int regular(Row row, int predecessor) {
  return row.length >= 0 && (size_t)row.length <= PRIVATE_STORAGE_FILE_LIMIT &&
         (row.mode & KIND_MASK) == (FILE_MODE & KIND_MASK) &&
         (predecessor || (row.mode & 0777) == (FILE_MODE & 0777));
}

static void put(Write *write, size_t end, Row row) {
  zx_private_storage_adapter_put(write, write->path, end, row.mode, row.bytes,
                                 (size_t)row.length);
}

static void advance_write(Write *write) {
  const char *next = strchr(write->path + write->parent_end + 1, '/');
  if (next) {
    write->parent_end = (size_t)(next - write->path);
    zx_private_storage_adapter_directory(write, write->path, write->parent_end);
  } else {
    put(write, strlen(write->path), write->replacement);
  }
}

EMSCRIPTEN_KEEPALIVE void zx_private_storage_web_directory(Write *write, int present,
                                                           double mode) {
  if (present && mode != DIRECTORY_MODE) {
    zx_private_storage_adapter_abort(write);
    return;
  }
  if (!present) {
    put(write, write->parent_end, (Row){.mode = DIRECTORY_MODE});
  }
  advance_write(write);
}

enum { UNCONDITIONAL, MISSING, MATCH_TEXT, IMPOSSIBLE };

EMSCRIPTEN_KEEPALIVE void zx_private_storage_web_compare(Write *write, int present,
                                                         int mode, char *bytes,
                                                         ptrdiff_t length) {
  Row current = {mode, length, bytes};
  if (present && !regular(current, 0)) {
    free(bytes);
    zx_private_storage_adapter_abort(write);
    return;
  }
  int matches = write->expectation == UNCONDITIONAL ||
                (write->expectation == MISSING && !present) ||
                (write->expectation == MATCH_TEXT && present &&
                 (size_t)length == write->expected_length &&
                 (!length || !memcmp(bytes, write->expected, (size_t)length)));
  if (!matches) {
    write->outcome = CONFLICT;
    write->result = current;
    write->has_result = present;
    return;
  }
  free(bytes);
  if (write->replacement.bytes) {
    advance_write(write);
  } else {
    zx_private_storage_adapter_remove(write, write->path);
  }
}

static void free_write(Write *write) {
  free(write->expected);
  free(write->replacement.bytes);
  free(write->result.bytes);
  free(write);
}

EMSCRIPTEN_KEEPALIVE void zx_private_storage_web_settled(Write *write, int ok) {
  int outcome = ok ? write->outcome : REJECTED;
  if (ok && !store.disposed) {
    if (outcome == DONE) {
      write->result = write->replacement;
      write->has_result = write->replacement.bytes != NULL;
      write->replacement.bytes = NULL;
    }
    update_file(&write->snapshot->files, write->name, write->has_result, write->result);
    write->result.bytes = NULL;
    if (outcome == DONE) {
      zx_private_storage_adapter_post(write->mount->name, write->snapshot->directory);
    }
  }
  store.settled[store.settled_next] = (Status){write->id, outcome};
  store.settled_next = (store.settled_next + 1) % SETTLED_KEEP;
  *write->previous = write->next;
  if (write->next) {
    write->next->previous = write->previous;
  }
  free_write(write);
  transaction_finished();
}

static int literal(ZxValue value, const char *text) {
  if (value.type != ZX_STRING || value.heap->length != strlen(text)) {
    return 0;
  }
  for (size_t i = 0; text[i]; i++) {
    if (value.heap->text[i] != (unsigned char)text[i]) {
      return 0;
    }
  }
  return 1;
}

static ZxValue field(ZxValue object, const char *key) {
  if (object.type == ZX_OBJECT) {
    for (size_t i = 0; i < object.heap->length; i++) {
      if (literal(object.heap->keys[i], key)) {
        return object.heap->items[i];
      }
    }
  }
  return zx_void();
}

static int flag(ZxValue value) {
  return value.type == ZX_BOOLEAN && zx_truth(value);
}

static ZxValue response(ZxRuntime *r, int ok, const char *key, ZxValue value) {
  ZxValue keys[] = {zx_utf8(r, "ok"), key ? zx_utf8(r, key) : zx_void()};
  ZxValue values[] = {zx_boolean(ok), value};
  return zx_object(r, keys, values, key ? 2 : 1);
}

static ZxValue failed(ZxRuntime *r) {
  return response(r, 0, NULL, zx_void());
}

static ZxValue status(ZxRuntime *r, ZxValue id) {
  if (id.type != ZX_STRING || !id.heap->length || id.heap->text[0] == '0') {
    return failed(r);
  }
  uint64_t number = 0;
  for (size_t i = 0; i < id.heap->length; i++) {
    unsigned digit = id.heap->text[i] - (unsigned)'0';
    if (digit > 9 || number > (UINT64_MAX - digit) / 10) {
      return failed(r);
    }
    number = number * 10 + digit;
  }
  if (number > store.sequence) {
    return failed(r);
  }
  for (Write *write = store.pending; write; write = write->next) {
    if (write->id == number) {
      return response(r, 1, "state", zx_utf8(r, "pending"));
    }
  }
  static const char *states[] = {"pending", "done", "failed", "conflict"};
  for (size_t i = 1; i <= SETTLED_KEEP; i++) {
    Status item = store.settled[(store.settled_next + SETTLED_KEEP - i) % SETTLED_KEEP];
    if (!item.id) {
      break;
    }
    if (item.id == number) {
      return response(r, 1, "state", zx_utf8(r, states[item.state]));
    }
  }
  return failed(r);
}

static int same_text(ZxValue a, ZxValue b) {
  return a.heap->length == b.heap->length &&
         !memcmp(a.heap->text, b.heap->text, a.heap->length * sizeof(uint16_t));
}

static ZxValue read_file(ZxRuntime *r, Snapshot *snapshot, const char *name,
                         int predecessor) {
  size_t index = find_file(&snapshot->files, name);
  int missing = !has_file(&snapshot->files, index, name);
  ZxValue text;
  if (missing) {
    text = zx_utf8(r, "");
  } else {
    Row row = snapshot->files.items[index].row;
    if (!regular(row, predecessor)) {
      return failed(r);
    }
    text = zx_utf8_bytes(r, row.bytes, (size_t)row.length);
    // The runtime decoder replaces malformed bytes. A round trip distinguishes
    // replacement from a literal U+FFFD while preserving a leading BOM.
    for (size_t i = 0; i < text.heap->length; i++) {
      if (text.heap->text[i] == 0xfffd) {
        size_t length;
        char *bytes = zx_to_utf8_bytes(r, text, &length);
        int valid = length == (size_t)row.length && !memcmp(bytes, row.bytes, length);
        free(bytes);
        if (!valid) {
          return failed(r);
        }
        break;
      }
    }
  }
  ZxValue keys[] = {zx_utf8(r, "ok"), zx_utf8(r, "missing"), zx_utf8(r, "text")};
  ZxValue values[] = {zx_boolean(1), zx_boolean(missing), text};
  return zx_object(r, keys, values, 3);
}

static ZxValue change(ZxRuntime *r, Mount *mount, Snapshot *snapshot, const char *name,
                      ZxValue request, int remove, int compare) {
  ZxValue text = field(request, "text");
  ZxValue expected = field(request, "expected");
  ZxValue missing = field(expected, "missing");
  ZxValue previous = field(expected, "text");
  int expect_missing = flag(missing) && previous.type == ZX_VOID;
  if ((!remove && text.type != ZX_STRING) ||
      (compare && !expect_missing &&
       (missing.type != ZX_VOID || previous.type != ZX_STRING))) {
    return failed(r);
  }
  Write *write = allocate(sizeof *write);
  write->mount = mount;
  write->snapshot = snapshot;
  write->outcome = DONE;
  write->parent_end = strlen(mount->name);
  strcpy(write->name, name);
  snprintf(write->path, sizeof write->path, "%s/%s", snapshot->directory, name);
  if (!remove) {
    size_t length;
    char *bytes = zx_to_utf8_bytes(r, text, &length);
    write->replacement = (Row){FILE_MODE, 0, bytes};
    if (length > PRIVATE_STORAGE_FILE_LIMIT) {
      free_write(write);
      return failed(r);
    }
    write->replacement.length = (ptrdiff_t)length;
  }
  if (compare && expect_missing) {
    write->expectation = MISSING;
  } else if (compare) {
    write->expected = zx_to_utf8_bytes(r, previous, &write->expected_length);
    // Valid UTF-8 cannot match an expectation containing a lone surrogate.
    ZxValue roundtrip = zx_utf8_bytes(r, write->expected, write->expected_length);
    write->expectation = same_text(previous, roundtrip) ? MATCH_TEXT : IMPOSSIBLE;
  }
  if (!zx_private_storage_adapter_write(mount, write, write->path,
                                        PRIVATE_STORAGE_FILE_LIMIT)) {
    free_write(write);
    return failed(r);
  }
  store.active++;
  write->id = ++store.sequence;
  write->next = store.pending;
  write->previous = &store.pending;
  if (store.pending) {
    store.pending->previous = &write->next;
  }
  store.pending = write;
  char id[32];
  snprintf(id, sizeof id, "%" PRIu64, write->id);
  return response(r, 1, "id", zx_utf8(r, id));
}

static ZxValue dispatch(ZxRuntime *r, ZxValue value) {
  ZxValue request = field(value, "request");
  ZxValue op = field(request, "op");
  ZxValue root = field(field(value, "tree"), "browserMount");
  ZxValue folders = field(value, "folders");
  char directory[PATH_SIZE] = "/";
  if (request.type != ZX_OBJECT || literal(op, "documentPath") ||
      root.type != ZX_STRING || !root.heap->length || root.heap->text[0] != '/' ||
      !zx_private_storage_component(root.heap->text + 1, root.heap->length - 1,
                                    directory + 1) ||
      folders.type != ZX_ARRAY ||
      folders.heap->length > PRIVATE_STORAGE_DIRECTORY_LIMIT) {
    return failed(r);
  }
  char *end = directory + root.heap->length;
  for (size_t i = 0; i < folders.heap->length; i++) {
    ZxValue folder = folders.heap->items[i];
    *end++ = '/';
    if (folder.type != ZX_STRING ||
        !zx_private_storage_component(folder.heap->text, folder.heap->length, end)) {
      return failed(r);
    }
    end += folder.heap->length;
  }
  if (literal(op, "status")) {
    return status(r, field(request, "id"));
  }
  int predecessor = flag(field(value, "predecessor"));
  int ready = literal(op, "ready"), read = literal(op, "read");
  if (predecessor && (folders.heap->length || (!ready && !read))) {
    return failed(r);
  }

  char mount_name[NAME_SIZE + 1];
  memcpy(mount_name, directory, root.heap->length);
  mount_name[root.heap->length] = 0;
  Mount *mount = find_mount(mount_name);
  if (!mount) {
    mount = allocate(sizeof *mount);
    strcpy(mount->name, mount_name);
    mount->next = store.mounts;
    store.mounts = mount;
    if (!zx_private_storage_adapter_mount(mount, mount->name, 21)) {
      mount->state = FAILED;
    }
  }
  if (mount->state == FAILED) {
    return failed(r);
  }
  Snapshot *snapshot = find_snapshot(mount, directory);
  if (!snapshot) {
    snapshot = allocate(sizeof *snapshot);
    snapshot->directory = resize(NULL, (size_t)(end - directory) + 1, 1);
    strcpy(snapshot->directory, directory);
    snapshot->next = mount->snapshots;
    mount->snapshots = snapshot;
    scan_directory(mount, snapshot);
  }
  if (snapshot->state == FAILED) {
    return failed(r);
  }
  if (ready) {
    return response(r, 1, "ready", zx_boolean(snapshot->state == READY));
  }
  if (snapshot->state == OPENING) {
    return response(r, 0, "pending", zx_boolean(1));
  }
  ZxValue name = field(request, "name");
  char file[NAME_SIZE];
  if (name.type != ZX_STRING ||
      !zx_private_storage_component(name.heap->text, name.heap->length, file)) {
    return failed(r);
  }
  if (read) {
    return read_file(r, snapshot, file, predecessor);
  }
  int remove = literal(op, "remove"), cas_remove = literal(op, "casRemove");
  int cas_write = literal(op, "casWrite");
  if (remove || cas_remove || cas_write || literal(op, "write")) {
    return change(r, mount, snapshot, file, request, remove || cas_remove,
                  cas_remove || cas_write);
  }
  return failed(r);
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

static ptrdiff_t call(void *state, ptrdiff_t length, const uint16_t **result) {
  (void)state;
  static const uint16_t refused[] = {'{', '"', 'o', 'k', '"', ':',
                                     'f', 'a', 'l', 's', 'e', '}'};
  if (store.disposed || length < 0) {
    *result = refused;
    return sizeof refused / sizeof *refused;
  }
  size_t size = (size_t)length;
  if (size > store.request_capacity) {
    store.request = resize(store.request, size, sizeof *store.request);
    store.request_capacity = size;
  }
  if (size) {
    zx_web_request_units(0, size, store.request);
  }
  ZxRuntime codec = {0};
  ZxValue request =
      ziran_json_host_read(&codec, zx_string(&codec, store.request, size)).value;
  ZxValue reply = dispatch(&codec, request);
  ZxValue text = private_storage_wire(&codec, reply);
  size = text.heap->length;
  if (size > store.response_capacity) {
    store.response = resize(store.response, size, sizeof *store.response);
    store.response_capacity = size;
  }
  memcpy(store.response, text.heap->text, size * sizeof *store.response);
  zx_dispose(&codec);
  *result = store.response;
  return (ptrdiff_t)size;
}

static void dispose(void *state) {
  (void)state;
  store.disposed = 1;
  zx_private_storage_adapter_close();
  free(store.request);
  free(store.response);
  if (!store.active) {
    clear_mounts();
  }
}

void zx_private_storage_web_register(ZxRuntime *r, void *host) {
  (void)r;
  (void)host;
  zx_private_storage_adapter_init();
  zx_web_register_service("private-storage", call, dispose, &store);
}
