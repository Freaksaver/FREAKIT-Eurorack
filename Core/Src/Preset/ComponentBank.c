/* SPDX-License-Identifier: GPL-3.0-only */
#include "Preset/ComponentBank.h"
#include "Preset/SdFiles.h"

#include <stdio.h>
#include <string.h>

#define COMPONENT_ROOT "/FKPRESET"
enum {
    PATH_CAPACITY = 40, ID_CAPACITY = sizeof(((LxrComponentPreset *)0)->id),
    TYPE_PATH_LENGTH = sizeof(COMPONENT_ROOT) - 1 + 1 + 8,
    BANK_PATH_LENGTH = TYPE_PATH_LENGTH + 2
};

static int missing(FRESULT result)
{
    return result == FR_NO_FILE || result == FR_NO_PATH;
}

static int legacy_path(const char *id, char path[PATH_CAPACITY])
{
    if (!id || !id[0]) return 0;
    uint32_t hash = UINT32_C(2166136261);
    for (unsigned i = 0; i < ID_CAPACITY; ++i) {
        unsigned char c = (unsigned char)id[i];
        if (!c) {
            snprintf(path, PATH_CAPACITY, COMPONENT_ROOT "/%08lX", (unsigned long)hash);
            return 1;
        }
        if (c < 32 || c > 126) return 0;
        hash = (hash ^ c) * UINT32_C(16777619);
    }
    return 0;
}

static void bank_path(const char *type, unsigned bank, char path[PATH_CAPACITY])
{
    snprintf(path, PATH_CAPACITY, "%.*s/%c", TYPE_PATH_LENGTH, type, 'A' + (int)bank);
}

static void item_path(const char *bank, const char *file, char path[PATH_CAPACITY])
{
    snprintf(path, PATH_CAPACITY, "%.*s/%.12s", BANK_PATH_LENGTH, bank, file);
}

static FRESULT read_prefix(const char *path, void *bytes, UINT size, UINT file_size, UINT *record_size)
{
    FIL file;
    FRESULT result = f_open(&file, path, FA_READ);
    if (result != FR_OK) return result;
    UINT count = 0;
    const FSIZE_t length = f_size(&file);
    if (length == file_size || (record_size && length == LXR_COMPONENT_V1_SIZE)) {
        if (record_size) *record_size = (UINT)length;
        if (size > length) size = (UINT)length;
        result = f_read(&file, bytes, size, &count);
    }
    FRESULT closed = f_close(&file);
    if (result != FR_OK) return result;
    if (closed != FR_OK) return closed;
    return count == size ? FR_OK : FR_INVALID_OBJECT;
}

static FRESULT write_bytes(const char *path, const void *bytes, UINT size)
{
    FIL file;
    FRESULT result = f_open(&file, path, FA_CREATE_NEW | FA_WRITE);
    if (result != FR_OK) return result;
    UINT count = 0;
    result = f_write(&file, bytes, size, &count);
    FRESULT closed = f_close(&file);
    if (result != FR_OK) return result;
    if (closed != FR_OK) return closed;
    return count == size ? FR_OK : FR_DENIED;
}

static FRESULT read_record(const char *path, const char *id, LxrComponentPreset *preset)
{
    uint8_t bytes[LXR_COMPONENT_WIRE_SIZE];
    UINT length = 0;
    FRESULT result = read_prefix(path, bytes, sizeof(bytes), sizeof(bytes), &length);
    if (result != FR_OK) return result;

    LxrComponentPreset decoded;
    if (!lxr_component_decode(&decoded, bytes, length) || strcmp(decoded.id, id)) {
        return FR_INVALID_OBJECT;
    }
    if (preset) *preset = decoded;
    return FR_OK;
}

static FRESULT check_type(const char *type, const char *id)
{
    char path[PATH_CAPACITY], stored[ID_CAPACITY];
    snprintf(path, sizeof(path), "%.*s/TYPE.ID", TYPE_PATH_LENGTH, type);
    UINT size = (UINT)strlen(id) + 1;
    FRESULT result = read_prefix(path, stored, size, size, NULL);
    if (result != FR_OK) return result;
    return memcmp(stored, id, size) ? FR_INVALID_OBJECT : FR_OK;
}

