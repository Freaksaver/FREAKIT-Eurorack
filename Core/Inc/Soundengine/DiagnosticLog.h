/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
/* One block. Each voice excludes SVF but includes its own setup, drive
   and transient. FX core excludes the return, which the bus time includes. */
typedef struct {
    uint32_t voice[6], mix, duckPrep, drive, bassSetup, bassPunch, core[2];
} DiagParts;
#endif

/* ISR-owned counters; inspect in debugger or CONFIG info display. */
typedef struct {
    uint32_t lastLateCycles, notReady, dmaGap, peakMs, lastLateMs, lastOverMs, lastAspMs;
    uint32_t lastCycles, peakCycles, overBudget, lateDma;
    uint64_t blocks, totalCycles;
#if FREAKIT_SAFE >= 2
    uint32_t startupMiss, startupGap;
#if FREAKIT_SAFE == 3
    uint32_t hatCycles[2], dmaRequest, waitCycles;
#ifdef FREAKIT_SAFE4
    uint32_t pageReads;
    uint8_t requestStage, renderStage, missStage;
#endif
#endif
#endif
#ifdef FREAKIT_OPT3
    uint32_t sceneCycles;
#endif
#ifdef FREAKIT_OPT5
    uint32_t kickHatSetup, panelRequests;
#endif
    uint32_t modCycles, filterCycles, masterCycles;
    uint32_t fxACycles, fxBCycles, fxCCycles, fxAPeak, fxBPeak, fxCPeak;
#if LXR_CPU_PROFILE && defined(FREAKIT_EURO_STANDARD)
    DiagParts parts;
#endif
} AudioCpuProfile;
extern volatile AudioCpuProfile audioCpuProfile;

/* The LCD polls the existing counter. No new work in the audio path. */
typedef struct {
    uint32_t seen, shownAt;
    uint8_t visible, cooling, pending;
} DiagWarning;

static inline int diag_warning_tick(DiagWarning *w, uint32_t now, uint32_t over, int canShow)
{
    const int previous = w->visible;
    if (w->cooling && now - w->shownAt >= 15000u) w->cooling = 0;
    if (over != w->seen) {
        w->seen = over;
        if (over && !w->cooling) w->pending = 1;
    }
    if (!canShow || now - w->shownAt >= 1500u) w->visible = 0;
    if (canShow && w->pending) {
        w->shownAt = now;
        w->visible = w->cooling = 1;
        w->pending = 0;
    }
    return previous != w->visible;
}

enum { DIAG_HISTORY = 8, DIAG_STREAMS = 2 };
typedef struct {
    char name[13];
    uint8_t voice, pitch;
    uint16_t buffered;
    uint32_t position;
} DiagStream;

typedef struct {
    uint32_t ms, cycles, fx[3], lateCycles, lateMs, sdCycles, sdAge;
    uint16_t history[DIAG_HISTORY], morph;
    uint8_t flags, hits, starved, kit, scene, page, index, info, lcd, reading, muted, bypass, sends[3];
    uint8_t engine[6], type[3], mix[3], level[3], master[4], amount[4], fixed[3];
#ifdef FREAKIT_OPT3
    uint8_t editing;
    uint32_t sceneCycles, waitCycles;
#endif
#ifdef FREAKIT_OPT5
    uint32_t kickHatSetup;
#endif
    DiagStream stream[DIAG_STREAMS];
} DiagEvent;

typedef struct {
    uint32_t ms, clock, budget, stack, ram, itcm;
    unsigned underruns, capped, minimum, readUs, wavErrors, diskErrors;
#ifdef FREAKIT_SAFE5
    uint32_t sdPeak[4], sdPhase, sdError, sdFailMs, panelGapMs, serviceMs;
#endif
} DiagSummary;

extern uint8_t diagHits, diagStarved;
extern volatile uint8_t diagPaused;
void diag_block(uint32_t now, uint32_t budget);
void diag_mark(void);
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
void diag_temperature_tick(uint32_t now);
#endif
void diag_kit_loading(void);
void diag_kit_loaded(unsigned slot);
void diag_context(DiagEvent *event);
void diag_menu(DiagEvent *event);
void diag_streams(DiagEvent *event, const uint8_t *kit);
void diag_overhead(uint32_t cycles);
extern uint32_t diagReadCycles, diagReadMs;
int diag_recent_hits(uint32_t now);
const char *diag_write(const DiagSummary *summary, const AudioCpuProfile *profile);
void diag_resume(void);
const char *diag_export(void);
