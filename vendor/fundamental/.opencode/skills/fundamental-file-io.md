---
name: fundamental-file-io
description: File I/O operations with Fundamental Library - read, write, append, and check file existence
license: MIT
compatibility: Complements fundamental-expert skill
metadata:
  author: fundamental-library
  version: "1.0"
  category: file-operations
  related: fundamental-memory, fundamental-directory
---

# Fundamental Library - File I/O Skill

I provide copy-paste examples for file operations using the Fundamental Library.

---

## Quick Reference

| Task | Function | Example |
|------|----------|---------|
| Read file | `fun_read_file_in_memory()` | See below |
| Write file | `fun_write_memory_to_file()` | See below |
| Append file | `fun_append_memory_to_file()` | See below |
| Open a handle | `fun_file_open()` | See below |
| Ranged read | `fun_file_read_at()` | See below |
| Ranged write | `fun_file_write_at()` | See below |
| Read whole file | `fun_file_read_whole()` | See below |
| Flush to storage | `fun_file_flush()` | See below |
| Close a handle | `fun_file_close()` | See below |
| Check exists | `fun_file_exists()` | See below |
| Stream read | `fun_stream_from_file()` + `fun_stream_read()` | See below |
| Memory stream | `fun_stream_from_memory()` | See below |

**See Also:** [fundamental-memory](fundamental-memory.md) for allocation patterns, [fundamental-directory](fundamental-directory.md) for directory operations

---

## Task: Reuse One Open File (Handle API)

Open once, then issue ranged reads and writes on the same handle. The handle is
caller-owned: zero-initialise it, do not move it while an operation is pending.
`FileMode` and the adaptive state live on the handle, so `read_at` / `write_at`
take no mode.

```c
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"
#include "fundamental/console/console.h"

int handle_example(void)
{
    FileHandle handle = { 0 };
    ErrorResult error = fun_async_await_result(
        fun_file_open(&handle, "path/to/file.bin", FUN_FILE_READ,
                      FILE_MODE_AUTO),
        -1);
    if (fun_error_is_error(error)) {
        fun_console_error_line("Failed to open file");
        return 1;
    }

    uint64_t size = 0;
    error = fun_async_await_result(fun_file_size_of(&handle, &size), -1);
    if (fun_error_is_error(error)) {
        (void)fun_async_await_result(fun_file_close(&handle), -1);
        return 1;
    }

    char head[64];
    size_t got = 0;
    error = fun_async_await_result(
        fun_file_read_at(&handle, 0, head, sizeof head, &got), -1);
    /* got == 0 means the read started at or past the end of the file;
       an error leaves got untouched. */
    if (fun_error_is_error(error)) {
        (void)fun_async_await_result(fun_file_close(&handle), -1);
        return 1;
    }

    (void)fun_async_await_result(fun_file_close(&handle), -1);
    return 0;
}
```

Writing and durability:

```c
FileHandle handle = { 0 };
if (fun_error_is_error(fun_async_await_result(
        fun_file_open(&handle, "path/to/out.bin",
                      FUN_FILE_WRITE | FUN_FILE_TRUNCATE, FILE_MODE_MMAP),
        -1)))
    return 1;

/* ASYNC_COMPLETED means exactly this many bytes were written. */
if (fun_error_is_error(fun_async_await_result(
        fun_file_write_at(&handle, 0, data, length), -1))) { /* ... */ }

/* ASYNC is a no-op; SYNC/FULL issue fsync / FlushFileBuffers. */
if (fun_error_is_error(fun_async_await_result(
        fun_file_flush(&handle, FILE_DURABILITY_SYNC), -1))) { /* ... */ }

(void)fun_async_await_result(fun_file_close(&handle), -1);
```

Key rules:

- `fun_file_open` flags: `FUN_FILE_READ`, `FUN_FILE_WRITE`, `FUN_FILE_APPEND`,
  `FUN_FILE_TRUNCATE`, `FUN_FILE_REQUIRE_EXISTING`, `FUN_FILE_FOLLOW_LINKS`.
  A read-only open never creates; without `FUN_FILE_FOLLOW_LINKS` a symlink or
  non-regular target is refused (`PATH_INVALID` / `FILE_NOT_REGULAR`).
- `got < capacity` is the end of the file, not an error. `read_at` clamps to the
  handle's size for a regular file; a pipe (size unknown) is read up to
  `capacity`.
- `FUN_FILE_APPEND` handles take their offset from the end of the file; a
  non-zero offset passed to `fun_file_write_at` is `FILE_INVALID_ARGUMENT`.
- `fun_file_read_whole` fails with `BUFFER_TOO_SMALL` when the allocator's
  capacity for `dest` is smaller than the file.
- A synchronous flush on a read-only handle, a write on a read-only handle and a
  read on a write-only handle are `FILE_INVALID_ARGUMENT`; operations on a
  closed handle are `FILE_NOT_OPEN`.
- `fun_file_close` drains deferred ring completions first; if a cancelled
  transfer still references the handle it returns `FILE_IO_FAILED` and keeps the
  handle open (retry after a later ring operation of the same kind).
