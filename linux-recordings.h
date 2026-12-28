/* Included by posix.c on Linux. The operations of java/RecordingFiles.java below
 * $XDG_DATA_HOME/<package>/no_backup. Every folder is opened relative to the one
 * before it and no link is followed. */
#include <dirent.h>

typedef struct {
  int parent, found;
  char name[NAME_MAX + 1];
  struct stat metadata;
} RecordingPath;

static ZxValue recording_error(ZxRuntime *r, const char *message) {
  return reply(r, 0, "error", zx_utf8(r, message));
}

static ZxValue recording_value(ZxRuntime *r, ZxValue value) {
  return reply(r, 1, "value", value);
}

static int recording_entry(const struct stat *metadata) {
  return S_ISDIR(metadata->st_mode) || private_file(metadata, 1);
}

/* Walk to the last component. The parent is -1 below a missing folder and the name is
 * empty for the root. Returns an error message, or NULL. */
static const char *recording_path(ZxRuntime *r, int root, ZxValue path, int create,
                                  int *created, RecordingPath *out) {
  *out = (RecordingPath){.parent = -1};
  if (!preference_string(path) || path.heap->length >= PATH_LIMIT) {
    return "Invalid recording path";
  }
  char copy[4 * PATH_LIMIT];
  size_t length;
  char *bytes = zx_to_utf8_bytes(r, path, &length);
  int valid = !memchr(bytes, 0, length) && !memchr(bytes, '\\', length);
  memcpy(copy, bytes, length);
  copy[length] = 0;
  free(bytes);
  if (!valid) {
    return "Invalid recording path";
  }
  out->parent = fcntl(root, F_DUPFD_CLOEXEC, 0);
  if (out->parent < 0) {
    return strerror(errno);
  }
  if (!length) {
    out->found = 1;
    return fstat(root, &out->metadata) ? strerror(errno) : NULL;
  }
  for (char *part = copy, *next; part; part = next) {
    next = strchr(part, '/');
    if (next) {
      *next++ = 0;
    }
    size_t size = strlen(part);
    if (!size || size > NAME_MAX || !strcmp(part, ".") || !strcmp(part, "..")) {
      return "Invalid recording path";
    }
    memcpy(out->name, part, size + 1);
    if (out->parent < 0) {
      continue;
    }
    if (create && !mkdirat(out->parent, part, 0700)) {
      *created = 1;
    }
    out->found = !fstatat(out->parent, part, &out->metadata, AT_SYMLINK_NOFOLLOW);
    if (!out->found && errno != ENOENT) {
      return strerror(errno);
    }
    if (out->found && !recording_entry(&out->metadata)) {
      return "Unsafe recording path";
    }
    if (next) {
      int child = out->found ? child_directory(out->parent, part, 0, 0, O_RDONLY) : -1;
      int failure = errno;
      close(out->parent);
      out->parent = child;
      if (out->found && child < 0) {
        return strerror(failure);
      }
      out->found = 0;
    }
  }
  return NULL;
}

static int recording_open(const RecordingPath *path, int access) {
  if (path->parent < 0) {
    errno = ENOENT;
    return -1;
  }
  int fd = openat(path->parent, path->name,
                  access | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC, 0600);
  struct stat metadata;
  if (fd >= 0 && (fstat(fd, &metadata) || !private_file(&metadata, 1))) {
    errno = EACCES;
    return close_with_errno(fd, -1);
  }
  return fd;
}

static int recording_number(ZxValue value, off_t *number) {
  if (value.type != ZX_NUMBER || !(value.number >= 0) ||
      value.number > 9007199254740991.0 || value.number != floor(value.number)) {
    return 0;
  }
  *number = (off_t)value.number;
  return 1;
}

static int write_all(int fd, const char *bytes, size_t length) {
  while (length) {
    ssize_t count = write(fd, bytes, length);
    if (count < 0 && errno != EINTR) {
      return 0;
    }
    if (count > 0) {
      bytes += count;
      length -= (size_t)count;
    }
  }
  return 1;
}

/* Check the whole chunk before opening a file for truncation. */
static char *recording_bytes(ZxRuntime *r, ZxValue request, int binary,
                             size_t *length) {
  ZxValue text = field(r, request, binary ? "hex" : "text");
  if (!preference_string(text) ||
      (binary && (text.heap->length > 8192 || text.heap->length % 2))) {
    return NULL;
  }
  char *bytes = zx_to_utf8_bytes(r, text, length);
  if (!binary) {
    return bytes;
  }
  static const char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < *length; i += 2) {
    const char *high = bytes[i] ? strchr(digits, bytes[i]) : NULL;
    const char *low = bytes[i + 1] ? strchr(digits, bytes[i + 1]) : NULL;
    if (!high || !low) {
      free(bytes);
      return NULL;
    }
    bytes[i / 2] = (char)((high - digits) * 16 + (low - digits));
  }
  *length /= 2;
  return bytes;
}

