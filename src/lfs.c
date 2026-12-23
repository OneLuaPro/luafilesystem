/*
** LuaFileSystem
** File system manipulation library
**
** Copyright (C) 2003-2010 Kepler Project.
** Copyright (C) 2010-2022 The LuaFileSystem authors.
** (http://lunarmodules.github.io/luafilesystem)
*/

#ifndef LFS_DO_NOT_USE_LARGE_FILE
#ifndef _WIN32
#ifndef _AIX
#define _FILE_OFFSET_BITS 64    /* Linux, Solaris and HP-UX */
#else
#define _LARGE_FILES 1          /* AIX */
#endif
#endif
#endif

#ifdef _WIN32
#define _WIN32_WINNT 0x600
#endif

#ifndef LFS_DO_NOT_USE_LARGE_FILE
#define _LARGEFILE64_SOURCE
#endif

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/stat.h>

#ifdef _WIN32

#include <direct.h>
#include <windows.h>
#include <io.h>
#include <wchar.h>
#include <sys/locking.h>

#ifdef __BORLANDC__
#include <utime.h>
#else
#include <sys/utime.h>
#endif

#include <fcntl.h>

/* MAX_PATH seems to be 260. Seems kind of small. Is there a better one? */
#define LFS_MAXPATHLEN MAX_PATH

#else

#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/types.h>
#include <utime.h>
#include <sys/param.h>          /* for MAXPATHLEN */

#ifdef MAXPATHLEN
#define LFS_MAXPATHLEN MAXPATHLEN
#else
#include <limits.h>             /* for _POSIX_PATH_MAX */
#define LFS_MAXPATHLEN _POSIX_PATH_MAX
#endif

#endif

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include "lfs.h"

#define LFS_VERSION "1.9.0"
#define LFS_LIBNAME "lfs"

#if LUA_VERSION_NUM >= 503      /* Lua 5.3+ */

#ifndef luaL_optlong
#define luaL_optlong luaL_optinteger
#endif

#endif

#if LUA_VERSION_NUM >= 502
#define new_lib(L, l) (luaL_newlib(L, l))
#else
#define new_lib(L, l) (lua_newtable(L), luaL_register(L, NULL, l))
#endif

/* Define 'strerror' for systems that do not implement it */
#ifdef NO_STRERROR
#define strerror(_)     "System unable to describe the error"
#endif

#define DIR_METATABLE "directory metatable"
typedef struct dir_data {
  int closed;
#ifdef _WIN32
  intptr_t hFile;               /* -1 if the directory has no entries */
  int first;                    /* entry has not been returned yet */
  struct _wfinddata_t entry;
#else
  DIR *dir;
#endif
} dir_data;

#define LOCK_METATABLE "lock metatable"

#ifdef _WIN32

#ifdef __BORLANDC__
#define lfs_setmode(file, m)   (setmode(_fileno(file), m))
#define STAT_STRUCT struct stati64
#else
#define lfs_setmode(file, m)   (_setmode(_fileno(file), m))
#define STAT_STRUCT struct _stati64
#endif

#ifndef _S_IFLNK
#define _S_IFLNK 0x400
#endif

#ifndef S_ISDIR
#define S_ISDIR(mode)  (mode&_S_IFDIR)
#endif
#ifndef S_ISREG
#define S_ISREG(mode)  (mode&_S_IFREG)
#endif
#ifndef S_ISLNK
#define S_ISLNK(mode)  (mode&_S_IFLNK)
#endif
#ifndef S_ISSOCK
#define S_ISSOCK(mode)  (0)
#endif
#ifndef S_ISFIFO
#define S_ISFIFO(mode)  (0)
#endif
#ifndef S_ISCHR
#define S_ISCHR(mode)  (mode&_S_IFCHR)
#endif
#ifndef S_ISBLK
#define S_ISBLK(mode)  (0)
#endif

#define STAT_FUNC _stati64
#define LSTAT_FUNC lfs_win32_lstat

#else

#define _O_TEXT               0
#define _O_BINARY             0
#define lfs_setmode(file, m)   ((void)file, (void)m, 0)
#define STAT_STRUCT struct stat
#define STAT_FUNC stat
#define LSTAT_FUNC lstat

#endif

#ifdef _WIN32
#define lfs_mkdir _mkdir
#else
#define lfs_mkdir(path) (mkdir((path), \
    S_IRUSR | S_IWUSR | S_IXUSR | S_IRGRP | S_IWGRP | S_IXGRP | S_IROTH | S_IXOTH))
#endif

#ifdef _WIN32

/* Returns the errno for an error code of Windows, 0 if there is none */
static int lfs_win32_errno(DWORD error)
{
  switch (error) {
  case ERROR_FILE_NOT_FOUND:
  case ERROR_PATH_NOT_FOUND:
  case ERROR_INVALID_DRIVE:
  case ERROR_INVALID_NAME:
  case ERROR_BAD_NETPATH:
  case ERROR_BAD_NET_NAME:
    return ENOENT;
  case ERROR_ACCESS_DENIED:
  case ERROR_WRITE_PROTECT:
    return EACCES;
  case ERROR_PRIVILEGE_NOT_HELD:
    return EPERM;
  case ERROR_FILE_EXISTS:
  case ERROR_ALREADY_EXISTS:
  case ERROR_SHARING_VIOLATION:
    return EEXIST;
  case ERROR_NOT_SAME_DEVICE:
    return EXDEV;
  case ERROR_DIRECTORY:
    return ENOTDIR;
  default:
    return 0;
  }
}

