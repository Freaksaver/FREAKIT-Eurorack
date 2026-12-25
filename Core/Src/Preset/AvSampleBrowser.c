/* SPDX-License-Identifier: GPL-3.0-only */
#include "Preset/AvSampleBrowser.h"
#include "Preset/PresetManager.h"
#include "Soundengine/DSPAudio/AvSampleStream.h"
#include "Parameters.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/globals.h"
#include "Soundengine/Soundengine.h"
#include "ff.h"
#include <stdio.h>
#include <string.h>

#define SAMPLE_FOLDER "/SAMPLES"
enum { FILE_LIMIT = 128, SETTLE_MS = 180, SCAN_BATCH = 8 };
enum BrowserStatus { SCAN, BROWSE, PENDING, LOADING, LOADED, PREVIEW, NEED_HIT, FAILED };
volatile uint8_t av_sample_sd_reading;

static struct {
    char names[FILE_LIMIT][ASP_ROOT_LENGTH];
    unsigned count, voice, item;
    unsigned trim;
    uint32_t changed;
    uint8_t active, directoryOpen;
    enum BrowserStatus status;
    const char *error;
    DIR directory;
} browser;

static struct { char name[ASP_ROOT_LENGTH]; unsigned trim; AvSampleResult result; } checked[6];

#ifdef FREAKIT_SAFE4
volatile uint8_t av_page_active;
#ifdef FREAKIT_SAFE5
uint32_t av_panel_gap_ms, av_service_ms;
#endif
void av_page_begin(void)
{
    /* TIM2 owns rendering during project saves. Never add another owner. */
    if (htim2.Instance->CR1 & TIM_CR1_CEN) return;
    av_page_active = 1;
    if (bCurrentSampleValid != SAMPLE_VALID)
        SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
}
#endif

void av_sample_sd_service_audio(void)
{
#ifdef FREAKIT_SAFE4
    if (av_page_active) return;
#endif
    if (bCurrentSampleValid != SAMPLE_VALID) soundengine_process();
}

static AvSampleResult openWav(void *context,const char *name)
{
    char path[sizeof SAMPLE_FOLDER+ASP_ROOT_LENGTH];
    snprintf(path,sizeof path,SAMPLE_FOLDER "/%s",name);
    av_sample_sd_reading = 1;
    const FRESULT result = f_open(context,path,FA_READ);
    av_sample_sd_reading = 0;
    if (result == FR_OK) return ASP_OK;
    return result == FR_NO_FILE || result == FR_NO_PATH ? ASP_MISSING : ASP_IO;
}

static void closeWav(void *context) { f_close(context); }

static size_t readWav(void *context,uint32_t offset,void *data,size_t count)
{
    FIL *file = context;
    av_sample_sd_service_audio();
    av_sample_sd_reading = 1;
#if LXR_CPU_PROFILE
    const uint32_t start = DWT->CYCCNT;
#endif
#if defined(FREAKIT_SAFE4) && LXR_CPU_PROFILE
    if (av_page_active) ++audioCpuProfile.pageReads;
#endif
    UINT bytes = 0;
    const FRESULT seek = f_tell(file) == offset ? FR_OK : f_lseek(file,offset);
    const FRESULT result = seek == FR_OK ? f_read(file,data,(UINT)count,&bytes) : seek;
#if LXR_CPU_PROFILE
    diagReadCycles = DWT->CYCCNT - start;
    diagReadMs = HAL_GetTick();
#endif
    av_sample_sd_reading = 0;
    return result == FR_OK ? bytes : 0;
}

static unsigned voiceTrim(const uint8_t *kit, unsigned voice)
{
    return kit[PAR_RACK_VALUES + voice*32 + ASP_START] & 127;
}

