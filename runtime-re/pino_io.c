/*
 * pino_io.c - panics, console and file I/O, processes, paths, time, and random numbers.
 *
 * Thin hub compiling the internal I/O subsystem under runtime-re/io/ (.inc modules)
 * as a single C99 translation unit with zero exported internal helpers.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "pino_rt.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <windows.h>
#ifndef CP_UTF8
/* Bundled TCC imports these kernel32 functions but omits winnls.h. */
#define CP_UTF8 65001
WINBASEAPI int WINAPI MultiByteToWideChar(UINT, DWORD, LPCSTR, int, LPWSTR, int);
WINBASEAPI int WINAPI WideCharToMultiByte(UINT, DWORD, LPCWSTR, int, LPSTR, int, LPCSTR, LPBOOL);
#endif
#else
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include "io/io_console.inc"
#include "io/io_files.inc"
#include "io/io_process.inc"
#include "io/io_paths_os.inc"