/* Pushes nil, the message and the errno of the last error of Windows */
static int lfs_win32_pusherror(lua_State * L)
{
  const DWORD error = GetLastError();
  const int en = lfs_win32_errno(error);
  lua_pushnil(L);
  if (en) {
    lua_pushstring(L, strerror(en));
  } else {
    char message[256];
    DWORD len = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM
                               | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error,
                               0, message, sizeof(message), NULL);
    while (len > 0 && isspace((unsigned char) message[len - 1]))
      len--;                    /* line end */
    if (len > 0)
      lua_pushlstring(L, message, len);
    else
      lua_pushfstring(L, "Windows error %d", (int) error);
  }
  lua_pushinteger(L, en ? en : EINVAL);
  return 3;
}

#define TICKS_PER_SECOND 10000000
#define EPOCH_DIFFERENCE 11644473600LL
static time_t windowsToUnixTime(FILETIME ft)
{
  ULARGE_INTEGER uli;
  uli.LowPart = ft.dwLowDateTime;
  uli.HighPart = ft.dwHighDateTime;
  return (time_t) (uli.QuadPart / TICKS_PER_SECOND - EPOCH_DIFFERENCE);
}

/* Data of a symbolic link or a junction, only declared in the driver kit */
typedef struct lfs_reparse_data {
  DWORD tag;
  WORD length;
  WORD reserved;
  WORD substitute_offset;
  WORD substitute_length;
  WORD print_offset;
  WORD print_length;
  WCHAR names[1];               /* a symbolic link has a DWORD of flags first */
} lfs_reparse_data;

typedef union lfs_reparse_buffer {
  lfs_reparse_data data;
  char bytes[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
} lfs_reparse_buffer;

/*
** Reads the data of a symbolic link or a junction.
** Returns 1 if successful, 0 on failure (with errno set, EINVAL = no link).
*/
static int lfs_win32_readlink(const char *path, lfs_reparse_buffer * buffer)
{
  DWORD size, error;
  BOOL ok;
  HANDLE h = CreateFileA(path, 0,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT
                         | FILE_FLAG_BACKUP_SEMANTICS, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    errno = lfs_win32_errno(GetLastError());
    if (!errno)
      errno = EINVAL;
    return 0;
  }
  ok = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, buffer,
                       sizeof(*buffer), &size, NULL);
  error = GetLastError();
  CloseHandle(h);
  if (ok && (buffer->data.tag == IO_REPARSE_TAG_SYMLINK
             || buffer->data.tag == IO_REPARSE_TAG_MOUNT_POINT))
    return 1;
  errno = ok ? 0 : lfs_win32_errno(error);
  if (!errno)
    errno = EINVAL;
  return 0;
}