int av_sample_sd_sync(const uint8_t *kit, int cardPresent)
{
    static FIL playFiles[ASP_STREAM_LIMIT], previewFile;
    static const AvStreamIO driver = {
        {&playFiles[0], &playFiles[1], &previewFile}, openWav, closeWav, readWav
    };
    static uint8_t initialized, mounted;
    if (!initialized) { av_stream_set_io(&driver); initialized = 1; }
    if (!cardPresent) {
        if (mounted) {
            av_stream_card_removed();
            memset(checked, 0, sizeof checked);
            mounted = 0;
        }
        return 0;
    }
    mounted = 1;
    int changed = 0;
    for (unsigned voice = 0; voice < 6; ++voice) {
        char name[ASP_ROOT_LENGTH];
        if (!av_sample_kit_name(kit, voice, name)) {
            av_stream_bind(voice, "", 0);
            // An unassigned slot can still be playing a browser preview.
            if (!browser.active || browser.voice != voice) av_sample_reset_voice(voice);
            checked[voice].name[0] = 0;
        } else {
            const unsigned trim = voiceTrim(kit, voice);
            if (!av_stream_matches(voice, name, trim)) {
                av_stream_bind(voice, name, trim);
                if (av_stream_matches(voice, name, trim)) changed = 1;
            }
        }
    }
#ifdef FREAKIT_SAFE5
    static uint32_t previous;
    const uint32_t start = HAL_GetTick();
    if (previous && start - previous > av_panel_gap_ms) av_panel_gap_ms = start - previous;
    previous = start;
#endif
    av_stream_service();
#ifdef FREAKIT_SAFE5
    const uint32_t duration = HAL_GetTick() - start;
    if (duration > av_service_ms) av_service_ms = duration;
#endif
    if (browser.active) return changed;
    for (unsigned voice = 0; voice < 6; ++voice) {
        char name[ASP_ROOT_LENGTH];
        if (!av_sample_kit_name(kit, voice, name)) continue;
        const unsigned trim = voiceTrim(kit, voice);
        if (av_stream_matches(voice, name, trim)) continue;
        if (checked[voice].trim == trim && !strcmp(checked[voice].name, name)) continue;
        AvSampleResult status;
        if (av_stream_result(name, trim, &status)) {
            if (status == ASP_OK) av_stream_bind(voice, name, trim);
            strcpy(checked[voice].name, name);
            checked[voice].trim = trim;
            checked[voice].result = status;
            return 1;
        }
        av_stream_request(name, trim);
        break;
    }
    return changed;
}

const char *av_sample_sd_status(const uint8_t *kit, unsigned voice)
{
    char name[ASP_ROOT_LENGTH];
    if (!av_sample_kit_name(kit, voice, name)) return "---";
    const unsigned trim = voiceTrim(kit, voice);
    if (av_stream_matches(voice, name, trim)) return "Set";
    if (checked[voice].trim != trim || strcmp(checked[voice].name, name)) return "...";
    return checked[voice].result == ASP_MISSING ? "Mis" : "Err";
}

static void closeDirectory(void)
{
    if (browser.directoryOpen) f_closedir(&browser.directory);
    browser.directoryOpen = 0;
}

void av_sample_browser_begin(unsigned voice,const uint8_t *kit,uint32_t now)
{
    browser.trim = voiceTrim(kit, voice);
    browser.active = 1;
    browser.voice = voice;
    browser.count = browser.item = 0;
    browser.changed = now;
    browser.status = SCAN;
    browser.error = NULL;
    av_stream_cancel_request();
    av_sample_cancel_preview();
}

int av_sample_browser_active(void) { return browser.active; }

void av_sample_browser_cancel(void)
{
    if (!browser.active) return;
    browser.active = 0;
    closeDirectory();
    av_stream_cancel_request();
    av_sample_cancel_preview();
}

