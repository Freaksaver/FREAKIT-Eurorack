/* SPDX-License-Identifier: GPL-3.0-only */
#include "Soundengine/DSPAudio/AvSample.h"
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

AvSampleResult av_sample_load_revision(const uint8_t *, const char *, AvSampleRead, void *, uint64_t);

static size_t readWav(void *context, uint32_t offset, void *data, size_t count)
{
    FILE *file = context;
    return fseeko(file, offset, SEEK_SET) == 0 ? fread(data, 1, count, file) : 0;
}

AvSampleResult av_sample_host_load(const uint8_t *kit, const char *name)
{
    if (!av_sample_valid_name(name)) return ASP_FORMAT;
    const char *home = getenv("CFFIXED_USER_HOME");
    if (!home || !*home) home = getenv("HOME");
    if (!home || !*home) return ASP_MISSING;
    char path[PATH_MAX];
    const int root = snprintf(path, sizeof path, "%s/Library/Application Support/Freaksaver/LXR Eurorack/VirtualSD/SAMPLES", home);
    if (root < 0 || (size_t)root + ASP_ROOT_LENGTH + 1 >= sizeof path) return ASP_MISSING;
    DIR *dir = opendir(path);
    FILE *file = NULL;
    struct dirent *entry;
    while (dir && (entry = readdir(dir))) {
        if (strcasecmp(entry->d_name,name)) continue;
        snprintf(path+root, sizeof path-root, "/%s", entry->d_name);
        file = fopen(path,"rb");
        break;
    }
    if (dir) closedir(dir);
    // Only the private library may resolve aliases. Never read a path from a kit or card.
    if (!file) {
        char alias[ASP_ROOT_LENGTH] = {0};
        for (unsigned i = 0; name[i]; ++i) alias[i] = (char)toupper((unsigned char)name[i]);
        int n = snprintf(path, sizeof path, "%s/Library/Application Support/Freaksaver/LXR Eurorack/VirtualSD/.sample-links/%s", home, alias);
        if (n < 0 || (size_t)n >= sizeof path) return ASP_MISSING;
        int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) return ASP_MISSING;
        ssize_t length = read(fd, path, sizeof path);
        close(fd);
        if (length <= 5 || (size_t)length >= sizeof path || path[0] != '/' || memchr(path,0,length)) return ASP_MISSING;
        path[length] = 0;
        if (strcasecmp(path+length-4,".wav")) return ASP_MISSING;
        fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) return ASP_MISSING;
        file = fdopen(fd, "rb");
        if (!file) close(fd);
    }
    if (!file) return ASP_MISSING;
    struct stat info;
    if (fstat(fileno(file), &info) || !S_ISREG(info.st_mode)) { fclose(file); return ASP_IO; }
    // Both atomic replacements and in-place edits can retain the original length.
    uint64_t revision = info.st_ino;
    revision = revision * 1000000007u + info.st_mtimespec.tv_sec;
    revision = revision * 1000000007u + info.st_mtimespec.tv_nsec;
    revision = revision * 1000000007u + info.st_ctimespec.tv_sec;
    revision = revision * 1000000007u + info.st_ctimespec.tv_nsec;
    revision = revision * 1000000007u + info.st_size;
    AvSampleResult result = av_sample_load_revision(kit, name, readWav, file, revision ? revision : 1);
    fclose(file);
    return result;
}

void av_sample_host_sync(const uint8_t *kit) { av_sample_sync(kit,av_sample_host_load); }

// Control thread only. The render callback never inspects the filesystem.
void av_sample_host_refresh(const uint8_t *kit)
{
    char name[ASP_ROOT_LENGTH];
    for (unsigned voice = 0; voice < 6; ++voice)
        if (av_sample_kit_name(kit, voice, name)) av_sample_host_load(kit, name);
}