/* Install the identity only in a newly created type directory. */
static FRESULT make_type(const char *type, const char *id)
{
    FRESULT result = check_type(type, id);
    if (!missing(result)) return result;
    result = f_mkdir(COMPONENT_ROOT);
    if (result != FR_OK && result != FR_EXIST) return result;
    result = f_mkdir(type);
    if (result != FR_OK) return result == FR_EXIST ? FR_INVALID_OBJECT : result;

    char path[PATH_CAPACITY], staged[PATH_CAPACITY];
    snprintf(path, sizeof(path), "%.*s/TYPE.ID", TYPE_PATH_LENGTH, type);
    snprintf(staged, sizeof(staged), "%.*s/TYPE.NEW", TYPE_PATH_LENGTH, type);
    result = write_bytes(staged, id, (UINT)strlen(id) + 1);
    if (result != FR_OK) return result;
    return f_rename(staged, path);
}

static FRESULT span(const char *type, const char *id, unsigned bank, unsigned *first, unsigned *end)
{
    char directory[PATH_CAPACITY];
    bank_path(type, bank, directory);
    *first = *end = 0;
    FRESULT result = check_type(type, id);
    if (!missing(result) && result != FR_OK) return result;
    if (missing(result)) return FR_OK;

    DIR dir;
    result = f_opendir(&dir, directory);
    if (result != FR_OK) return missing(result) ? FR_OK : result;

    unsigned lowest = LXR_COMPONENT_BANK_LIMIT + 1, highest = 0;
    FILINFO entry;
    while ((result = f_readdir(&dir, &entry)) == FR_OK && entry.fname[0]) {
        int role;
        int slot = lxr_sd_record(entry.fname, LXR_SD_PRESET, &role);
        if (slot < 0 || role == 2 || (entry.fattrib & AM_DIR)) continue;
        unsigned number = (unsigned)slot;
        if (number && number < lowest) lowest = number;
        if (number > highest) highest = number;
    }
    FRESULT closed = f_closedir(&dir);
    if (result != FR_OK) return result;
    if (closed != FR_OK) return closed;
    *first = highest ? lowest - 1 : 0;
    *end = highest;
    return FR_OK;
}

static int type_paths(const char *id, char named[PATH_CAPACITY], char legacy[PATH_CAPACITY])
{
    const char *name = lxr_component_folder(id);
    if (!name || !legacy_path(id, legacy)) return 0;
    snprintf(named, PATH_CAPACITY, COMPONENT_ROOT "/%s", name);
    return 1;
}

FRESULT lxr_component_bank_span(const char *id, unsigned bank, unsigned *first, unsigned *end)
{
    char named[PATH_CAPACITY], legacy[PATH_CAPACITY];
    unsigned other_first, other_end;
    if (!first || !end || bank >= LXR_COMPONENT_BANKS || !type_paths(id, named, legacy))
        return FR_INVALID_PARAMETER;
    FRESULT result = span(named, id, bank, first, end);
    if (result != FR_OK) return result;
    result = span(legacy, id, bank, &other_first, &other_end);
    if (result == FR_OK && other_end) {
        if (!*end || other_first < *first) *first = other_first;
        if (other_end > *end) *end = other_end;
    }
    return result;
}

/* Keep existing entries in their original type directory, including hashes. */
static FRESULT resolve(const char *id, unsigned bank, unsigned item, char directory[PATH_CAPACITY],
                       LxrSdFiles *files, int writing)
{
    char named[PATH_CAPACITY], legacy[PATH_CAPACITY];
    if (bank >= LXR_COMPONENT_BANKS || item >= LXR_COMPONENT_BANK_LIMIT || !type_paths(id, named, legacy))
        return FR_INVALID_PARAMETER;
    bank_path(named, bank, directory);
    for (unsigned side = 0; side < 2; ++side) {
        const char *type = side ? legacy : named;
        FILINFO info;
        FRESULT result = f_stat(type, &info);
        if (missing(result)) continue;
        if (result != FR_OK) return result;
        if (!(info.fattrib & AM_DIR)) return FR_INVALID_OBJECT;
        result = check_type(type, id);
        if (result != FR_OK) return missing(result) ? FR_INVALID_OBJECT : result;
        char path[PATH_CAPACITY];
        bank_path(type, bank, path);
        LxrSdFiles found = {0};
        result = lxr_sd_scan(path, LXR_SD_PRESET, item + 1, &found);
        if (result != FR_OK) return result;
        if (writing && found.pending) return FR_INVALID_OBJECT;
        if (!found.live[0] && !found.backup[0]) continue;
        if (files->live[0] || files->backup[0]) return LXR_SLOT_COLLISION;
        *files = found;
        strcpy(directory, path);
    }
    return FR_OK;
}

