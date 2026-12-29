#ifndef PACKAGE_SPEC_INTERNAL_H
#define PACKAGE_SPEC_INTERNAL_H

#include <stddef.h>

/*
 * Package-internal exposure of the dependency specification parser's
 * reference-format validator (git check-ref-format style). Returns 1 when the
 * length-delimited reference bytes are valid, 0 otherwise.
 */
int fun_dep_spec_reference_format_valid(const char *ref, size_t length);

#endif