static int scan(const uint8_t *kit)
{
    if (!av_stream_can_browse()) return 0;
    av_sample_sd_reading = 1;
    if (!browser.directoryOpen) {
        if (f_opendir(&browser.directory,SAMPLE_FOLDER) != FR_OK) {
            av_sample_sd_reading = 0;
            browser.status = FAILED;
            browser.error = "No /SAMPLES";
            return 1;
        }
        browser.directoryOpen = 1;
    }
    FILINFO info;
    char current[ASP_ROOT_LENGTH];
    av_sample_kit_name(kit,browser.voice,current);
    for (unsigned i=0; i<SCAN_BATCH; ++i) {
        av_sample_sd_service_audio();
        if (browser.count == FILE_LIMIT || f_readdir(&browser.directory,&info) != FR_OK || !info.fname[0]) {
            closeDirectory();
            browser.status = BROWSE;
            if (!browser.count) browser.error = "No WAV files";
            else if (*current && !av_stream_matches(browser.voice,current,browser.trim)) browser.error = "Missing WAV";
            else if (!*current || browser.count == 1) browser.status = PENDING;
            av_sample_sd_reading = 0;
            return 1;
        }
        if ((info.fattrib & AM_DIR) || !av_sample_valid_name(info.fname)) continue;
        const unsigned item = browser.count++;
        char *name = browser.names[item];
        for (unsigned j=0; j<ASP_ROOT_LENGTH; ++j) {
            const char c = info.fname[j];
            name[j] = c >= 'a' && c <= 'z' ? c-'a'+'A' : c;
            if (!c) break;
        }
        if (!strcmp(current,name)) browser.item = item;
    }
    av_sample_sd_reading = 0;
    return 0;
}

int av_sample_browser_tick(const uint8_t *kit,uint32_t now)
{
    if (!browser.active) return 0;
    if (browser.status == SCAN) return scan(kit);
    if (!browser.count) return 0;
    const char *name = browser.names[browser.item];
    if (browser.status == LOADED) {
        av_stream_preview(browser.voice, name, browser.trim);
        browser.status = NEED_HIT;
        return 1;
    }
    if (browser.status == NEED_HIT && av_sample_heard(browser.voice,name)) {
        browser.status = PREVIEW;
        return 1;
    }
    if (browser.status == PENDING && now-browser.changed >= SETTLE_MS) {
        av_stream_request(name, browser.trim);
        browser.status = LOADING;
    }
    AvSampleResult result;
    if (browser.status != LOADING || !av_stream_result(name, browser.trim, &result)) return 0;
    browser.error = result == ASP_OK ? NULL : av_sample_error(result);
    /* Let the next encoder poll supersede this candidate before publishing. */
    browser.status = result == ASP_OK ? LOADED : FAILED;
    return 1;
}

void av_sample_browser_encoder(uint8_t *kit,int move,int click,uint32_t now)
{
    if (!browser.count || browser.status == SCAN) return;
    if (move) {
        int next = (int)browser.item + move;
        if (next < 0) next = 0;
        if ((unsigned)next >= browser.count) next = (int)browser.count-1;
        av_stream_cancel_request();
        browser.item = (unsigned)next;
        browser.changed = now;
        browser.status = PENDING;
        browser.error = NULL;
    } else if (click) {
        const char *name = browser.names[browser.item];
        if ((browser.status == PREVIEW || browser.status == NEED_HIT) && av_sample_heard(browser.voice,name)) {
            if (av_sample_set_name(kit,browser.voice,name)) {
                av_stream_keep_preview(browser.voice);
            }
            av_sample_browser_cancel();
        } else if (browser.status == BROWSE || browser.status == FAILED) {
            browser.changed = now-SETTLE_MS;
            browser.status = PENDING;
            browser.error = NULL;
        }
    }
}

void av_sample_browser_lines(char first[17],char second[17])
{
    const char *message = browser.error ? browser.error :
        browser.status == SCAN ? "Reading SAMPLES" :
        browser.status == NEED_HIT ? "Trigger to hear" :
        browser.status == PENDING || browser.status == LOADING || browser.status == LOADED ? "Loading WAV" :
        browser.status == PREVIEW ? "DATA: keep" : "Turn DATA";
    snprintf(first,17,"%s",browser.count ? browser.names[browser.item] : "AV Sample WAV");
    snprintf(second,17,"%s",message);
}
