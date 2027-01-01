/* Older MinGW headers do not declare FILE_WRITE_FLAGS and FILE_FLUSH_MODE,
 * which ioringapi.h requires. Newer headers (mingw-w64 v11+ and the Windows
 * SDK) declare them in winbase.h when <windows.h> is first included with
 * NTDDI_VERSION >= NTDDI_WIN10_NI; ring_ntddi.h pins that before <windows.h>,
 * so only define the fallback types when NTDDI_WIN10_NI is unavailable. */
#if !defined(NTDDI_WIN10_NI)
typedef UINT32 FILE_WRITE_FLAGS;
#define FILE_WRITE_FLAGS_NONE ((FILE_WRITE_FLAGS)0)
#endif

#if !defined(NTDDI_WIN10_NI)
typedef UINT32 FILE_FLUSH_MODE;
#define FILE_FLUSH_MODE_DEFAULT ((FILE_FLUSH_MODE)0)
#endif