static int lfs_win32_lstat(const char *path, STAT_STRUCT * buffer)
{
  WIN32_FILE_ATTRIBUTE_DATA win32buffer;
  lfs_reparse_buffer link;
  if (!GetFileAttributesEx(path, GetFileExInfoStandard, &win32buffer)) {
    errno = lfs_win32_errno(GetLastError());
    if (!errno)
      errno = EINVAL;
    return -1;
  }
  /* there are other reparse points than links, e.g. files of OneDrive */
  if (!(win32buffer.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
      || !lfs_win32_readlink(path, &link)) {
    return STAT_FUNC(path, buffer);
  }
  memset(buffer, 0, sizeof(*buffer));
  buffer->st_mode = _S_IFLNK;
  buffer->st_atime = windowsToUnixTime(win32buffer.ftLastAccessTime);
  buffer->st_mtime = windowsToUnixTime(win32buffer.ftLastWriteTime);
  buffer->st_ctime = windowsToUnixTime(win32buffer.ftCreationTime);
  return 0;
}

#endif

/*
** Utility functions
*/
static int pusherror(lua_State * L, const char *info)
{
  lua_pushnil(L);
  if (info == NULL)
    lua_pushstring(L, strerror(errno));
  else
    lua_pushfstring(L, "%s: %s", info, strerror(errno));
  lua_pushinteger(L, errno);
  return 3;
}

static int pushresult(lua_State * L, int res, const char *info)
{
  if (res == -1) {
    return pusherror(L, info);
  } else {
    lua_pushboolean(L, 1);
    return 1;
  }
}


/*
** This function changes the working (current) directory
*/
static int change_dir(lua_State * L)
{
  const char *path = luaL_checkstring(L, 1);
  if (chdir(path)) {
    lua_pushnil(L);
    lua_pushfstring(L, "Unable to change working directory to '%s'\n%s\n",
                    path, chdir_error);
    return 2;
  } else {
    lua_pushboolean(L, 1);
    return 1;
  }
}

/*
** This function returns the current directory
** If unable to get the current directory, it returns nil
**  and a string describing the error
*/
static int get_dir(lua_State * L)
{
#ifdef NO_GETCWD
  lua_pushnil(L);
  lua_pushstring(L, "Function 'getcwd' not provided by system");
  return 2;
#else
  char *path = NULL;
  /* Passing (NULL, 0) is not guaranteed to work.
     Use a temp buffer and size instead. */
  size_t size = LFS_MAXPATHLEN; /* initial buffer size */
  int result;
  while (1) {
    char *path2 = (char *)realloc(path, size);
    if (!path2) {               /* failed to allocate */
      result = pusherror(L, "get_dir realloc() failed");
      break;
    }
    path = path2;
    if (getcwd(path, (int)size) != NULL) {
      /* success, push the path to the Lua stack */
      lua_pushstring(L, path);
      result = 1;
      break;
    }
    if (errno != ERANGE) {      /* unexpected error */
      result = pusherror(L, "get_dir getcwd() failed");
      break;
    }
    /* ERANGE = insufficient buffer capacity, double size and retry */
    size *= 2;
  }
  free(path);
  return result;
#endif
}

/*
** Check if the given element on the stack is a file and returns it.
*/
static FILE *check_file(lua_State * L, int idx, const char *funcname)
{
#if LUA_VERSION_NUM == 501
  FILE **fh = (FILE **) luaL_checkudata(L, idx, "FILE*");
  if (*fh == NULL) {
    luaL_error(L, "%s: closed file", funcname);
    return 0;
  } else
    return *fh;
#elif LUA_VERSION_NUM >= 502 && LUA_VERSION_NUM <= 505
  luaL_Stream *fh = (luaL_Stream *) luaL_checkudata(L, idx, "FILE*");
  if (fh->closef == 0 || fh->f == NULL) {
    luaL_error(L, "%s: closed file", funcname);
    return 0;
  } else
    return fh->f;
#else
#error unsupported Lua version
#endif
}

/*
** Access to files of a different C runtime (Windows only)
**
** _DLL is predefined by the compiler if the C runtime is linked as a DLL
** (/MD). All modules share this DLL, and the functions of the C runtime can
** be used for the files of Lua. Without _DLL (/MT), lfs.dll and lua.dll have
** separate copies of the C runtime, each with its own table of open files. A
** file opened by Lua is valid only for the copy in lua.dll, with the functions
** of the copy in lfs.dll the program ends without an error message.
**
** So the functions are taken from the module that has opened the file. The
** lua.dll of OneLuaPro exports them with the prefix "olp_". With another
** lua.dll, the functions below fail with ENOSYS.
*/
#if defined(_MSC_VER) && !defined(_DLL) && LUA_VERSION_NUM >= 502
#define LFS_FILE_RUNTIME

typedef struct file_runtime {
  int (__cdecl * get_fileno) (FILE *);
  int (__cdecl * locking) (int, int, long);
  int (__cdecl * setmode) (int, int);
  int *(__cdecl * get_errno) (void);
} file_runtime;

/*
** Gets the functions for the file at index 1.
** Returns 1 if successful, 0 on failure (with errno set).
*/
static int get_file_runtime(lua_State * L, file_runtime * rt)
{
  const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
      | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
  HMODULE owner, self;
  /* closef belongs to the module that has opened the file */
  lua_CFunction closef = ((luaL_Stream *) lua_touserdata(L, 1))->closef;
  if (GetModuleHandleExA(flags, (LPCSTR) closef, &owner)
      && GetModuleHandleExA(flags, (LPCSTR) get_file_runtime, &self)) {
    if (owner == self) {        /* lfs is linked into the same module */
      rt->get_fileno = _fileno;
      rt->locking = _locking;
      rt->setmode = _setmode;
      rt->get_errno = _errno;
      return 1;
    }
    rt->get_fileno =
        (int (__cdecl *) (FILE *)) GetProcAddress(owner, "olp_fileno");
    rt->locking =
        (int (__cdecl *) (int, int, long)) GetProcAddress(owner, "olp_locking");
    rt->setmode =
        (int (__cdecl *) (int, int)) GetProcAddress(owner, "olp_setmode");
    rt->get_errno =
        (int *(__cdecl *) (void)) GetProcAddress(owner, "olp_errno");
    if (rt->get_fileno && rt->locking && rt->setmode && rt->get_errno)
      return 1;
  }
  errno = ENOSYS;
  return 0;
}

/*
** Calls the method 'seek' of the file at index 1.
** Returns the new position or -1 on failure (with errno set).
*/
static long file_seek(lua_State * L, const char *whence, long offset)
{
  long pos;
  lua_getfield(L, 1, "seek");
  lua_pushvalue(L, 1);
  lua_pushstring(L, whence);
  lua_pushinteger(L, offset);
  lua_call(L, 3, 3);            /* position or nil, message, errno */
  if (lua_isnil(L, -3)) {
    pos = -1;
    errno = (int) lua_tointeger(L, -1);
  } else {
    pos = (long) lua_tointeger(L, -3);
  }
  lua_pop(L, 3);
  return pos;
}

/* Same as fseek and _locking for the file at index 1, 0 = up to the end */
static int file_locking(lua_State * L, FILE * fh, int lkmode, long start,
                        long len)
{
  file_runtime rt;
  int code;
  if (!get_file_runtime(L, &rt))
    return -1;
  if (!len && (len = file_seek(L, "end", 0L)) == -1)
    return -1;
  if (file_seek(L, "set", start) == -1)
    return -1;
  code = rt.locking(rt.get_fileno(fh), lkmode, len);
  if (code == -1)
    errno = *rt.get_errno();
  return code;
}

/* Same as _setmode for the file at index 1 */
static int file_setmode(lua_State * L, FILE * fh, int mode)
{
  file_runtime rt;
  int res;
  if (!get_file_runtime(L, &rt))
    return -1;
  res = rt.setmode(rt.get_fileno(fh), mode);
  if (res == -1)
    errno = *rt.get_errno();
  return res;
}

#endif


/*
**
*/
static int _file_lock(lua_State * L, FILE * fh, const char *mode,
                      const long start, long len, const char *funcname)
{
  int code;
#ifdef _WIN32
  /* lkmode valid values are:
     LK_LOCK    Locks the specified bytes. If the bytes cannot be locked,
     the program immediately tries again after 1 second.
     If, after 10 attempts, the bytes cannot be locked,
     the constant returns an error.
     LK_NBLCK   Locks the specified bytes. If the bytes cannot be locked,
     the constant returns an error.
     LK_NBRLCK  Same as _LK_NBLCK.
     LK_RLCK    Same as _LK_LOCK.
     LK_UNLCK   Unlocks the specified bytes, which must have been
     previously locked.

     Regions should be locked only briefly and should be unlocked
     before closing a file or exiting the program.

     http://msdn.microsoft.com/library/default.asp?url=/library/en-us/vclib/html/_crt__locking.asp
   */
  int lkmode;
  switch (*mode) {
  case 'r':
    lkmode = LK_NBLCK;
    break;
  case 'w':
    lkmode = LK_NBLCK;
    break;
  case 'u':
    lkmode = LK_UNLCK;
    break;
  default:
    return luaL_error(L, "%s: invalid mode", funcname);
  }
#ifdef LFS_FILE_RUNTIME
  code = file_locking(L, fh, lkmode, start, len);
#else
  if (!len) {
    fseek(fh, 0L, SEEK_END);
    len = ftell(fh);
  }
  fseek(fh, start, SEEK_SET);
#ifdef __BORLANDC__
  code = locking(fileno(fh), lkmode, len);
#else
  code = _locking(fileno(fh), lkmode, len);
#endif
#endif
#else
  struct flock f;
  switch (*mode) {
  case 'w':
    f.l_type = F_WRLCK;
    break;
  case 'r':
    f.l_type = F_RDLCK;
    break;
  case 'u':
    f.l_type = F_UNLCK;
    break;
  default:
    return luaL_error(L, "%s: invalid mode", funcname);
  }
  f.l_whence = SEEK_SET;
  f.l_start = (off_t) start;
  f.l_len = (off_t) len;
  code = fcntl(fileno(fh), F_SETLK, &f);
#endif
  return (code != -1);
}

#ifdef _WIN32
typedef struct lfs_Lock {
  HANDLE fd;
} lfs_Lock;
static int lfs_lock_dir(lua_State * L)
{
  size_t pathl;
  HANDLE fd;
  lfs_Lock *lock;
  char *ln;
  const char *lockfile = "/lockfile.lfs";
  const char *path = luaL_checklstring(L, 1, &pathl);
  /* Windows deletes the lockfile when the process ends, however it ends. So a
     lockfile in use is never stale, the number is only checked. */
  luaL_optnumber(L, 2, 0);
  ln = (char *) malloc(pathl + strlen(lockfile) + 1);
  if (!ln) {
    lua_pushnil(L);
    lua_pushstring(L, strerror(errno));
    return 2;
  }
  strcpy(ln, path);
  strcat(ln, lockfile);
  fd = CreateFile(ln, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
  free(ln);
  if (fd == INVALID_HANDLE_VALUE) {
    return lfs_win32_pusherror(L);
  }
  lock = (lfs_Lock *) lua_newuserdata(L, sizeof(lfs_Lock));
  lock->fd = fd;
  luaL_getmetatable(L, LOCK_METATABLE);
  lua_setmetatable(L, -2);
  return 1;
}

static int lfs_unlock_dir(lua_State * L)
{
  lfs_Lock *lock = (lfs_Lock *) luaL_checkudata(L, 1, LOCK_METATABLE);
  if (lock->fd != INVALID_HANDLE_VALUE) {
    CloseHandle(lock->fd);
    lock->fd = INVALID_HANDLE_VALUE;
  }
  return 0;
}
#else
typedef struct lfs_Lock {
  char *ln;
  time_t created;               /* date of the lockfile */
} lfs_Lock;

/*
** Creates the lockfile, a symbolic link. An existing one is replaced if it is
** older than 'seconds' (negative = never).
** Returns 0 if successful, -1 on failure (with errno set).
*/
static int create_lockfile(const char *ln, const char *path, lua_Number seconds)
{
  struct stat info;
  int fd, res, en;
  res = symlink("lock", ln);
  if (res == 0 || errno != EEXIST || seconds < 0)
    return res;
  /* Several processes may find the same stale lockfile. Only one at a time may
     check and replace it, otherwise the second one removes the new lockfile of
     the first one. The system releases this lock with the process. */
  fd = open(path, O_RDONLY);
#ifdef LOCK_EX
  if (fd != -1)
    flock(fd, LOCK_EX);
#endif
  if (lstat(ln, &info) == 0
      && difftime(time(NULL), info.st_mtime) > (double) seconds)
    unlink(ln);
  res = symlink("lock", ln);
  en = errno;
  if (fd != -1)
    close(fd);
  errno = en;
  return res;
}

static int lfs_lock_dir(lua_State * L)
{
  lfs_Lock *lock;
  size_t pathl;
  char *ln;
  const char *lockfile = "/lockfile.lfs";
  struct stat info;
  const char *path = luaL_checklstring(L, 1, &pathl);
  const lua_Number seconds = luaL_optnumber(L, 2, -1);
  lock = (lfs_Lock *) lua_newuserdata(L, sizeof(lfs_Lock));
  ln = (char *) malloc(pathl + strlen(lockfile) + 1);
  if (!ln) {
    lua_pushnil(L);
    lua_pushstring(L, strerror(errno));
    return 2;
  }
  strcpy(ln, path);
  strcat(ln, lockfile);
  if (create_lockfile(ln, path, seconds) == -1) {
    const int en = errno;
    free(ln);
    lua_pushnil(L);
    lua_pushstring(L, strerror(en));
    return 2;
  }
  lock->ln = ln;
  lock->created = lstat(ln, &info) == 0 ? info.st_mtime : 0;
  luaL_getmetatable(L, LOCK_METATABLE);
  lua_setmetatable(L, -2);
  return 1;
}

static int lfs_unlock_dir(lua_State * L)
{
  lfs_Lock *lock = (lfs_Lock *) luaL_checkudata(L, 1, LOCK_METATABLE);
  if (lock->ln) {
    /* not if another process has replaced it because it was stale */
    struct stat info;
    if (lstat(lock->ln, &info) == 0 && info.st_mtime == lock->created)
      unlink(lock->ln);
    free(lock->ln);
    lock->ln = NULL;
  }
  return 0;
}
#endif

static int lfs_g_setmode(lua_State * L, FILE * f, int arg)
{
  static const int mode[] = { _O_BINARY, _O_TEXT };
  static const char *const modenames[] = { "binary", "text", NULL };
  int op = luaL_checkoption(L, arg, NULL, modenames);
#ifdef LFS_FILE_RUNTIME
  int res = file_setmode(L, f, mode[op]);
#else
  int res = lfs_setmode(f, mode[op]);
#endif
  if (res != -1) {
    int i;
    lua_pushboolean(L, 1);
    for (i = 0; modenames[i] != NULL; i++) {
      if (mode[i] == res) {
        lua_pushstring(L, modenames[i]);
        return 2;
      }
    }
    lua_pushnil(L);
    return 2;
  } else {
    return pusherror(L, NULL);
  }
}

static int lfs_f_setmode(lua_State * L)
{
  return lfs_g_setmode(L, check_file(L, 1, "setmode"), 2);
}

/*
** Locks a file.
** @param #1 File handle.
** @param #2 String with lock mode ('w'rite, 'r'ead).
** @param #3 Number with start position (optional).
** @param #4 Number with length (optional).
*/
static int file_lock(lua_State * L)
{
  FILE *fh = check_file(L, 1, "lock");
  const char *mode = luaL_checkstring(L, 2);
  const long start = (long) luaL_optinteger(L, 3, 0);
  long len = (long) luaL_optinteger(L, 4, 0);
  if (_file_lock(L, fh, mode, start, len, "lock")) {
    lua_pushboolean(L, 1);
    return 1;
  } else {
    lua_pushnil(L);
    lua_pushfstring(L, "%s", strerror(errno));
    return 2;
  }
}


/*
** Unlocks a file.
** @param #1 File handle.
** @param #2 Number with start position (optional).
** @param #3 Number with length (optional).
*/
static int file_unlock(lua_State * L)
{
  FILE *fh = check_file(L, 1, "unlock");
  const long start = (long) luaL_optinteger(L, 2, 0);
  long len = (long) luaL_optinteger(L, 3, 0);
  if (_file_lock(L, fh, "u", start, len, "unlock")) {
    lua_pushboolean(L, 1);
    return 1;
  } else {
    lua_pushnil(L);
    lua_pushfstring(L, "%s", strerror(errno));
    return 2;
  }
}


/*
** Creates a link.
** @param #1 Object to link to.
** @param #2 Name of link.
** @param #3 True if link is symbolic (optional).
*/
static int make_link(lua_State * L)
{
  const char *oldpath = luaL_checkstring(L, 1);
  const char *newpath = luaL_checkstring(L, 2);
#ifndef _WIN32
  return pushresult(L,
                    (lua_toboolean(L, 3) ? symlink : link) (oldpath,
                                                            newpath),
                    NULL);
#else
  int symbolic = lua_toboolean(L, 3);
  STAT_STRUCT oldpathinfo;
  int is_dir = 0;
  const char *target = oldpath;
  if (symbolic && *oldpath != '/' && *oldpath != '\\'
      && !(*oldpath && oldpath[1] == ':')) {
    /* a relative link starts in the directory of the link */
    const char *name = newpath + strlen(newpath);
    while (name > newpath && !strchr("/\\:", name[-1]))
      name--;
    lua_pushlstring(L, newpath, name - newpath);
    lua_pushstring(L, oldpath);
    lua_concat(L, 2);
    target = lua_tostring(L, -1);
  }
  if (STAT_FUNC(target, &oldpathinfo) == 0) {
    is_dir = S_ISDIR(oldpathinfo.st_mode) != 0;
  }
  if (!symbolic && is_dir) {
    lua_pushnil(L);
    lua_pushstring(L,
                   "hard links to directories are not supported on Windows");
    return 2;
  }

  int result;
  if (symbolic) {
    /* 2 = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE: no administrator is
       necessary in the developer mode, unknown before Windows 10 1703 */
    result = CreateSymbolicLink(newpath, oldpath, is_dir | 2);
    if (!result && GetLastError() == ERROR_INVALID_PARAMETER)
      result = CreateSymbolicLink(newpath, oldpath, is_dir);
  } else {
    result = CreateHardLink(newpath, oldpath, NULL);
  }

  if (!result)
    return lfs_win32_pusherror(L);
  lua_pushboolean(L, 1);
  return 1;
#endif
}


/*
** Creates a directory.
** @param #1 Directory path.
*/
static int make_dir(lua_State * L)
{
  const char *path = luaL_checkstring(L, 1);
  return pushresult(L, lfs_mkdir(path), NULL);
}


/*
** Removes a directory.
** @param #1 Directory path.
*/
static int remove_dir(lua_State * L)
{
  const char *path = luaL_checkstring(L, 1);
  return pushresult(L, rmdir(path), NULL);
}


#ifdef _WIN32

/* Code page of file names in the C runtime and in the "A" functions */
#define LFS_CODEPAGE (AreFileApisANSI() ? CP_ACP : CP_OEMCP)

/* A character of a file name takes up to 4 bytes, depending on the code page.
   The names in struct _finddata_t have only 260 bytes. */
#define LFS_MAXNAMELEN (4 * MAX_PATH)

/*
** Opens the directory and reads its first entry.
** Returns 1 if successful, 0 on failure (with errno set).
*/
static int dir_open(lua_State * L, dir_data * d, const char *path)
{
  wchar_t *pattern;
  DWORD attributes, error;
  int len = MultiByteToWideChar(LFS_CODEPAGE, 0, path, -1, NULL, 0);
  if (len <= 1) {               /* empty path */
    errno = ENOENT;
    return 0;
  }
  /* space for path (with '\0'), separator and '*' */
  pattern = (wchar_t *) lua_newuserdata(L, (len + 2) * sizeof(wchar_t));
  MultiByteToWideChar(LFS_CODEPAGE, 0, path, -1, pattern, len);
  len--;
  if (pattern[len - 1] != L'/' && pattern[len - 1] != L'\\')
    pattern[len++] = L'\\';
  pattern[len] = L'*';
  pattern[len + 1] = L'\0';

  d->hFile = _wfindfirst(pattern, &d->entry);
  if (d->hFile != -1) {
    d->first = 1;
    lua_pop(L, 1);              /* pattern */
    return 1;
  }
  error = GetLastError();
  if (error == ERROR_ACCESS_DENIED) {
    errno = EACCES;
  } else if (error == ERROR_DIRECTORY) {
    errno = ENOTDIR;
  } else if (errno == ENOENT) {
    /* the root directory of an empty drive does not even contain "." */
    pattern[len] = L'\0';
    attributes = GetFileAttributesW(pattern);
    if (attributes != INVALID_FILE_ATTRIBUTES
        && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
      lua_pop(L, 1);            /* pattern */
      return 1;
    }
    errno = ENOENT;
  }
  return 0;
}

#endif

/*
** Directory iterator
*/
static int dir_iter(lua_State * L)
{
#ifdef _WIN32
  char name[LFS_MAXNAMELEN];
#else
  struct dirent *entry;
#endif
  dir_data *d = (dir_data *) luaL_checkudata(L, 1, DIR_METATABLE);
  luaL_argcheck(L, d->closed == 0, 1, "closed directory");
#ifdef _WIN32
  if (d->first) {
    d->first = 0;
  } else if (d->hFile == -1 || _wfindnext(d->hFile, &d->entry) == -1) {
    int failed = d->hFile != -1 && errno != ENOENT;
    int en = errno;
    /* no more entries => close directory */
    if (d->hFile != -1)
      _findclose(d->hFile);
    d->closed = 1;
    if (failed)
      return luaL_error(L, "cannot read directory: %s", strerror(en));
    return 0;
  }
  if (!WideCharToMultiByte(LFS_CODEPAGE, 0, d->entry.name, -1,
                           name, sizeof(name), NULL, NULL))
    return luaL_error(L, "cannot convert file name to the code page");
  lua_pushstring(L, name);
  return 1;
#else
  if ((entry = readdir(d->dir)) != NULL) {
    lua_pushstring(L, entry->d_name);
    return 1;
  } else {
    /* no more entries => close directory */
    closedir(d->dir);
    d->closed = 1;
    return 0;
  }
#endif
}


/*
** Closes directory iterators
*/
static int dir_close(lua_State * L)
{
  dir_data *d = (dir_data *) luaL_checkudata(L, 1, DIR_METATABLE);
#ifdef _WIN32
  if (!d->closed && d->hFile != -1) {
    _findclose(d->hFile);
  }
#else
  if (!d->closed && d->dir) {
    closedir(d->dir);
  }
#endif
  d->closed = 1;
  return 0;
}


/*
** Factory of directory iterators
*/
static int dir_iter_factory(lua_State * L)
{
  const char *path = luaL_checkstring(L, 1);
  dir_data *d;
  lua_pushcfunction(L, dir_iter);
  d = (dir_data *) lua_newuserdata(L, sizeof(dir_data));
  luaL_getmetatable(L, DIR_METATABLE);
  lua_setmetatable(L, -2);
  d->closed = 0;
#ifdef _WIN32
  d->hFile = -1;
  d->first = 0;
  if (!dir_open(L, d, path))
#else
  d->dir = opendir(path);
  if (d->dir == NULL)
#endif
    luaL_error(L, "cannot open %s: %s", path, strerror(errno));
#if LUA_VERSION_NUM >= 504
  lua_pushnil(L);
  lua_pushvalue(L, -2);
  return 4;
#else
  return 2;
#endif
}


/*
** Creates directory metatable.
*/
static int dir_create_meta(lua_State * L)
{
  luaL_newmetatable(L, DIR_METATABLE);

  /* Method table */
  lua_newtable(L);
  lua_pushcfunction(L, dir_iter);
  lua_setfield(L, -2, "next");
  lua_pushcfunction(L, dir_close);
  lua_setfield(L, -2, "close");

  /* Metamethods */
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, dir_close);
  lua_setfield(L, -2, "__gc");

#if LUA_VERSION_NUM >= 504
  lua_pushcfunction(L, dir_close);
  lua_setfield(L, -2, "__close");
#endif
  return 1;
}


/*
** Creates lock metatable.
*/
static int lock_create_meta(lua_State * L)
{
  luaL_newmetatable(L, LOCK_METATABLE);

  /* Method table */
  lua_newtable(L);
  lua_pushcfunction(L, lfs_unlock_dir);
  lua_setfield(L, -2, "free");

  /* Metamethods */
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, lfs_unlock_dir);
  lua_setfield(L, -2, "__gc");
  return 1;
}


