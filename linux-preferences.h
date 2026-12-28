/* Included by posix.c on Linux. Only the launcher supplies the app identity. */
#include <locale.h>
#include <math.h>

static int bounded_wire(ZxRuntime *r, ZxValue wire) {
  if (wire.type != ZX_STRING || wire.heap->length > FILE_LIMIT) {
    return 0;
  }
  size_t length;
  char *bytes = zx_to_utf8_bytes(r, wire, &length);
  forget(bytes, length);
  return length <= FILE_LIMIT;
}

static int preference_string(ZxValue value) {
  if (value.type != ZX_STRING || value.heap->length > FILE_LIMIT) {
    return 0;
  }
  for (size_t i = 0; i < value.heap->length; i++) {
    unsigned unit = value.heap->text[i];
    if (unit >= 0xd800 && unit <= 0xdfff) {
      if (unit >= 0xdc00 || ++i == value.heap->length ||
          (value.heap->text[i] & 0xfc00) != 0xdc00) {
        return 0;
      }
    }
  }
  return 1;
}

/* Preserve signed 64-bit values without passing through a ZX double. */
static int preference_number(ZxRuntime *r, ZxValue number) {
  ZxValue type = field(r, number, "type"), value = field(r, number, "value");
  int integer = equal(type, "int"), floating = equal(type, "float");
  if (number.heap->length != 2 || (!integer && !floating && !equal(type, "long")) ||
      !preference_string(value) || !value.heap->length) {
    return 0;
  }
  size_t length;
  char *bytes = zx_to_utf8_bytes(r, value, &length), *end = bytes;
  int ok = 0;
  if (floating) {
    locale_t locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
    if (locale) {
      // The Kotlin frontend sends String(Math.fround(value)). Reject partial
      // conversions, C-specific NaN payloads and invalid infinity spellings.
      float parsed = strtof_l(bytes, &end, locale);
      freelocale(locale);
      ok = end == bytes + length &&
           (isfinite(parsed) || equal(value, "NaN") || equal(value, "Infinity") ||
            equal(value, "-Infinity"));
    }
  } else if (strspn(bytes, "0123456789+-") == length) {
    errno = 0;
    long long parsed = strtoll(bytes, &end, 10);
    ok = errno != ERANGE && end == bytes + length &&
         (!integer || (parsed >= INT32_MIN && parsed <= INT32_MAX));
  }
  forget(bytes, length);
  return ok;
}

static int string_order(const void *a, const void *b) {
  return zx_string_order(*(const ZxValue *)a, *(const ZxValue *)b);
}

static int preference_value(ZxRuntime *r, ZxValue *value, int edit) {
  if (value->type == ZX_OBJECT) {
    return preference_number(r, *value);
  }
  if (value->type != ZX_ARRAY) {
    return value->type == ZX_BOOLEAN || (edit && value->type == ZX_NULL) ||
           preference_string(*value);
  }
  ZxValue *items = value->heap->items;
  size_t count = value->heap->length;
  for (size_t i = 0; i < count; i++) {
    if (!preference_string(items[i])) {
      return 0;
    }
  }
  if (count > 1) {
    qsort(items, count, sizeof *items, string_order);
    size_t used = 1;
    for (size_t i = 1; i < count; i++) {
      if (!zx_same_value(items[used - 1], items[i])) {
        items[used++] = items[i];
      }
    }
    *value = zx_array(r, items, used);
  }
  return 1;
}

typedef struct {
  ZxValue key, value;
  int edit;
} Preference;

static int preference_order(const void *a, const void *b) {
  const Preference *left = a, *right = b;
  int order = zx_string_order(left->key, right->key);
  return order ? order : left->edit - right->edit;
}

/* Work on raw JSON slots. A key such as __proto__ is ordinary data. Sort
 * old entries before edits of the same key, and publish only the last value. */
