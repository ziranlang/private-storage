#ifndef ZIRAN_PRIVATE_STORAGE_WINDOWS_H
#define ZIRAN_PRIVATE_STORAGE_WINDOWS_H

#include "platform/windows/host.h"

#include <aclapi.h>
#include <io.h>

#define PRIVATE_LOCK ".ziran-private-lock"

static HANDLE handle(int descriptor) {
  return (HANDLE)_get_osfhandle(descriptor);
}

static int storage_error(DWORD error) {
  errno =
      error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
  return -1;
}

static int descriptor(HANDLE file) {
  if (file == INVALID_HANDLE_VALUE) {
    return storage_error(GetLastError());
  }
  int fd = _open_osfhandle((intptr_t)file, O_RDONLY | O_BINARY);
  if (fd < 0) {
    CloseHandle(file);
  }
  return fd;
}

static TOKEN_USER *current_user(void) {
  HANDLE token;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return NULL;
  }
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, NULL, 0, &size);
  TOKEN_USER *user = size ? malloc(size) : NULL;
  if (user && !GetTokenInformation(token, TokenUser, user, size, &size)) {
    free(user);
    user = NULL;
  }
  CloseHandle(token);
  return user;
}

static int trusted(PSID sid, PSID owner) {
  return IsValidSid(sid) &&
         (EqualSid(sid, owner) || IsWellKnownSid(sid, WinLocalSystemSid) ||
          IsWellKnownSid(sid, WinBuiltinAdministratorsSid));
}

static int owned(HANDLE file, int privacy) {
  TOKEN_USER *user = current_user();
  PSID owner = NULL;
  PACL access = NULL;
  PSECURITY_DESCRIPTOR security = NULL;
  int ok = user &&
           GetSecurityInfo(file, SE_FILE_OBJECT,
                           OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                           &owner, NULL, &access, NULL, &security) == ERROR_SUCCESS &&
           owner && EqualSid(owner, user->User.Sid);
  if (privacy) {
    ok = ok && access;
    for (WORD i = 0; ok && i < access->AceCount; i++) {
      ACCESS_ALLOWED_ACE *ace;
      if (!GetAce(access, i, (void **)&ace)) {
        ok = 0;
      } else if (!(ace->Header.AceFlags & INHERIT_ONLY_ACE) &&
                 ace->Header.AceType != ACCESS_DENIED_ACE_TYPE) {
        ok = ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
             trusted(&ace->SidStart, owner);
      }
    }
  }
  LocalFree(security);
  free(user);
  return ok;
}

static int restrict_access(HANDLE file, int directory) {
  TOKEN_USER *user = current_user();
  if (!user) {
    return 0;
  }
  BYTE system[SECURITY_MAX_SID_SIZE], admin[SECURITY_MAX_SID_SIZE];
  DWORD system_size = sizeof system, admin_size = sizeof admin;
  PACL acl = NULL;
  int ok = 0;
  if (CreateWellKnownSid(WinLocalSystemSid, NULL, system, &system_size) &&
      CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admin, &admin_size)) {
    PSID identities[] = {user->User.Sid, system, admin};
    EXPLICIT_ACCESSW entry[3] = {0};
    for (size_t i = 0; i < 3; i++) {
      entry[i].grfAccessPermissions = FILE_ALL_ACCESS;
      entry[i].grfAccessMode = SET_ACCESS;
      entry[i].grfInheritance =
          directory ? SUB_CONTAINERS_AND_OBJECTS_INHERIT : NO_INHERITANCE;
      entry[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
      entry[i].Trustee.ptstrName = identities[i];
    }
    ok =
        SetEntriesInAclW(3, entry, NULL, &acl) == ERROR_SUCCESS &&
        SetSecurityInfo(file, SE_FILE_OBJECT,
                        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                        NULL, NULL, acl, NULL) == ERROR_SUCCESS;
  }
  LocalFree(acl);
  free(user);
  return ok;
}

static int child_directory(int parent, const char *name, int create, int privacy) {
  DWORD access =
      FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | READ_CONTROL;
  HANDLE child = zx_windows_open_child(handle(parent), name, 1, access, OPEN_EXISTING);
  if (child == INVALID_HANDLE_VALUE && create &&
      GetLastError() == ERROR_FILE_NOT_FOUND) {
    child = zx_windows_open_child(handle(parent), name, 1, access | WRITE_DAC | DELETE,
                                  CREATE_NEW);
    if (child != INVALID_HANDLE_VALUE && privacy && !restrict_access(child, 1)) {
      zx_windows_remove_handle(child);
      CloseHandle(child);
      return storage_error(ERROR_ACCESS_DENIED);
    }
    if (child == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS) {
      child = zx_windows_open_child(handle(parent), name, 1, access, OPEN_EXISTING);
    }
  }
  if (child != INVALID_HANDLE_VALUE && privacy && !owned(child, 1)) {
    CloseHandle(child);
    return storage_error(ERROR_ACCESS_DENIED);
  }
  return descriptor(child);
}

