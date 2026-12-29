/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_SD_NAME_H
#define LXR_SD_NAME_H

#include <string.h>

/* FAT short names. Kit indices are 0..127, preset indices are 1..999.
   Functions use ASCII and fixed buffers, with no filesystem dependency. */
typedef enum { LXR_SD_KIT, LXR_SD_PRESET } LxrSdKind;

static inline char lxr_sd_upper(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

static inline int lxr_sd_digit(char c)
{
    return c >= '0' && c <= '9';
}

static inline int lxr_sd_equal(const char *a, const char *b)
{
    while (*a && lxr_sd_upper(*a) == lxr_sd_upper(*b)) { ++a; ++b; }
    return lxr_sd_upper(*a) == lxr_sd_upper(*b);
}

static inline int lxr_sd_short_char(char c)
{
    return lxr_sd_digit(c) || (lxr_sd_upper(c) >= 'A' && lxr_sd_upper(c) <= 'Z') ||
           (c && strchr("!#$%&'()-@^_`{}~", c));
}

/* Return a visible slot or -1. Accept Pnnn and the old empty kit suffix. */
static inline int lxr_sd_slot(const char *file, LxrSdKind kind)
{
    const char *dot = strrchr(file, '.');
    if (!dot || dot - file > 8 || (kind == LXR_SD_KIT ?
        !lxr_sd_equal(dot, ".SND") && !lxr_sd_equal(dot, ".FKT") : !lxr_sd_equal(dot, ".CMP"))) return -1;
    const int old = lxr_sd_upper(*file) == 'P';
    const char *p = file + old;
    unsigned number = 0, digits = 0;
    while (p < dot && lxr_sd_digit(*p)) {
        number = number * 10 + *p++ - '0';
        ++digits;
    }
    if (digits != 3 && !(digits == 2 && !old && kind == LXR_SD_KIT)) return -1;
    if (old) {
        if (p != dot) return -1;
    } else {
        if (p == dot || *p++ != '-' || (kind == LXR_SD_PRESET && p == dot)) return -1;
        while (p < dot) if (!lxr_sd_short_char(*p++)) return -1;
    }
    if (kind == LXR_SD_KIT) return number < 128 ? (int)number : -1;
    return number && number <= 999 ? (int)number : -1;
}

/* Return 1 on success. A kit name can be exactly eight bytes without a NUL. */
static inline int lxr_sd_filename(char out[13], LxrSdKind kind, unsigned slot, const char *name)
{
    if (kind == LXR_SD_KIT ? slot > 127 : !slot || slot > 999) return 0;
    const unsigned digits = kind == LXR_SD_KIT && slot < 100 ? 2 : 3;
    const unsigned width = 7 - digits;
    char letters[16];
    unsigned count = 0;
    int lower = 0;
    for (unsigned i = 0; i < (kind == LXR_SD_KIT ? 8u : 16u) && name[i]; ++i) {
        const char c = name[i], upper = lxr_sd_upper(c);
        if (!lxr_sd_digit(c) && (upper < 'A' || upper > 'Z')) continue;
        lower |= c != upper;
        letters[count++] = c;
    }
    if (!count) { memcpy(letters, "INIT", 4); count = 4; }
    const char last = letters[count - 1];
    if (count > width && (lxr_sd_digit(last) || (lower && last >= 'A' && last <= 'Z')))
        letters[width - 1] = last;
    if (count > width) count = width;
    for (unsigned i = digits; i; --i) { out[i-1] = '0' + slot % 10; slot /= 10; }
    out[digits] = '-';
    for (unsigned i = 0; i < count; ++i) out[digits+1+i] = lxr_sd_upper(letters[i]);
    strcpy(out + digits + 1 + count, kind == LXR_SD_KIT ? ".FKT" : ".CMP");
    return 1;
}

/* Keep a user-selected short name only when saving the same name to the
   same slot. A legacy Pnnn entry gets a short name at the next save. */
static inline int lxr_sd_keep_filename(LxrSdKind kind, unsigned slot, const char *leaf,
                                       const char *stored, const char *incoming)
{
    if (!leaf || !stored || !incoming || lxr_sd_slot(leaf, kind) != (int)slot ||
        lxr_sd_upper(*leaf) == 'P' ||
        (kind == LXR_SD_KIT && !lxr_sd_equal(strrchr(leaf, '.'), ".FKT"))) return 0;
    const unsigned limit = kind == LXR_SD_KIT ? 8 : 16;
    unsigned a = 0, b = 0;
    while (a < limit && stored[a]) ++a;
    while (b < limit && incoming[b]) ++b;
    while (a && stored[a-1] == ' ') --a;
    while (b && incoming[b-1] == ' ') --b;
    return a == b && !memcmp(stored, incoming, a);
}
#endif