static FRESULT read_item(const char *id, unsigned bank, unsigned item, LxrComponentPreset *preset, char *name)
{
    char directory[PATH_CAPACITY], path[PATH_CAPACITY];
    LxrSdFiles files = {0};
    FRESULT result = resolve(id, bank, item, directory, &files, 0);
    if (result != FR_OK) return result;
    result = FR_NO_FILE;
    for (unsigned i = 0; i < 2; ++i) {
        const char *file = i ? files.backup : files.live;
        if (!*file) continue;
        item_path(directory, file, path);
        if (preset) {
            result = read_record(path, id, preset);
        } else {
            uint8_t header[LXR_COMPONENT_HEADER_SIZE];
            UINT length = 0;
            result = read_prefix(path, header, sizeof header, LXR_COMPONENT_WIRE_SIZE, &length);
            if (result == FR_OK && ((length == LXR_COMPONENT_V1_SIZE) != (header[4] == 1) ||
                                    !lxr_component_read_name(name, id, header))) result = FR_INVALID_OBJECT;
        }
        if (result == FR_OK) return FR_OK;
        if (result != FR_INVALID_OBJECT && !missing(result)) return result;
    }
    return result;
}

FRESULT lxr_component_bank_load(const char *id, unsigned bank, unsigned item, LxrComponentPreset *preset)
{
    return preset ? read_item(id, bank, item, preset, NULL) : FR_INVALID_PARAMETER;
}

FRESULT lxr_component_bank_name(const char *id, unsigned bank, unsigned item, char name[17])
{
    return name ? read_item(id, bank, item, NULL, name) : FR_INVALID_PARAMETER;
}

FRESULT lxr_component_bank_save(unsigned bank, unsigned item, const LxrComponentPreset *preset, int overwrite)
{
    if (!preset) return FR_INVALID_PARAMETER;
    char directory[PATH_CAPACITY], record[PATH_CAPACITY], staged[PATH_CAPACITY];
    char previous[PATH_CAPACITY], backup[PATH_CAPACITY], filename[13];
    LxrSdFiles files = {0};
    FRESULT result = resolve(preset->id, bank, item, directory, &files, 1);
    if (result != FR_OK) return result;
    if (!overwrite && (files.live[0] || files.backup[0])) return FR_EXIST;
    uint8_t bytes[LXR_COMPONENT_WIRE_SIZE];
    if (!lxr_component_encode(bytes, preset)) return FR_INVALID_OBJECT;

    if (!files.live[0] && !files.backup[0]) {
        char type[PATH_CAPACITY];
        strcpy(type, directory);
        *strrchr(type, '/') = 0;
        result = make_type(type, preset->id);
        if (result != FR_OK) return result;
        result = f_mkdir(directory);
        if (result != FR_OK && result != FR_EXIST) return result;
    }
    item_path(directory, files.live, previous);
    item_path(directory, files.backup, backup);
    /* Validate the original before risking its only rollback copy. */
    LxrComponentPreset stored;
    int valid = 0;
    if (files.live[0]) {
        result = read_record(previous, preset->id, &stored);
        valid = result == FR_OK;
        if (result != FR_OK && (result != FR_INVALID_OBJECT || !files.backup[0])) return result;
    }
    if (files.backup[0]) {
        result = read_record(backup, preset->id, valid ? NULL : &stored);
        if (result != FR_OK) return result;
    }
    lxr_sd_filename(filename, LXR_SD_PRESET, item + 1, preset->name);
    if (valid || files.backup[0]) {
        char leaf[13];
        strcpy(leaf, valid ? files.live : files.backup);
        lxr_sd_extension(leaf, ".CMP");
        if (lxr_sd_keep_filename(LXR_SD_PRESET, item + 1, leaf, stored.name, preset->name))
            strcpy(filename, leaf);
    }
    item_path(directory, filename, record);
    strcpy(staged, record);
    lxr_sd_extension(staged, ".NEW");
    result = write_bytes(staged, bytes, sizeof bytes);
    if (result != FR_OK) return result;
    result = read_record(staged, preset->id, NULL);
    if (result != FR_OK) return result;

    if (files.live[0]) {
        if (files.backup[0]) {
            if (!valid) {
                result = f_unlink(previous);
                if (result != FR_OK) return result;
                files.live[0] = 0;
            } else {
                result = f_unlink(backup);
                if (result != FR_OK) return result;
            }
        }
        if (files.live[0]) {
            strcpy(backup, previous);
            lxr_sd_extension(backup, ".BAK");
            result = f_rename(previous, backup);
            if (result != FR_OK) return result;
        }
    }
    result = f_rename(staged, record);
    if (result != FR_OK) {
        if (!files.live[0] || f_rename(backup, previous) == FR_OK) f_unlink(staged);
        return result;
    }
    if (files.live[0] || files.backup[0]) return f_unlink(backup);
    return FR_OK;
}