/*
** Convert the inode protection mode to a string.
*/
#ifdef _WIN32
static const char *mode2string(unsigned short mode)
{
#else
static const char *mode2string(mode_t mode)
{
#endif
  if (S_ISREG(mode))
    return "file";
  else if (S_ISDIR(mode))
    return "directory";
  else if (S_ISLNK(mode))
    return "link";
  else if (S_ISSOCK(mode))
    return "socket";
  else if (S_ISFIFO(mode))
    return "named pipe";
  else if (S_ISCHR(mode))
    return "char device";
  else if (S_ISBLK(mode))
    return "block device";
  else
    return "other";
}


/*
** Set access time and modification values for a file.
** @param #1 File path.
** @param #2 Access time in seconds, current time is used if missing.
** @param #3 Modification time in seconds, access time is used if missing.
*/
static int file_utime(lua_State * L)
{
  const char *file = luaL_checkstring(L, 1);
  struct utimbuf utb, *buf;

  /* set to current date/time */
  if (lua_isnoneornil(L, 2) && lua_isnoneornil(L, 3))
    buf = NULL;
  else {
    utb.actime = (time_t) luaL_optnumber(L, 2, (lua_Number) time(NULL));
    utb.modtime = (time_t) luaL_optinteger(L, 3, utb.actime);
    buf = &utb;
  }

  return pushresult(L, utime(file, buf), NULL);
}


/* inode protection mode */
static void push_st_mode(lua_State * L, STAT_STRUCT * info)
{
  lua_pushstring(L, mode2string(info->st_mode));
}

/* device inode resides on */
static void push_st_dev(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_dev);
}

