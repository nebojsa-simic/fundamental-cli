#ifndef FUN_VENDOR_H
#define FUN_VENDOR_H

/**
 * Download the latest fundamental release and extract it into
 * vendor/fundamental (arch/, include/, src/).
 *
 * @return 0 on success, non-zero on failure
 */
int fun_vendor_fundamental(void);

#endif // FUN_VENDOR_H