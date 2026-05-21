/**
 * @file util.h
 * @brief PCD T31 - Helpers partajati
 */
#ifndef UTIL_H
#define UTIL_H

#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define ERR_FAILURE (-1)
#define ERR_SUCCESS 0
#define STRTOL_BASE_10 10
#define NUL_TERM_OFFSET 1U
#define SINGLE_ELEMENT 1U
#define INDEX_FIRST 0
#define INDEX_SECOND 1
#define INDEX_THIRD 2
#define INDEX_FOURTH 3
#define PATH_SAFE 1
#define SERVER_RUNNING 1
#define SHUTDOWN_FLAG 1
#define PREFER_OUTPUT_DIR 1
#define TRIM_CHAR_OFFSET 1U

static inline void safe_bzero(void *ptr, size_t size)
{
    unsigned char *bytes = (unsigned char *)ptr;
    size_t idx;

    if (ptr == NULL || size == 0U) {
        return;
    }
    for (idx = 0U; idx < size; idx++) {
        bytes[idx] = 0U;
    }
}

static inline int safe_atoi(const char *str)
{
    char *endptr = NULL;

    if (str == NULL || *str == '\0') {
        return 0;
    }
    errno = 0;
    {
        long val_long = strtol(str, &endptr, STRTOL_BASE_10);
        if (errno != 0 || endptr == str) {
            return 0;
        }
        return (int)val_long;
    }
}

static inline double safe_atof(const char *str)
{
    char *endptr = NULL;

    if (str == NULL || *str == '\0') {
        return 0.0;
    }
    errno = 0;
    {
        double val = strtod(str, &endptr);
        if (errno != 0 || endptr == str) {
            return 0.0;
        }
        return val;
    }
}

static inline void safe_strncpy(char *dst, const char *src, size_t dst_size)
{
    size_t copy_len;

    if (dst == NULL || dst_size == 0U) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    copy_len = dst_size - NUL_TERM_OFFSET;
    if (copy_len > 0U) {
        size_t idx;
        for (idx = 0U; idx < copy_len && src[idx] != '\0'; idx++) {
            dst[idx] = src[idx];
        }
        for (; idx < copy_len; idx++) {
            dst[idx] = '\0';
        }
    }
    dst[dst_size - NUL_TERM_OFFSET] = '\0';
}

#endif /* UTIL_H */