/* inode's number */
static void push_st_ino(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_ino);
}

/* number of hard links to the file */
static void push_st_nlink(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_nlink);
}

/* user-id of owner */
static void push_st_uid(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_uid);
}

/* group-id of owner */
static void push_st_gid(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_gid);
}

/* device type, for special file inode */
static void push_st_rdev(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_rdev);
}

/* time of last access */
static void push_st_atime(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_atime);
}

/* time of last data modification */
static void push_st_mtime(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_mtime);
}

/* time of last file status change */
static void push_st_ctime(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_ctime);
}

/* file size, in bytes */
static void push_st_size(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_size);
}

#ifndef _WIN32
/* blocks allocated for file */
static void push_st_blocks(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_blocks);
}

/* optimal file system I/O blocksize */
static void push_st_blksize(lua_State * L, STAT_STRUCT * info)
{
  lua_pushinteger(L, (lua_Integer) info->st_blksize);
}
#endif

 /*
  ** Convert the inode protection mode to a permission list.
  */

#ifdef _WIN32
static const char *perm2string(unsigned short mode)
{
  static char perms[10] = "---------";
  int i;
  for (i = 0; i < 9; i++)
    perms[i] = '-';
  if (mode & _S_IREAD) {
    perms[0] = 'r';
    perms[3] = 'r';
    perms[6] = 'r';
  }
  if (mode & _S_IWRITE) {
    perms[1] = 'w';
    perms[4] = 'w';
    perms[7] = 'w';
  }
  if (mode & _S_IEXEC) {
    perms[2] = 'x';
    perms[5] = 'x';
    perms[8] = 'x';
  }
  return perms;
}
#else
static const char *perm2string(mode_t mode)
{
  static char perms[10] = "---------";
  int i;
  for (i = 0; i < 9; i++)
    perms[i] = '-';
  if (mode & S_IRUSR)
    perms[0] = 'r';
  if (mode & S_IWUSR)
    perms[1] = 'w';
  if (mode & S_IXUSR)
    perms[2] = 'x';
  if (mode & S_IRGRP)
    perms[3] = 'r';
  if (mode & S_IWGRP)
    perms[4] = 'w';
  if (mode & S_IXGRP)
    perms[5] = 'x';
  if (mode & S_IROTH)
    perms[6] = 'r';
  if (mode & S_IWOTH)
    perms[7] = 'w';
  if (mode & S_IXOTH)
    perms[8] = 'x';
  return perms;
}
#endif

