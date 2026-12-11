#ifndef ZIRAN_PRIVATE_STORAGE_SCOPE_H
#define ZIRAN_PRIVATE_STORAGE_SCOPE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PRIVATE_STORAGE_DIRECTORY_LIMIT 16
#define PRIVATE_STORAGE_NAME_LIMIT 128
#define PRIVATE_STORAGE_FILE_LIMIT (1024u * 1024u)

static inline int zx_private_storage_component(const uint16_t *units, size_t length,
                                               char *name) {
  if (!length || length > PRIVATE_STORAGE_NAME_LIMIT) {
    return 0;
  }
  for (size_t i = 0; i < length; i++) {
    unsigned c = units[i];
    if (!(c == '.' || c == '-' || c == '_' || (c >= 'a' && c <= 'z') ||
          (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
      return 0;
    }
    name[i] = (char)c;
  }
  name[length] = 0;
  return strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

#endif
