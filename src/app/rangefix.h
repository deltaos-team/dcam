#ifndef RANGEFIX_H
#define RANGEFIX_H
#ifdef __cplusplus
extern "C" {
#endif
/* 0 = patched, 1 = already full range, < 0 = file left untouched (reason code, see rangefix.c) */
int dv_fix_range_flag(const char *path);
#ifdef __cplusplus
}
#endif
#endif
