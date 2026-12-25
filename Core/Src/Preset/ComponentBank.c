/* SPDX-License-Identifier: GPL-3.0-only */
#include "Preset/ComponentBank.h"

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

static int type_path(const char *id, char path[PATH_CAPACITY])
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

static void item_path(const char *bank, unsigned item, const char *extension, char path[PATH_CAPACITY])
{
    snprintf(path, PATH_CAPACITY, "%.*s/P%03u.%.3s", BANK_PATH_LENGTH, bank, item + 1, extension);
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
    FRESULT result = f_open(&file, path, FA_CREATE_ALWAYS | FA_WRITE);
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

static FRESULT load_item(const char *id, const char *bank, unsigned item, LxrComponentPreset *preset)
{
    char path[PATH_CAPACITY];
    item_path(bank, item, "CMP", path);
    FRESULT result = read_record(path, id, preset);
    if (!missing(result) && result != FR_INVALID_OBJECT) return result;

    item_path(bank, item, "BAK", path);
    FRESULT backup = read_record(path, id, preset);
    if (!missing(backup)) return backup;
    return missing(result) ? FR_NO_FILE : result;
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

/* The directory uses an 8.3 hash alias. The marker reserves it for the full ID. */
static FRESULT make_type(const char *type, const char *id)
{
    FRESULT result = check_type(type, id);
    if (!missing(result)) return result;
    result = f_mkdir(COMPONENT_ROOT);
    if (result != FR_OK && result != FR_EXIST) return result;
    result = f_mkdir(type);
    if (result != FR_OK && result != FR_EXIST) return result;

    char path[PATH_CAPACITY], staged[PATH_CAPACITY];
    snprintf(path, sizeof(path), "%.*s/TYPE.ID", TYPE_PATH_LENGTH, type);
    snprintf(staged, sizeof(staged), "%.*s/TYPE.NEW", TYPE_PATH_LENGTH, type);
    result = write_bytes(staged, id, (UINT)strlen(id) + 1);
    if (result != FR_OK) return result;
    return f_rename(staged, path);
}

static unsigned record_number(const FILINFO *entry)
{
    const char *name = entry->fname;
    if ((entry->fattrib & AM_DIR) || name[0] != 'P') return 0;

    unsigned number = 0;
    for (unsigned i = 1; i < 4; ++i) {
        if (name[i] < '0' || name[i] > '9') return 0;
        number = number * 10 + (unsigned)(name[i] - '0');
    }
    if (name[4] != '.' || (strcmp(name + 5, "CMP") && strcmp(name + 5, "BAK"))) return 0;
    return number;
}

FRESULT lxr_component_bank_span(const char *id, unsigned bank, unsigned *first, unsigned *end)
{
    char type[PATH_CAPACITY], directory[PATH_CAPACITY];
    if (!first || !end || bank >= LXR_COMPONENT_BANKS || !type_path(id, type)) return FR_INVALID_PARAMETER;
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
        unsigned number = record_number(&entry);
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

FRESULT lxr_component_bank_load(const char *id, unsigned bank, unsigned item, LxrComponentPreset *preset)
{
    char type[PATH_CAPACITY], path[PATH_CAPACITY];
    if (!preset || bank >= LXR_COMPONENT_BANKS || item >= LXR_COMPONENT_BANK_LIMIT || !type_path(id, type)) {
        return FR_INVALID_PARAMETER;
    }
    bank_path(type, bank, path);
    return load_item(id, path, item, preset);
}

FRESULT lxr_component_bank_name(const char *id, unsigned bank, unsigned item, char name[17])
{
    char type[PATH_CAPACITY], directory[PATH_CAPACITY], path[PATH_CAPACITY];
    if (!name || bank >= LXR_COMPONENT_BANKS || item >= LXR_COMPONENT_BANK_LIMIT || !type_path(id, type)) {
        return FR_INVALID_PARAMETER;
    }
    bank_path(type, bank, directory);
    static const char *const extensions[] = {"CMP", "BAK"};
    int corrupt = 0;
    uint8_t header[LXR_COMPONENT_HEADER_SIZE];
    for (unsigned i = 0; i < sizeof(extensions) / sizeof(*extensions); ++i) {
        item_path(directory, item, extensions[i], path);
        UINT length = 0;
        FRESULT result = read_prefix(path, header, sizeof(header), LXR_COMPONENT_WIRE_SIZE, &length);
        if (result == FR_OK) {
            if ((length == LXR_COMPONENT_V1_SIZE) == (header[4] == 1) &&
                lxr_component_read_name(name, id, header)) return FR_OK;
            corrupt = 1;
        } else if (result == FR_INVALID_OBJECT) {
            corrupt = 1;
        } else if (!missing(result)) return result;
    }
    return corrupt ? FR_INVALID_OBJECT : FR_NO_FILE;
}

static FRESULT record_status(const char *path)
{
    FILINFO entry;
    FRESULT result = f_stat(path, &entry);
    if (result == FR_OK && (entry.fattrib & AM_DIR)) return FR_INVALID_OBJECT;
    return result;
}

static FRESULT install_record(const char *path, const char *staged, const char *backup, const char *id, int overwrite)
{
    FRESULT primary = record_status(path);
    FRESULT previous = record_status(backup);
    if (primary != FR_OK && !missing(primary)) return primary;
    if (previous != FR_OK && !missing(previous)) return previous;
    if (!overwrite && (primary == FR_OK || previous == FR_OK)) return FR_EXIST;
    FRESULT result;

    if (primary == FR_OK && previous == FR_OK) {
        /* An interrupted save can leave the backup as the only usable copy. */
        result = read_record(path, id, NULL);
        if (result == FR_INVALID_OBJECT) {
            result = f_unlink(path);
            primary = FR_NO_FILE;
        } else if (result == FR_OK) {
            result = f_unlink(backup);
            previous = FR_NO_FILE;
        }
        if (result != FR_OK) return result;
    }
    if (primary == FR_OK) {
        result = f_rename(path, backup);
        if (result != FR_OK) return result;
        previous = FR_OK;
    }
    result = f_rename(staged, path);
    if (previous == FR_OK) {
        if (result == FR_OK) f_unlink(backup);
        else f_rename(backup, path);
    }
    return result;
}

FRESULT lxr_component_bank_save(unsigned bank, unsigned item, const LxrComponentPreset *preset, int overwrite)
{
    char type[PATH_CAPACITY], path[PATH_CAPACITY];
    if (!preset || bank >= LXR_COMPONENT_BANKS || item >= LXR_COMPONENT_BANK_LIMIT || !type_path(preset->id, type)) {
        return FR_INVALID_PARAMETER;
    }
    uint8_t bytes[LXR_COMPONENT_WIRE_SIZE];
    if (!lxr_component_encode(bytes, preset)) return FR_INVALID_OBJECT;

    bank_path(type, bank, path);
    FRESULT result = make_type(type, preset->id);
    if (result != FR_OK) return result;
    result = f_mkdir(path);
    if (result != FR_OK && result != FR_EXIST) return result;

    char record[PATH_CAPACITY], staged[PATH_CAPACITY], backup[PATH_CAPACITY];
    item_path(path, item, "CMP", record);
    item_path(path, item, "NEW", staged);
    item_path(path, item, "BAK", backup);
    result = write_bytes(staged, bytes, sizeof(bytes));
    if (result != FR_OK) return result;
    return install_record(record, staged, backup, preset->id, overwrite);
}