static ZxValue merge_preferences(ZxRuntime *r, ZxValue saved, ZxValue edits,
                                 int clear) {
  if (saved.type != ZX_OBJECT || edits.type != ZX_OBJECT) {
    return zx_void();
  }
  size_t capacity = saved.heap->length + edits.heap->length;
  if (!capacity) {
    return saved;
  }
  Preference *entries = malloc(capacity * sizeof *entries);
  if (!entries) {
    return zx_void();
  }
  size_t count = 0;
  for (int edit = 0; edit <= 1; edit++) {
    ZxHeap *object = (edit ? edits : saved).heap;
    for (size_t i = 0; i < object->length; i++) {
      char name[129];
      Preference item = {object->keys[i], object->items[i], edit};
      if (!component(item.key, name) || !preference_value(r, &item.value, edit)) {
        free(entries);
        return zx_void();
      }
      if (edit || !clear) {
        entries[count++] = item;
      }
    }
  }
  qsort(entries, count, sizeof *entries, preference_order);
  ZxValue *keys = malloc(2 * capacity * sizeof *keys);
  if (!keys) {
    free(entries);
    return zx_void();
  }
  ZxValue *values = keys + capacity;
  size_t used = 0;
  for (size_t i = 0; i < count; i++) {
    if (entries[i].value.type == ZX_NULL ||
        (i + 1 < count && zx_same_value(entries[i].key, entries[i + 1].key))) {
      continue;
    }
    keys[used] = entries[i].key;
    values[used++] = entries[i].value;
  }
  ZxValue result = zx_object(r, keys, values, used);
  free(keys);
  free(entries);
  return result;
}

static ZxValue preferences_locked(ZxRuntime *r, int directory, const char *name,
                                  ZxValue request, int reading, int commit) {
  char *bytes = NULL;
  size_t length = 0;
  int found = read_text(directory, name, 0, &bytes, &length);
  if (found < 0) {
    return status(r, 0);
  }
  ZxValue empty = zx_object(r, NULL, NULL, 0), saved = empty;
  if (found) {
    ZxValue text = checked_text(r, bytes, length);
    forget(bytes, length);
    if (text.type != ZX_STRING) {
      return status(r, 0);
    }
    ZiranJsonHostResult parsed = ziran_json_host_read(r, text);
    if (parsed.error) {
      return status(r, 0);
    }
    saved = parsed.value;
  }
  ZxValue values =
      merge_preferences(r, saved, reading ? empty : field(r, request, "values"),
                        !reading && flag(field(r, request, "clear")));
  if (values.type != ZX_OBJECT) {
    return status(r, 0);
  }
  // Never commit a file that the next all operation cannot return.
  ZxValue all = reply(r, 1, "values", values);
  if (!bounded_wire(r, all)) {
    return status(r, 0);
  }
  if (reading) {
    return all;
  }
  bytes = zx_to_utf8_bytes(r, private_storage_wire(r, values), &length);
  int written = write_text(r, directory, name, bytes, length);
  forget(bytes, length);
  return commit ? reply(r, 1, "committed", zx_boolean(written)) : status(r, written);
}

static ZxValue linux_preferences(ZxRuntime *r, ZxValue request) {
  const char *package = getenv("ZIRAN_ANDROID_PACKAGE");
  char app[129], file[129];
  if (!package || !component(zx_utf8(r, package), app)) {
    return status(r, 0);
  }
  ZxValue op = field(r, request, "op");
  if (equal(op, "packageName") && request.heap->length == 1) {
    return reply(r, 1, "packageName", zx_utf8(r, app));
  }
  ZxValue mode = field(r, request, "mode"), name = field(r, request, "file");
  int database = equal(op, "databasePath"), reading = equal(op, "all");
  int commit = equal(op, "commit"), edit = commit || equal(op, "apply");
  if (mode.type != ZX_NUMBER || mode.number != 0 || !component(name, file) ||
      !(database || reading || edit) || request.heap->length != (edit ? 5u : 3u) ||
      (edit && (field(r, request, "clear").type != ZX_BOOLEAN ||
                field(r, request, "values").type != ZX_OBJECT))) {
    return status(r, 0);
  }
  int root = desktop_directory(app, 1);
  if (root < 0) {
    return status(r, 0);
  }
  int directory =
      child_directory(root, database ? "databases" : "shared_prefs", 1, 1, O_RDONLY);
  close(root);
  if (directory < 0) {
    return status(r, 0);
  }
  ZxValue result = zx_void();
  if (database) {
    char path[PATH_LIMIT];
    if (private_parent(directory, file, path)) {
      ZxValue keys[] = {zx_utf8(r, "ok"), zx_utf8(r, "parent"), zx_utf8(r, "name")};
      ZxValue values[] = {zx_boolean(1), zx_utf8(r, path), name};
      result = private_storage_wire(r, zx_object(r, keys, values, 3));
    }
  } else if (lock_directory(directory)) {
    char filename[sizeof file + sizeof ".json"];
    snprintf(filename, sizeof filename, "%s.json", file);
    result = preferences_locked(r, directory, filename, request, reading, commit);
  }
  close(directory);
  return result.type == ZX_VOID ? status(r, 0) : result;
}