static int absolute_directory(char *path, int create, int privacy) {
  if (!path || strlen(path) >= PATH_LIMIT) {
    return storage_error(ERROR_INVALID_NAME);
  }
  for (char *p = path; *p; p++) {
    if (*p == '\\') {
      *p = '/';
    }
  }
  char *rest = NULL;
  char base[PATH_LIMIT];
  unsigned drive = (unsigned char)path[0] | 32;
  if (drive >= 'a' && drive <= 'z' && path[1] == ':' && path[2] == '/') {
    memcpy(base, path, 3);
    base[3] = 0;
    rest = path + 3;
  } else if (path[0] == '/' && path[1] == '/') {
    char *server_end = strchr(path + 2, '/');
    char *share_end = server_end ? strchr(server_end + 1, '/') : NULL;
    if (!server_end || !share_end || server_end == path + 2 ||
        share_end == server_end + 1) {
      return storage_error(ERROR_INVALID_NAME);
    }
    size_t base_length = (size_t)(share_end - path);
    memcpy(base, path, base_length);
    base[base_length] = 0;
    rest = share_end + 1;
  }
  if (!rest || (privacy && !*rest)) {
    return storage_error(ERROR_INVALID_NAME);
  }
  int fd = descriptor(zx_windows_open_directory(base));
  char *context = NULL;
  char *name = strtok_s(rest, "/", &context);
  while (fd >= 0 && name) {
    char *next = strtok_s(NULL, "/", &context);
    fd = close_with_errno(fd, child_directory(fd, name, create, privacy && !next));
    name = next;
  }
  return fd;
}

static int tree_root(ZxRuntime *runtime, ZxValue tree, int predecessor, int create) {
  if (predecessor) {
    return descriptor(zx_windows_open_directory("."));
  }
  char name[129], override[129];
  if (!component(field(runtime, tree, "desktopDirectory"), name)) {
    return storage_error(ERROR_INVALID_NAME);
  }
  if (component(field(runtime, tree, "desktopOverride"), override)) {
    WCHAR *key = zx_windows_wide(override);
    const WCHAR *selected = key ? _wgetenv(key) : NULL;
    free(key);
    if (selected && *selected) {
      char *root = zx_windows_utf8(selected);
      int fd = absolute_directory(root, create, 1);
      free(root);
      return fd;
    }
  }
  char *root = zx_windows_appdata();
  int base = absolute_directory(root, create, 0);
  free(root);
  return base < 0 ? base
                  : close_with_errno(base, child_directory(base, name, create, 1));
}

static int regular(int directory, const char *name, int predecessor) {
  HANDLE file = zx_windows_open_child(handle(directory), name, 0,
                                      GENERIC_READ | READ_CONTROL, OPEN_EXISTING);
  if (file == INVALID_HANDLE_VALUE) {
    return storage_error(GetLastError());
  }
  BY_HANDLE_FILE_INFORMATION info;
  if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1 ||
      info.nFileSizeHigh || info.nFileSizeLow > FILE_LIMIT ||
      !owned(file, !predecessor)) {
    CloseHandle(file);
    return storage_error(ERROR_ACCESS_DENIED);
  }
  return descriptor(file);
}

static ZxValue document_path(ZxRuntime *runtime, int directory, const char *name) {
  int fd = regular(directory, name, 0);
  if (fd >= 0) {
    close(fd);
  } else if (errno != ENOENT) {
    return status(runtime, 0);
  }
  char *root = zx_windows_handle_path(handle(directory));
  char path[PATH_LIMIT];
  int ok = root && snprintf(path, sizeof path, "%s/%s", root, name) < (int)sizeof path;
  free(root);
  return ok ? reply(runtime, 1, "path", zx_utf8(runtime, path)) : status(runtime, 0);
}

static HANDLE lock_windows(int directory) {
  HANDLE lock = zx_windows_open_child(handle(directory), PRIVATE_LOCK, 0,
                                      GENERIC_READ | GENERIC_WRITE, OPEN_ALWAYS);
  OVERLAPPED region = {0};
  if (lock != INVALID_HANDLE_VALUE &&
      (!owned(lock, 1) ||
       !LockFileEx(lock, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &region))) {
    CloseHandle(lock);
    return INVALID_HANDLE_VALUE;
  }
  return lock;
}

static int write_windows(int directory, const char *name, const char *temporary,
                         const char *bytes, size_t length) {
  HANDLE file =
      zx_windows_open_child(handle(directory), temporary, 0,
                            GENERIC_WRITE | READ_CONTROL | DELETE, CREATE_NEW);
  if (file == INVALID_HANDLE_VALUE) {
    return 0;
  }
  DWORD written;
  int ok = owned(file, 1) && WriteFile(file, bytes, (DWORD)length, &written, NULL) &&
           written == length && FlushFileBuffers(file) &&
           zx_windows_rename_handle(file, handle(directory), name);
  if (!ok) {
    zx_windows_remove_handle(file);
  }
  CloseHandle(file);
  return ok;
}

static int remove_windows(int directory, const char *name) {
  HANDLE file =
      zx_windows_open_child(handle(directory), name, 0, DELETE, OPEN_EXISTING);
  if (file == INVALID_HANDLE_VALUE) {
    return 0;
  }
  int removed = zx_windows_remove_handle(file);
  CloseHandle(file);
  return removed;
}

#endif
