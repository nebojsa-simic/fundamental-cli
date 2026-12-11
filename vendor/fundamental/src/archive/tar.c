#include "fundamental/archive/archive.h"

#define TAR_BLOCK 512

static int bytes_equal(const uint8_t *data, const char *text, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (data[i] != (uint8_t)text[i])
			return 0;
	}
	return 1;
}

static size_t bounded_length(const uint8_t *data, size_t maximum)
{
	size_t length = 0;
	while (length < maximum && data[length] != 0)
		length++;
	return length;
}

static int all_zero(const uint8_t *data, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (data[i] != 0)
			return 0;
	}
	return 1;
}

static int parse_octal(const uint8_t *data, size_t length, size_t *value)
{
	size_t i = 0;
	while (i < length && data[i] == ' ')
		i++;

	if (i < length && (data[i] & 0x80))
		return 0;

	uint64_t parsed = 0;
	int digits = 0;
	while (i < length && data[i] >= '0' && data[i] <= '7') {
		parsed = parsed * 8 + (uint64_t)(data[i] - '0');
		if (parsed > (uint64_t)SIZE_MAX)
			return 0;
		digits = 1;
		i++;
	}

	while (i < length && (data[i] == ' ' || data[i] == 0))
		i++;

	if (i != length || !digits)
		return 0;

	*value = (size_t)parsed;
	return 1;
}

static int header_checksum_ok(const uint8_t *header)
{
	uint32_t sum = 0;
	for (size_t i = 0; i < TAR_BLOCK; i++) {
		if (i >= 148 && i < 156)
			sum += 32;
		else
			sum += header[i];
	}

	size_t stored = 0;
	if (!parse_octal(header + 148, 8, &stored))
		return 0;

	return sum == stored;
}

static ErrorResult build_path(const uint8_t *header, char *scratch,
							  size_t capacity, size_t *length)
{
	size_t name_length = bounded_length(header, 100);
	size_t prefix_length = bounded_length(header + 345, 155);
	size_t total = name_length + (prefix_length ? prefix_length + 1 : 0);

	if (total >= capacity)
		return ERROR_RESULT_BUFFER_TOO_SMALL;

	size_t position = 0;
	for (size_t i = 0; i < prefix_length; i++)
		scratch[position++] = (char)header[345 + i];
	if (prefix_length)
		scratch[position++] = '/';
	for (size_t i = 0; i < name_length; i++)
		scratch[position++] = (char)header[i];
	scratch[position] = '\0';

	*length = total;
	return ERROR_RESULT_NO_ERROR;
}

static int parse_decimal(const uint8_t *data, size_t length, size_t *value)
{
	if (length == 0)
		return 0;

	size_t parsed = 0;
	for (size_t i = 0; i < length; i++) {
		if (data[i] < '0' || data[i] > '9')
			return 0;
		if (parsed > (SIZE_MAX - (size_t)(data[i] - '0')) / 10)
			return 0;
		parsed = parsed * 10 + (size_t)(data[i] - '0');
	}

	*value = parsed;
	return 1;
}

static ErrorResult parse_pax(FunArchiveTarReader *reader, const uint8_t *data,
							 size_t length)
{
	size_t position = 0;

	while (position < length) {
		size_t record_start = position;
		size_t record_length = 0;
		int digits = 0;

		while (position < length && data[position] >= '0' &&
			   data[position] <= '9') {
			if (record_length > (length - (size_t)(data[position] - '0')) / 10)
				return ERROR_RESULT_ARCHIVE_TAR_INVALID;
			record_length = record_length * 10 + (size_t)(data[position] - '0');
			position++;
			digits = 1;
		}

		if (!digits || position >= length || data[position] != ' ')
			return ERROR_RESULT_ARCHIVE_TAR_INVALID;
		position++;

		if (record_length == 0 || record_length > length - record_start)
			return ERROR_RESULT_ARCHIVE_TAR_INVALID;

		size_t record_end = record_start + record_length;
		if (data[record_end - 1] != '\n')
			return ERROR_RESULT_ARCHIVE_TAR_INVALID;

		size_t key_start = position;
		size_t fields_end = record_end - 1;
		size_t equals = key_start;
		while (equals < fields_end && data[equals] != '=')
			equals++;
		if (equals >= fields_end)
			return ERROR_RESULT_ARCHIVE_TAR_INVALID;

		size_t key_length = equals - key_start;
		size_t value_start = equals + 1;
		size_t value_length = fields_end - value_start;

		if (key_length == 4 && bytes_equal(data + key_start, "path", 4)) {
			if (value_length >= FUN_ARCHIVE_PATH_CAPACITY)
				return ERROR_RESULT_BUFFER_TOO_SMALL;
			for (size_t i = 0; i < value_length; i++)
				reader->pax_scratch[i] = (char)data[value_start + i];
			reader->pax_scratch[value_length] = '\0';
			reader->pax_length = value_length;
			reader->pax_valid = 1;
		} else if (key_length == 4 &&
				   bytes_equal(data + key_start, "size", 4)) {
			if (!parse_decimal(data + value_start, value_length,
							   &reader->pax_size))
				return ERROR_RESULT_ARCHIVE_TAR_INVALID;
			reader->pax_has_size = 1;
		}

		position = record_end;
	}

	return ERROR_RESULT_NO_ERROR;
}