- Build lists: a program that compiles `fileRead.c`, `fileWrite.c` or
  `fileAppend.c` must also compile `arch/file/<platform>/fileHandle.c`.

---

## Task: Read a File

Read entire file contents into a pre-allocated buffer.

```c
#include "file/file.h"
#include "memory/memory.h"
#include "console/console.h"

int read_file_example(void)
{
    // STEP 1: Allocate buffer for file contents
    MemoryResult mem_result = fun_memory_allocate(4096);
    if (fun_error_is_error(mem_result.error)) {
        fun_console_error_line("Failed to allocate memory");
        return 1;
    }
    Memory buffer = mem_result.value;
    
    // STEP 2: Read file asynchronously
    AsyncResult read_result = fun_read_file_in_memory((Read){
        .file_path = "path/to/file.txt",
        .output = buffer,
        .bytes_to_read = 4096,
        .offset = 0
    });
    
    // STEP 3: Wait for completion
    fun_async_await(&read_result, -1);
    
    // STEP 4: Check for errors
    if (read_result.status == ASYNC_ERROR) {
        fun_console_error_line("Failed to read file");
        fun_memory_free(&buffer);
        return 1;
    }
    
    // STEP 5: Use file contents
    // buffer now contains the file data
    fun_console_write_line("File read successfully");
    
    // STEP 6: Cleanup
    voidResult free_result = fun_memory_free(&buffer);
    
    return 0;
}
```

**Key Points:**
- Buffer must be pre-allocated (caller-allocated memory pattern)
- Async operation requires `fun_async_await(&result, -1)` to block until complete
- Always check `read_result.status` for `ASYNC_ERROR`
- Free memory even on error paths

---

## Task: Write to a File

Write data from memory buffer to a file.

```c
#include "file/file.h"
#include "memory/memory.h"
#include "console/console.h"

int write_file_example(void)
{
    // STEP 1: Prepare data to write
    MemoryResult mem_result = fun_memory_allocate(256);
    if (fun_error_is_error(mem_result.error)) {
        return 1;
    }
    Memory buffer = mem_result.value;
    
    // Copy or fill buffer with data
    const char *data = "Hello, World!";
    fun_string_copy(data, buffer);
    
    // STEP 2: Write to file
    AsyncResult write_result = fun_write_memory_to_file((Write){
        .file_path = "output.txt",
        .input = buffer,
        .bytes_to_write = 13,  // Length of data
        .offset = 0
    });
    
    // STEP 3: Wait and check
    fun_async_await(&write_result, -1);
    
    if (write_result.status == ASYNC_ERROR) {
        fun_console_error_line("Failed to write file");
        fun_memory_free(&buffer);
        return 1;
    }
    
    fun_console_write_line("File written successfully");
    
    // STEP 4: Cleanup
    fun_memory_free(&buffer);
    
    return 0;
}
```

**Key Points:**
- Specify exact `bytes_to_write` - won't null-terminate automatically
- File is overwritten if it exists (use append for adding to existing files)
- Parent directories must exist (create them first if needed)

---

## Task: Check if File Exists

Check whether a file exists at the specified path.

```c
#include "filesystem/filesystem.h"
#include "console/console.h"

int check_file_exists_example(void)
{
    // Check if file exists
    BoolResult exists_result = fun_file_exists("path/to/file.txt");
    
    if (fun_error_is_error(exists_result.error)) {
        fun_console_error_line("Error checking file existence");
        return 1;
    }
    
    if (exists_result.value) {
        fun_console_write_line("File exists");
    } else {
        fun_console_write_line("File does not exist");
    }
    
    return 0;
}
```

**Note:** `fun_file_exists()` is part of the path-type-refactor change. Until then, check for file existence by attempting to open and handling the error.

**Alternative (current API):**
```c
// Try to read file - if it fails with NOT_FOUND, it doesn't exist
AsyncResult result = fun_read_file_in_memory((Read){
    .file_path = "path/to/file.txt",
    .output = buffer,
    .bytes_to_read = 1
});
fun_async_await(&result, -1);

if (result.status == ASYNC_ERROR) {
    // File doesn't exist or can't be read
}
```

---

## Task: Append to a File

Append data to the end of an existing file.

```c
#include "file/file.h"
#include "memory/memory.h"

int append_file_example(void)
{
    // Prepare data to append
    MemoryResult mem_result = fun_memory_allocate(128);
    if (fun_error_is_error(mem_result.error)) {
        return 1;
    }
    Memory buffer = mem_result.value;
    
    const char *data = "\nAppended line";
    fun_string_copy(data, buffer);
    
    // Append to file (adds to end)
    AsyncResult append_result = fun_append_memory_to_file((Append){
        .file_path = "log.txt",
        .input = buffer,
        .bytes_to_append = 14  // Length of data
    });
    
    fun_async_await(&append_result, -1);
    
    if (append_result.status == ASYNC_ERROR) {
        fun_console_error_line("Failed to append");
        fun_memory_free(&buffer);
        return 1;
    }
    
    fun_memory_free(&buffer);
    return 0;
}
```

