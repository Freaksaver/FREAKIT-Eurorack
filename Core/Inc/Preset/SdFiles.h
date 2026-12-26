/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_SD_FILES_H
#define LXR_SD_FILES_H

#include "Preset/SdName.h"
#include "ff.h"

#define LXR_SLOT_COLLISION ((FRESULT)0x71)

typedef struct {
    char live[13], backup[13];
    int pending;
} LxrSdFiles;

static inline void lxr_sd_extension(char *path, const char *extension)
{
    strcpy(strrchr(path, '.'), extension);
}

/* Treat a rollback copy as a fallback, never as a second live file. */
static inline int lxr_sd_record(const char *file, LxrSdKind kind, int *role)
{
    const char *dot = strrchr(file, '.');
    if (!dot || dot - file > 8) return -1;
    *role = 0;
    if (lxr_sd_equal(dot, kind == LXR_SD_KIT ? ".KBK" : ".BAK")) *role = 1;
    else if (lxr_sd_equal(dot, kind == LXR_SD_KIT ? ".KNE" : ".NEW")) *role = 2;
    if (!*role) return lxr_sd_slot(file, kind);
    char original[13];
    memcpy(original, file, (size_t)(dot - file));
    strcpy(original + (dot - file), kind == LXR_SD_KIT ? ".SND" : ".CMP");
    return lxr_sd_slot(original, kind);
}

/* Scan the complete directory, including old Pnnn names and both namespaces.
   The caller may pass a previous result to detect duplicates across folders. */
static inline FRESULT lxr_sd_scan(const char *directory, LxrSdKind kind, unsigned slot, LxrSdFiles *files)
{
    DIR dir;
    FRESULT result = f_opendir(&dir, directory);
    if (result == FR_NO_PATH || result == FR_NO_FILE) return FR_OK;
    if (result != FR_OK) return result;
    FILINFO entry;
    while ((result = f_readdir(&dir, &entry)) == FR_OK && entry.fname[0]) {
        int role = 0;
        if (lxr_sd_record(entry.fname, kind, &role) != (int)slot) continue;
        if (entry.fattrib & AM_DIR) { result = FR_INVALID_OBJECT; break; }
        if (role == 2) { files->pending = 1; continue; }
        char *destination = role ? files->backup : files->live;
        if (*destination) { result = LXR_SLOT_COLLISION; break; }
        strcpy(destination, entry.fname);
    }
    FRESULT closed = f_closedir(&dir);
    return result == FR_OK ? closed : result;
}
#endif
