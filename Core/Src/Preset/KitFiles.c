/* SPDX-License-Identifier: GPL-3.0-only */
#include "Preset/KitFiles.h"
#include "Performance/SceneStorage.h"

FRESULT lxr_kit_find(unsigned slot, char path[13])
{
    LxrSdFiles files = {0};
    FRESULT result = lxr_sd_scan("", LXR_SD_KIT, slot, &files);
    if (result != FR_OK) return result;
    if (!files.live[0] && !files.backup[0]) return FR_NO_FILE;
    strcpy(path, files.live[0] ? files.live : files.backup);
    return FR_OK;
}

/* Keep original SD data outside the slot search. Never replace an earlier archive. */
static FRESULT archiveKit(const char *file)
{
    char path[13];
    strcpy(path, file);
    lxr_sd_extension(path, ".ORG");
    for (unsigned i = 0; i < 100; ++i) {
        if (i) {
            char *ext = strrchr(path, '.');
            ext[1] = 'O';
            ext[2] = '0' + i / 10;
            ext[3] = '0' + i % 10;
        }
        FRESULT r = f_stat(path, NULL);
        if (r == FR_NO_FILE) return f_rename(file, path);
        if (r != FR_OK) return r;
    }
    return FR_DENIED;
}

FRESULT lxr_kit_store(unsigned slot, const uint8_t *kit, const char name[8], int confirmed)
{
    char filename[13], pending[13], backup[13];
    if (!lxr_sd_filename(filename, LXR_SD_KIT, slot, name)) return FR_INVALID_PARAMETER;
    LxrSdFiles files = {0};
    FRESULT result = lxr_sd_scan("", LXR_SD_KIT, slot, &files);
    if (result != FR_OK) return result;
    if (files.pending) return FR_INVALID_OBJECT;
    const int occupied = files.live[0] || files.backup[0];
    if (occupied && !confirmed) return FR_EXIST;
    int protect = 0;
    if (occupied) {
        char stored[8], leaf[13];
        int native;
        const char *original = files.live[0] ? files.live : files.backup;
        result = lxr_kit_stored_name(original, stored, &native);
        if (result != FR_OK) return result;
        protect = !files.live[0] || !native;
        strcpy(leaf, original);
        lxr_sd_extension(leaf, ".SND");
        if (lxr_sd_keep_filename(LXR_SD_KIT, slot, leaf, stored, name)) strcpy(filename, leaf);
    }
    strcpy(pending, filename);
    lxr_sd_extension(pending, ".KNE");
    result = lxr_kit_stage(pending, kit, name);
    if (result != FR_OK) return result;

    if (files.live[0]) {
        if (files.backup[0]) {
            result = archiveKit(files.backup);
            if (result != FR_OK) return result;
        }
        strcpy(backup, files.live);
        lxr_sd_extension(backup, ".KBK");
        result = f_rename(files.live, backup);
        if (result != FR_OK) return result;
    } else strcpy(backup, files.backup);

    result = f_rename(pending, filename);
    if (result != FR_OK) {
        if (!files.live[0] || f_rename(backup, files.live) == FR_OK) f_unlink(pending);
        return result;
    }
    if (occupied) return protect ? archiveKit(backup) : f_unlink(backup);
    return FR_OK;
}