static ZxValue recording_list(ZxRuntime *r, const RecordingPath *path) {
  int fd = -1;
  if (path->found && S_ISDIR(path->metadata.st_mode)) {
    fd = openat(path->parent, *path->name ? path->name : ".",
                O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  }
  DIR *folder = fd < 0 ? NULL : fdopendir(fd);
  if (!folder) {
    if (fd >= 0) {
      close(fd);
    }
    return recording_value(r, zx_null());
  }
  ZxValue *names = NULL;
  size_t count = 0, capacity = 0;
  for (struct dirent *entry; (entry = readdir(folder));) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
      continue;
    }
    if (count == capacity) {
      capacity = capacity ? 2 * capacity : 64;
      ZxValue *grown = realloc(names, capacity * sizeof *names);
      if (!grown) {
        free(names);
        closedir(folder);
        return recording_error(r, "Out of memory");
      }
      names = grown;
    }
    names[count++] = zx_utf8(r, entry->d_name);
  }
  closedir(folder);
  if (count) {
    qsort(names, count, sizeof *names, string_order);
  }
  ZxValue result = recording_value(r, zx_array(r, names, count));
  free(names);
  return result;
}

static ZxValue recording_read(ZxRuntime *r, int fd) {
  struct stat metadata;
  if (fstat(fd, &metadata)) {
    return recording_error(r, strerror(errno));
  }
  size_t capacity = (size_t)metadata.st_size + 1, used = 0;
  char *bytes = malloc(capacity);
  while (bytes) {
    ssize_t count = read(fd, bytes + used, capacity - used);
    if (count < 0 && errno != EINTR) {
      ZxValue failure = recording_error(r, strerror(errno));
      forget(bytes, used);
      return failure;
    }
    if (!count) {
      ZxValue text = zx_utf8_bytes(r, bytes, used);
      forget(bytes, used);
      return recording_value(r, text);
    }
    used += count > 0 ? (size_t)count : 0;
    if (used == capacity) {
      char *grown = realloc(bytes, capacity *= 2);
      if (!grown) {
        free(bytes);
      }
      bytes = grown;
    }
  }
  return recording_error(r, "Out of memory");
}

static ZxValue recording_block(ZxRuntime *r, int fd, ZxValue request, int one) {
  off_t offset, length = 1;
  if (!recording_number(field(r, request, "offset"), &offset) ||
      (!one && !recording_number(field(r, request, "length"), &length))) {
    return recording_error(r, "Invalid recording position");
  }
  if (length > 8192) {
    return recording_error(r, "Recording read exceeds 8192 bytes");
  }
  unsigned char block[8192];
  char hex[2 * sizeof block];
  ssize_t count;
  do {
    count = pread(fd, block, (size_t)length, offset);
  } while (count < 0 && errno == EINTR);
  if (count < 0) {
    return recording_error(r, strerror(errno));
  }
  if (one) {
    return recording_value(r, zx_number(count ? block[0] : -1));
  }
  for (ssize_t i = 0; i < count; i++) {
    hex[2 * i] = "0123456789abcdef"[block[i] >> 4];
    hex[2 * i + 1] = "0123456789abcdef"[block[i] & 15];
  }
  return recording_value(r, zx_utf8_bytes(r, hex, 2 * (size_t)count));
}