static int padded_size(size_t size, size_t *padded)
{
	if (size > SIZE_MAX - (TAR_BLOCK - 1))
		return 0;
	*padded = (size + (TAR_BLOCK - 1)) & ~(size_t)(TAR_BLOCK - 1);
	return 1;
}

static FunArchiveEntryType map_type(uint8_t type)
{
	if (type == '0' || type == 0 || type == '7')
		return FUN_ARCHIVE_ENTRY_FILE;
	if (type == '5')
		return FUN_ARCHIVE_ENTRY_DIRECTORY;
	if (type == '1')
		return FUN_ARCHIVE_ENTRY_HARDLINK;
	if (type == '2')
		return FUN_ARCHIVE_ENTRY_SYMLINK;
	return FUN_ARCHIVE_ENTRY_OTHER;
}

ErrorResult fun_archive_tar_init(FunArchiveTarReader *reader,
								 const uint8_t *data, size_t length)
{
	if (reader == NULL || data == NULL)
		return ERROR_RESULT_NULL_POINTER;

	reader->data = data;
	reader->length = length;
	reader->offset = 0;
	reader->pax_valid = 0;
	reader->pax_has_size = 0;
	reader->pax_length = 0;
	reader->pax_size = 0;

	return ERROR_RESULT_NO_ERROR;
}

boolResult fun_archive_tar_next(FunArchiveTarReader *reader,
								FunArchiveEntry *entry)
{
	boolResult result = { .value = false, .error = ERROR_RESULT_NO_ERROR };

	if (reader == NULL || entry == NULL) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	for (;;) {
		if (reader->offset == reader->length)
			return result;

		if (reader->length - reader->offset < TAR_BLOCK) {
			if (all_zero(reader->data + reader->offset,
						 reader->length - reader->offset))
				return result;
			result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
			return result;
		}

		const uint8_t *header = reader->data + reader->offset;
		if (all_zero(header, TAR_BLOCK))
			return result;

		if (!header_checksum_ok(header)) {
			result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
			return result;
		}

		size_t mode = 0;
		size_t size = 0;
		if (!parse_octal(header + 100, 8, &mode) ||
			!parse_octal(header + 124, 12, &size)) {
			result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
			return result;
		}
		(void)mode;

		if (!bytes_equal(header + 257, "ustar", 5)) {
			result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
			return result;
		}

		uint8_t type = header[156];
		size_t data_offset = reader->offset + TAR_BLOCK;
		size_t padded = 0;

		if (type == 'x' || type == 'g') {
			if (!padded_size(size, &padded)) {
				result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
				return result;
			}
			if (padded > reader->length - data_offset) {
				result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
				return result;
			}
			if (type == 'x') {
				ErrorResult pax =
					parse_pax(reader, reader->data + data_offset, size);
				if (fun_error_is_error(pax)) {
					result.error = pax;
					return result;
				}
			}
			reader->offset = data_offset + padded;
			continue;
		}

		if (type == 'L' || type == 'K') {
			result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
			return result;
		}

		size_t effective_size = reader->pax_has_size ? reader->pax_size : size;
		if (!padded_size(effective_size, &padded)) {
			result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
			return result;
		}
		if (padded > reader->length - data_offset) {
			result.error = ERROR_RESULT_ARCHIVE_TAR_INVALID;
			return result;
		}

		size_t name_length = 0;
		ErrorResult path = build_path(header, reader->name_scratch,
									  FUN_ARCHIVE_PATH_CAPACITY, &name_length);
		if (fun_error_is_error(path)) {
			result.error = path;
			return result;
		}

		entry->name.data = reader->name_scratch;
		entry->name.length = name_length;

		if (reader->pax_valid) {
			entry->alternate_name.data = reader->pax_scratch;
			entry->alternate_name.length = reader->pax_length;
		} else {
			entry->alternate_name.data = NULL;
			entry->alternate_name.length = 0;
		}

		entry->type = map_type(type);
		entry->data = reader->data + data_offset;
		entry->size = effective_size;

		reader->offset = data_offset + padded;
		reader->pax_valid = 0;
		reader->pax_has_size = 0;
		reader->pax_length = 0;
		reader->pax_size = 0;

		result.value = true;
		return result;
	}
}

static boolResult tar_reader_next(void *state, FunArchiveEntry *entry)
{
	return fun_archive_tar_next((FunArchiveTarReader *)state, entry);
}

static const FunArchiveReaderVTable tar_reader_vtable = {
	.next = tar_reader_next,
};

FunArchiveReader fun_archive_tar_reader(FunArchiveTarReader *reader)
{
	return (FunArchiveReader){ .vtable = &tar_reader_vtable, .state = reader };
}