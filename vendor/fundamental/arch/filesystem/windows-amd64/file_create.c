#include <windows.h>

int fun_platform_file_create(const char *path)
{
	wchar_t wide_path[MAX_PATH];
	int converted =
		MultiByteToWideChar(CP_UTF8, 0, path, -1, wide_path, MAX_PATH);
	if (converted == 0)
		return -1;

	HANDLE handle = CreateFileW(wide_path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
								CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (handle == INVALID_HANDLE_VALUE)
		return -1;

	CloseHandle(handle);
	return 0;
}