/* Operations on the content of one file. */
static ZxValue recording_content(ZxRuntime *r, const RecordingPath *path, ZxValue op,
                                 ZxValue request) {
  int binary = equal(op, "writeBytes") || equal(op, "appendBytes");
  int append = equal(op, "append") || equal(op, "appendBytes");
  if (binary || append || equal(op, "write")) {
    size_t length;
    char *bytes = recording_bytes(r, request, binary, &length);
    if (!bytes) {
      return recording_error(r, "Invalid recording content");
    }
    int fd = recording_open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : 0));
    int ok = fd >= 0 && (append || !ftruncate(fd, 0)) && write_all(fd, bytes, length);
    int failure = errno;
    forget(bytes, length);
    if (fd >= 0 && close(fd) && ok) {
      ok = 0;
      failure = errno;
    }
    return ok ? recording_value(r, zx_boolean(1))
              : recording_error(r, strerror(failure));
  }
  int resize = equal(op, "setLength"), open = equal(op, "open");
  ZxValue mode = field(r, request, "mode");
  off_t length = 0;
  if ((resize && !recording_number(field(r, request, "length"), &length)) ||
      (open && !equal(mode, "r") && !equal(mode, "rw"))) {
    return recording_error(r, open ? "Invalid recording mode" : "Invalid length");
  }
  int reading = equal(op, "read"), one = equal(op, "readByte");
  if (!resize && !open && !reading && !one && !equal(op, "readBytes")) {
    return recording_error(r, "Unknown recording operation");
  }
  int fd = recording_open(path, resize || (open && equal(mode, "rw")) ? O_RDWR | O_CREAT
                                                                      : O_RDONLY);
  if (fd < 0) {
    return recording_error(r, strerror(errno));
  }
  ZxValue result = resize && ftruncate(fd, length) ? recording_error(r, strerror(errno))
                   : resize || open                ? recording_value(r, zx_boolean(1))
                   : reading                       ? recording_read(r, fd)
                             : recording_block(r, fd, request, one);
  close(fd);
  return result;
}

static ZxValue recording_rename(ZxRuntime *r, int root, const RecordingPath *path,
                                ZxValue request) {
  RecordingPath target;
  const char *failure =
      recording_path(r, root, field(r, request, "to"), 0, NULL, &target);
  if (!failure && !*target.name) {
    failure = "Protected recording root";
  }
  int moved = !failure && path->parent >= 0 && target.parent >= 0 &&
              !renameat(path->parent, path->name, target.parent, target.name);
  if (target.parent >= 0) {
    close(target.parent);
  }
  return failure ? recording_error(r, failure) : recording_value(r, zx_boolean(moved));
}

static ZxValue recording_request(ZxRuntime *r, int root, ZxValue request) {
  ZxValue op = field(r, request, "op");
  RecordingPath path;
  int created = 0, mkdirs = equal(op, "mkdirs");
  const char *failure =
      recording_path(r, root, field(r, request, "path"), mkdirs, &created, &path);
  int folder = path.found && S_ISDIR(path.metadata.st_mode);
  ZxValue result;
  if (failure) {
    result = recording_error(r, failure);
  } else if (equal(op, "root")) {
    char text[PATH_LIMIT];
    result = *path.name ? recording_error(r, "Expected empty root path")
             : !directory_path(root, text)
                 ? recording_error(r, "Invalid recording root")
                 : recording_value(r, zx_utf8(r, text));
  } else if (equal(op, "exists")) {
    result = recording_value(r, zx_boolean(path.found));
  } else if (equal(op, "isDirectory")) {
    result = recording_value(r, zx_boolean(folder));
  } else if (mkdirs) {
    result = recording_value(r, zx_boolean(created && folder));
  } else if (equal(op, "list")) {
    result = recording_list(r, &path);
  } else if (equal(op, "length")) {
    result =
        recording_value(r, zx_number(path.found ? (double)path.metadata.st_size : 0));
  } else if (!*path.name) {
    result = recording_error(r, "Protected recording root");
  } else if (equal(op, "delete")) {
    int gone =
        path.found && !unlinkat(path.parent, path.name, folder ? AT_REMOVEDIR : 0);
    result = recording_value(r, zx_boolean(gone));
  } else if (equal(op, "rename")) {
    result = recording_rename(r, root, &path, request);
  } else {
    result = recording_content(r, &path, op, request);
  }
  if (path.parent >= 0) {
    close(path.parent);
  }
  return result;
}

static ZxValue linux_recording(ZxRuntime *r, ZxValue request) {
  const char *package = getenv("ZIRAN_ANDROID_PACKAGE");
  char app[129];
  if (!package || !component(zx_utf8(r, package), app)) {
    return recording_error(r, "Missing application identity");
  }
  int scope = desktop_directory(app, 1);
  int root = scope < 0 ? -1 : child_directory(scope, "no_backup", 1, 1, O_RDONLY);
  int failure = errno;
  if (scope >= 0) {
    close(scope);
  }
  if (root < 0) {
    return recording_error(r, strerror(failure));
  }
  // Serialize path checks and mutations with other processes of the app.
  ZxValue result = lock_directory(root) ? recording_request(r, root, request)
                                        : recording_error(r, strerror(errno));
  close(root);
  return result;
}
