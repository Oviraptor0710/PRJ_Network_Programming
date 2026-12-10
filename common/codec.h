// include guard
#ifndef COMMON_CODEC_H
#define COMMON_CODEC_H

#include <sys/types.h>
#include "status.h"

status_t codec_split(char *line, char *fields[], size_t max_fields, size_t *field_count);

status_t codec_escape(const char *field, char *out, size_t out_size);

status_t codec_join(const char *const fields[], size_t field_count, char *out, size_t out_size, size_t *out_len);

#endif // COMMON_CODEC_H