**Key Points:**
- Creates file if it doesn't exist
- Data is added to end of file (unlike write which overwrites)
- Useful for logging, accumulating data

---

## Task: Stream-Based File Reading (Large Files)

For files larger than available memory, wrap a caller-owned `FileHandle` in a
pull-based `FunStream` and read in chunks.

```c
#include "fundamental/stream/stream.h"
#include "fundamental/file/file.h"
#include "fundamental/console/console.h"

int stream_read_example(void)
{
    // STEP 1: Open the file into a caller-owned handle
    FileHandle handle = { 0 };
    if (fun_error_is_error(fun_async_await_result(
            fun_file_open(&handle, "large_file.txt", FUN_FILE_READ,
                          FILE_MODE_AUTO),
            -1))) {
        fun_console_error_line("Failed to open file");
        return 1;
    }

    // STEP 2: Wrap the handle in a file stream
    FunFileStreamState state = { 0 };
    FunStream stream = { 0 };
    if (fun_error_is_error(fun_async_await_result(
            fun_stream_from_file(&state, &handle, &stream), -1))) {
        (void)fun_async_await_result(fun_file_close(&handle), -1);
        fun_console_error_line("Failed to create stream");
        return 1;
    }

    // STEP 3: Pull chunks until EOF (got == 0)
    char chunk[4096];
    size_t got = 0;
    for (;;) {
        if (fun_error_is_error(fun_async_await_result(
                fun_stream_read(&stream, chunk, sizeof chunk, &got), -1)))
            break;      // read error
        if (got == 0)
            break;      // EOF
        // Process chunk (got bytes)
    }

    // STEP 4: Close the handle (the stream owns no resources)
    (void)fun_async_await_result(fun_file_close(&handle), -1);
    return 0;
}
```

**Key Points:**
- The file stream is non-owning: it wraps a caller-owned `FileHandle` and never
  opens, closes, flushes or sizes it.
- Pull-based: each `fun_stream_read` fills a caller buffer and advances the
  stream's own offset. `got == 0` on a completed read is EOF; a short read
  (`got < capacity`) is not an error.
- A memory provider is available for buffers: `fun_stream_from_memory(&state,
  data, length, &stream)` reads synchronously with `fun_memory_copy`.
- Two streams over one handle at different offsets do not interfere.

---

## Error Handling

Common file operation error codes:

| Error Code | Meaning | Action |
|------------|---------|--------|
| `ERROR_CODE_NO_ERROR` | Success | Continue normally |
| `ERROR_CODE_DIRECTORY_NOT_FOUND` | Path doesn't exist | Create directory or check path |
| `ERROR_CODE_PERMISSION_DENIED` | No read/write access | Check permissions |
| `ERROR_CODE_BUFFER_TOO_SMALL` | Buffer insufficient | Allocate larger buffer |
| `ERROR_CODE_NULL_POINTER` | NULL parameter | Check all parameters |

**Pattern for all file operations:**

```c
AsyncResult result = fun_read_file_in_memory(params);
fun_async_await(&result, -1);

if (result.status == ASYNC_ERROR) {
    // Handle error based on result.error.code
    switch (result.error.code) {
        case ERROR_CODE_DIRECTORY_NOT_FOUND:
            // File path doesn't exist
            break;
        case ERROR_CODE_PERMISSION_DENIED:
            // No access
            break;
        default:
            // Other error
            break;
    }
    return 1;
}

// Success - use the data
```

---

## Memory Management

**Always follow this pattern:**

```c
// 1. Allocate
MemoryResult r = fun_memory_allocate(size);
if (fun_error_is_error(r.error)) return 1;

// 2. Use with file operations
// ... file read/write ...

// 3. Free (even on error paths!)
fun_memory_free(&r.value);
```

**Common Pitfalls:**

❌ **Forgetting to free on error:**
```c
MemoryResult r = fun_memory_allocate(1024);
AsyncResult read = fun_read_file_in_memory(...);
fun_async_await(&read, -1);
if (read.status == ASYNC_ERROR) {
    return 1;  // LEAK! Buffer not freed
}
fun_memory_free(&r.value);
```

✅ **Correct - free on all paths:**
```c
MemoryResult r = fun_memory_allocate(1024);
AsyncResult read = fun_read_file_in_memory(...);
fun_async_await(&read, -1);
if (read.status == ASYNC_ERROR) {
    fun_memory_free(&r.value);  // Free before return
    return 1;
}
fun_memory_free(&r.value);
```

---

## Buffer Sizing Guidelines

| Use Case | Recommended Size |
|----------|-----------------|
| Small config files | 256-512 bytes |
| Text files | 4096 bytes (4KB) |
| Binary files | 8192-16384 bytes |
| Stream buffer | 4096 bytes (reused) |
| Unknown size | Start with 4096, check if buffer too small |

---

## See Also

- **[fundamental-memory.md](fundamental-memory.md)** - Memory allocation patterns
- **[fundamental-directory.md](fundamental-directory.md)** - Directory operations
- **[file/file.h](../../include/file/file.h)** - Complete API reference
