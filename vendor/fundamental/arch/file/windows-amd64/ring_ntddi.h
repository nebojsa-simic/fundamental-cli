#pragma once

/*
 * Pin the Windows version macros before the first <windows.h> include so the
 * declarations the ring strategies rely on do not depend on the toolchain's
 * defaults. mingw toolchains default _WIN32_WINNT to Windows 7 and newer ones
 * default it to Windows 10, which changes whether winbase.h declares
 * FILE_WRITE_FLAGS and FILE_FLUSH_MODE (it does at NTDDI_WIN10_NI and above).
 * The IoRing strategies need the Windows 11 additions (BuildIoRingWriteFile /
 * BuildIoRingFlushFile), so require that NTDDI level while keeping the Win32
 * baseline at Windows 7, matching the toolchains the code was written for.
 *
 * Include this header first in every translation unit that uses
 * ring_shared.h.
 */
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000C /* NTDDI_WIN10_NI */
#elif NTDDI_VERSION < 0x0A00000C
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000C /* NTDDI_WIN10_NI */
#endif