/* permssions string */
static void push_st_perm(lua_State * L, STAT_STRUCT * info)
{
  lua_pushstring(L, perm2string(info->st_mode));
}

typedef void (*_push_function)(lua_State * L, STAT_STRUCT * info);

struct _stat_members {
  const char *name;
  _push_function push;
};

struct _stat_members members[] = {
  { "mode", push_st_mode },
  { "dev", push_st_dev },
  { "ino", push_st_ino },
  { "nlink", push_st_nlink },
  { "uid", push_st_uid },
  { "gid", push_st_gid },
  { "rdev", push_st_rdev },
  { "access", push_st_atime },
  { "modification", push_st_mtime },
  { "change", push_st_ctime },
  { "size", push_st_size },
  { "permissions", push_st_perm },
#ifndef _WIN32
  { "blocks", push_st_blocks },
  { "blksize", push_st_blksize },
#endif
  { NULL, NULL }
};

/*
** Get file or symbolic link information
*/
static int _file_info_(lua_State * L,
                       int (*st)(const char *, STAT_STRUCT *))
{
  STAT_STRUCT info;
  const char *file = luaL_checkstring(L, 1);
  int i;

  if (st(file, &info)) {
    lua_pushnil(L);
    lua_pushfstring(L, "cannot obtain information from file '%s': %s",
                    file, strerror(errno));
    lua_pushinteger(L, errno);
    return 3;
  }
  if (lua_isstring(L, 2)) {
    const char *member = lua_tostring(L, 2);
    for (i = 0; members[i].name; i++) {
      if (strcmp(members[i].name, member) == 0) {
        /* push member value and return */
        members[i].push(L, &info);
        return 1;
      }
    }
    /* member not found */
    return luaL_error(L, "invalid attribute name '%s'", member);
  }
  /* creates a table if none is given, removes extra arguments */
  lua_settop(L, 2);
  if (!lua_istable(L, 2)) {
    lua_newtable(L);
  }
  /* stores all members in table on top of the stack */
  for (i = 0; members[i].name; i++) {
    lua_pushstring(L, members[i].name);
    members[i].push(L, &info);
    lua_rawset(L, -3);
  }
  return 1;
}


