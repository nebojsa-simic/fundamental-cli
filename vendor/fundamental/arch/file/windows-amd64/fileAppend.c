#include "fileWrite.h"

/*
 * Append is a write on an append handle: the strategy writes at the end of the
 * file (mmap takes the position from the size it reads, the ring submits offset
 * -1, which FILE_APPEND_DATA turns into an atomic append). The former mmap/ring
 * append state machines are gone; this file keeps only the one-shot entry point.
 */
AsyncResult fun_append_memory_to_file(Append parameters)
{
	return file_one_shot_write((OneShotWriteRequest){
		.file_path = parameters.file_path,
		.input = parameters.input,
		.bytes_to_write = parameters.bytes_to_append,
		.offset = 0,
		.mode = parameters.mode,
		.durability_mode = parameters.durability_mode,
		.adaptive = parameters.adaptive,
		.extra_flags = FUN_FILE_APPEND,
	});
}