/*
** Get file information using stat.
*/
static int file_info(lua_State * L)
{
  return _file_info_(L, STAT_FUNC);
}


/*
** Push the symlink target to the top of the stack.
** Assumes the file name is at position 1 of the stack.
** Returns 1 if successful (with the target on top of the stack),
** 0 on failure (with stack unchanged, and errno set).
*/
static int push_link_target(lua_State * L)
{
  const char *file = luaL_checkstring(L, 1);
#ifdef _WIN32
  lfs_reparse_buffer link;
  const WCHAR *name;
  int len, size;
  char *target;
  if (!lfs_win32_readlink(file, &link))
    return 0;
  name = link.data.names;
  if (link.data.tag == IO_REPARSE_TAG_SYMLINK)
    name += sizeof(DWORD) / sizeof(WCHAR);
  if (link.data.print_length > 0) {
    name += link.data.print_offset / sizeof(WCHAR);
    len = link.data.print_length / sizeof(WCHAR);
  } else {                      /* optional, the other name is for the kernel */
    name += link.data.substitute_offset / sizeof(WCHAR);
    len = link.data.substitute_length / sizeof(WCHAR);
    if (len > 4 && wcsncmp(name, L"\\??\\", 4) == 0) {
      name += 4;
      len -= 4;
    }
  }
  size = WideCharToMultiByte(LFS_CODEPAGE, 0, name, len, NULL, 0, NULL, NULL);
  target = (char *) lua_newuserdata(L, size + 1);
  WideCharToMultiByte(LFS_CODEPAGE, 0, name, len, target, size, NULL, NULL);
  lua_pushlstring(L, target, size);
  lua_remove(L, -2);
  return 1;
#else
  char *target = NULL;
  int tsize = 0, size = 256;        /* size = initial buffer capacity */
  int ok = 0;
  while (!ok) {
    char *target2 = (char *)realloc(target, size);
    if (!target2) {             /* failed to allocate */
      break;
    }
    target = target2;
    tsize = (int)readlink(file, target, size);
    if (tsize < 0) {            /* a readlink() error occurred */
      break;
    }
    if (tsize < size) {
      ok = 1;
      break;
    }
    /* possibly truncated readlink() result, double size and retry */
    size *= 2;
  }
  if (ok) {
    target[tsize] = '\0';
    lua_pushlstring(L, target, tsize);
  }
  free(target);
  return ok;
#endif
}

/*
** Get symbolic link information using lstat.
*/
static int link_info(lua_State * L)
{
  int ret;
  if (lua_isstring(L, 2) && (strcmp(lua_tostring(L, 2), "target") == 0)) {
    int ok = push_link_target(L);
    return ok ? 1 : pusherror(L, "could not obtain link target");
  }
  ret = _file_info_(L, LSTAT_FUNC);
  if (ret == 1 && lua_type(L, -1) == LUA_TTABLE) {
    int ok = push_link_target(L);
    if (ok) {
      lua_setfield(L, -2, "target");
    }
  }
  return ret;
}


/*
** Assumes the table is on top of the stack.
*/
static void set_info(lua_State * L)
{
  lua_pushliteral(L,
                  "LuaFileSystem is a Lua library developed to complement "
                  "the set of functions related to file systems offered by "
                  "the standard Lua distribution");
  lua_setfield(L, -2, "_DESCRIPTION");
  lua_pushliteral(L, "LuaFileSystem " LFS_VERSION);
  lua_setfield(L, -2, "_VERSION");
}


static const struct luaL_Reg fslib[] = {
  { "attributes", file_info },
  { "chdir", change_dir },
  { "currentdir", get_dir },
  { "dir", dir_iter_factory },
  { "link", make_link },
  { "lock", file_lock },
  { "mkdir", make_dir },
  { "rmdir", remove_dir },
  { "symlinkattributes", link_info },
  { "setmode", lfs_f_setmode },
  { "touch", file_utime },
  { "unlock", file_unlock },
  { "lock_dir", lfs_lock_dir },
  { NULL, NULL },
};

LFS_EXPORT int luaopen_lfs(lua_State * L)
{
  dir_create_meta(L);
  lock_create_meta(L);
  new_lib(L, fslib);
  lua_pushvalue(L, -1);
  lua_setglobal(L, LFS_LIBNAME);
  set_info(L);
  return 1;
}
