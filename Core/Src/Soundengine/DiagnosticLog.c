/* SPDX-License-Identifier: GPL-3.0-only */
#if LXR_CPU_PROFILE
#include "Soundengine/DiagnosticLog.h"
#ifdef FREAKIT_EURO_STANDARD
#include "Soundengine/config.h"
#include "Performance/Runtime.h"
#ifdef STM32F765xx
#include "Soundengine/DSPAudio/UnityShape.h"
#endif
#endif
#include "ff.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

/* One audio producer. The foreground freezes it while exporting. */
enum { PEAK=1, MARK=2, GAP=4, MISS=8, OVER=16, ASP=32 };
#ifdef FREAKIT_SAFE5
enum { ASP_SNAPSHOTS = 8, KIT_RUNS = 32 };
static uint32_t droppedRuns, aspCount;
#elif defined(FREAKIT_SAFE4)
enum { ASP_SNAPSHOTS = 3, KIT_RUNS = 16 };
#else
enum { ASP_SNAPSHOTS = 3, KIT_RUNS = 8 };
#endif
static DiagEvent events[5 + ASP_SNAPSHOTS];
_Static_assert(sizeof(DiagEvent) <= 160, "Review logger SRAM");
static unsigned aspSlot;
static uint32_t previousMiss, previousGap, hitMs, bucket;
static uint16_t history[DIAG_HISTORY];
static uint8_t marked, hitSeen;
uint8_t diagHits, diagStarved;
volatile uint8_t diagPaused;
uint32_t diagReadCycles, diagReadMs;
static uint64_t captureTotal, captureBlocks;
static uint32_t capturePeak;

/* A single foreground write publishes the slot and load generation to audio.
   Ignore SD work and the first 500 ms after loading, including old tails. */
typedef struct {
    uint32_t start, end, blocks, peak, over, missed, starved;
    uint32_t mod, filters, fx[3], master;
#if FREAKIT_SAFE == 3
    uint32_t hatMax[2], waitMax, maxElapsed, firstMiss, lastMiss;
    uint64_t hatTotal[2];
#ifdef FREAKIT_SAFE4
    uint32_t reads, stageBlocks[3], stageWait[3], stageMiss[3];
#endif
#endif
    uint8_t slot, hits;
} KitRun;
static KitRun runs[KIT_RUNS];
_Static_assert(sizeof events + sizeof runs <= 6656, "Review diagnostic memory budget");
#ifdef FREAKIT_EURO_STANDARD
/* Foreground reads only while capture is frozen. Keep the 32-window ring
   in sync, with a second snapshot for a potentially different DMA peak. */
typedef struct {
    DiagParts parts;
    uint32_t ms, render, wait, sceneCost, filters, master, mod, fx[2], setup;
    uint16_t morph;
    uint8_t hits, scene;
} PeakCost;
typedef struct {
    PeakCost render, elapsed;
    uint32_t first, hits, hitOver, repeatMax, tailMax;
} KitCosts;
static INDTCMZ KitCosts costs[KIT_RUNS];
static INDTCMZ PeakCost overall;
_Static_assert(sizeof costs + sizeof overall <= 7168, "Check DTCM and stack reserve");

static void snapshotCost(PeakCost *dst, uint32_t now, uint8_t hits)
{
    const volatile AudioCpuProfile *p = &audioCpuProfile;
    dst->parts = p->parts;
    dst->ms = now;
    dst->hits = hits;
    dst->render = p->lastCycles;
    dst->wait = p->waitCycles;
    dst->mod = p->modCycles;
    dst->setup = p->kickHatSetup;
    dst->filters = p->filterCycles;
    dst->sceneCost = p->sceneCycles;
    dst->master = p->masterCycles;
    dst->fx[0] = p->fxACycles;
    dst->fx[1] = p->fxBCycles;
    dst->scene = lxr_perf_active() + 1;
    dst->morph = lxr_perf_amount();
}
#endif
static unsigned nextRun, runCount;
static volatile uint32_t loadState;
void diag_kit_loading(void) { loadState &= ~255u; }
void diag_kit_loaded(unsigned slot) { loadState = ((loadState + 256u) & ~255u) | (slot + 1u); }

static void recordKit(uint32_t now, uint32_t cycles, uint32_t budget, uint32_t missed,
                      uint8_t hits, uint8_t starved)
{
    static uint32_t lastState, since;
    static KitRun *run;
#ifdef FREAKIT_SAFE4
    static uint32_t lastReads;
    const uint32_t reads = audioCpuProfile.pageReads;
    const uint32_t delta = reads - lastReads;
    lastReads = reads;
#endif
    const uint32_t state = loadState;
    if (!(state & 255u)) return;
    if (state != lastState) {
        lastState = state;
        since = now;
        run = NULL;
    }
    if (!run) {
        if (now - since < 500 || !hits) return;
#ifdef FREAKIT_EURO_STANDARD
        costs[nextRun] = (KitCosts){0};
#endif
        run = &runs[nextRun];
        nextRun = (nextRun + 1) % KIT_RUNS;
        if (runCount < KIT_RUNS) ++runCount;
#ifdef FREAKIT_SAFE5
        else if (droppedRuns != UINT32_MAX) ++droppedRuns;
#endif
        *run = (KitRun){.slot = (state & 255u) - 1u, .start = now};
    }
    if (now - hitMs >= 500) return;
    run->end = now;
    ++run->blocks;
    run->hits |= hits;
#ifdef FREAKIT_EURO_STANDARD
    KitCosts *detail = &costs[run - runs];
    const uint32_t elapsed = audioCpuProfile.waitCycles + cycles;
    if (hits) {
        if (!detail->hits++) detail->first = cycles;
        else if (cycles > detail->repeatMax) detail->repeatMax = cycles;
        if (cycles >= budget) ++detail->hitOver;
    } else if (cycles > detail->tailMax) detail->tailMax = cycles;
    if (cycles > run->peak) snapshotCost(&detail->render, now, hits);
    if (elapsed > run->maxElapsed) {
        if (cycles > run->peak) detail->elapsed = detail->render;
        else snapshotCost(&detail->elapsed, now, hits);
    }
#endif
    /* Capture the same block for every stage, never a sum of separate peaks. */
    if (cycles > run->peak) {
        run->peak = cycles;
        run->mod = audioCpuProfile.modCycles;
        run->filters = audioCpuProfile.filterCycles;
        run->fx[0] = audioCpuProfile.fxACycles;
        run->fx[1] = audioCpuProfile.fxBCycles;
        run->fx[2] = audioCpuProfile.fxCCycles;
        run->master = audioCpuProfile.masterCycles;
    }
    if (cycles >= budget) ++run->over;
#if FREAKIT_SAFE == 3
    for (unsigned i = 0; i < 2; ++i) {
        const uint32_t h = audioCpuProfile.hatCycles[i];
        run->hatTotal[i] += h;
        if (h > run->hatMax[i]) run->hatMax[i] = h;
    }
    const uint32_t wait = audioCpuProfile.waitCycles;
#ifdef FREAKIT_SAFE4
    const unsigned stage = audioCpuProfile.renderStage;
    run->reads += delta;
    ++run->stageBlocks[stage];
    if (wait > run->stageWait[stage]) run->stageWait[stage] = wait;
    if (missed) run->stageMiss[audioCpuProfile.missStage] += missed;
#endif
    if (wait > run->waitMax) run->waitMax = wait;
    if (wait + cycles > run->maxElapsed) run->maxElapsed = wait + cycles;
    if (missed) {
        if (!run->missed) run->firstMiss = now;
        run->lastMiss = now;
    }
#endif
    run->missed += missed;
    if (starved) ++run->starved;
}

void diag_mark(void) { marked = 1; }
int diag_recent_hits(uint32_t now) { return hitSeen && now - hitMs < 500; }

void diag_resume(void)
{
    previousMiss = audioCpuProfile.notReady;
    previousGap = audioCpuProfile.dmaGap;
    diagHits = diagStarved = 0;
#ifdef FREAKIT_OPT5
    audioCpuProfile.kickHatSetup = 0;
#endif
    diagPaused = 0;
}

void diag_overhead(uint32_t cycles)
{
    captureTotal += cycles;
    ++captureBlocks;
    if (cycles > capturePeak) capturePeak = cycles;
}

void diag_block(uint32_t now, uint32_t budget)
{
    const volatile AudioCpuProfile *p = &audioCpuProfile;
    const uint32_t cycles = p->lastCycles, miss = p->notReady, gap = p->dmaGap;
#ifdef FREAKIT_OPT5
    const uint32_t kickHatSetup = p->kickHatSetup;
#endif
    const uint8_t hits = diagHits, starved = diagStarved;
    diagHits = diagStarved = 0;
    if (hits) { hitSeen = 1; hitMs = now; }
    recordKit(now, cycles, budget, miss - previousMiss, hits, starved);
#ifdef FREAKIT_EURO_STANDARD
    if (cycles > events[0].cycles) snapshotCost(&overall, now, hits);
#endif
#ifdef FREAKIT_OPT5
    audioCpuProfile.kickHatSetup = 0;
#endif
    /* 128 ms bins, current partial bin last. Quantize only the history. */
    const uint32_t bin = now >> 7;
    if (bin != bucket) {
        if (bin - bucket >= DIAG_HISTORY) memset(history, 0, sizeof history);
        else while (bucket != bin) history[++bucket % DIAG_HISTORY] = 0;
        bucket = bin;
    }
    const uint32_t scaled = cycles >> 8;
    if (scaled > history[bin % DIAG_HISTORY])
        history[bin % DIAG_HISTORY] = scaled > UINT16_MAX ? UINT16_MAX : scaled;

    unsigned flags = (cycles > events[0].cycles ? PEAK : 0) | (marked ? MARK : 0) |
        (gap != previousGap ? GAP : 0) | (miss != previousMiss ? MISS : 0) |
        (cycles >= budget ? OVER : 0) | (starved ? ASP : 0);
    previousMiss = miss;
    previousGap = gap;
    marked = 0;
    if (!flags) return;
    /* Protect independent evidence. Limit repeated snapshots during bursts. */
    unsigned save = flags;
    if ((flags & GAP) && p->lastLateCycles <= events[2].lateCycles) save &= ~GAP;
    if ((flags & MISS) && events[3].flags && now - events[3].ms < 1000) save &= ~MISS;
    if ((flags & OVER) && events[4].flags && now - events[4].ms < 1000) save &= ~OVER;
    if (!save) return;
    DiagEvent e = {
        .ms = now, .cycles = cycles, .flags = flags, .hits = hits, .starved = starved,
#ifdef FREAKIT_OPT3
        .sceneCycles = p->sceneCycles, .waitCycles = p->waitCycles,
#endif
#ifdef FREAKIT_OPT5
        .kickHatSetup = kickHatSetup,
#endif
        .fx = {p->fxACycles, p->fxBCycles, p->fxCCycles},
        .lateCycles = p->lastLateCycles, .lateMs = p->lastLateMs,
        .sdCycles = diagReadCycles, .sdAge = diagReadCycles ? now - diagReadMs : UINT32_MAX
    };
    for (unsigned i = 0; i < DIAG_HISTORY; ++i)
        e.history[i] = history[(bin + 1 + i) % DIAG_HISTORY];
    diag_context(&e);
    for (unsigned i = 0; i < 5; ++i)
        if (save & (1u << i)) events[i] = e;
    if (save & ASP) {
        events[5 + aspSlot] = e;
        aspSlot = (aspSlot + 1) % ASP_SNAPSHOTS;
#ifdef FREAKIT_SAFE5
        if (aspCount != UINT32_MAX) ++aspCount;
#endif
    }
}

static int line(FIL *f, const char *fmt, ...) __attribute__((format(printf,2,3)));
static int line(FIL *f, const char *fmt, ...)
{
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    UINT written;
    return n > 0 && n < (int)sizeof buf && f_write(f, buf, n, &written) == FR_OK && written == (UINT)n;
}

/* Formatting, divisions and all filesystem calls are confined to Export Log. */
#define OUT(...) do { if (!line(f, __VA_ARGS__)) return 0; } while (0)
#define U(x) ((unsigned)(x))
#define THREE(a) U((a)[0]), U((a)[1]), U((a)[2])
#ifdef FREAKIT_EURO_STANDARD
static int reportCost(FIL *f, unsigned kit, const char *peak, const PeakCost *p)
{
    const DiagParts *v = &p->parts;
    OUT("[cost] kit=%u peak=%s ms=%u hits=%u scene=%u morph=%u render=%u wait=%u sceneCycles=%u mod=%u filters=%u master=%u\r\n",
        kit, peak, U(p->ms), p->hits, p->scene, p->morph, U(p->render), U(p->wait),
        U(p->sceneCost), U(p->mod), U(p->filters), U(p->master));
    OUT("[voices] cycles=%u,%u,%u,%u,%u,%u setup=%u bassSetup=%u bassPunch=%u drive=%u\r\n",
        THREE(v->voice), THREE(v->voice+3), U(p->setup), U(v->bassSetup), U(v->bassPunch), U(v->drive));
    OUT("[buses] mix=%u duckPrep=%u fx=%u,%u core=%u,%u\r\n",
        U(v->mix), U(v->duckPrep), U(p->fx[0]), U(p->fx[1]), U(v->core[0]), U(v->core[1]));
    return 1;
}
#endif
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
/* Foreground only. The ratio cancels both VDDA drift and JDR left alignment.
   STM32F765 datasheet, tables 78–79, 30 and 110 C at the same VDDA as VREFINT. */
static struct {
    uint32_t started, lastMs, peakMs, samples, errors, refSum, sensorSum;
    int first, latest, peak;
    uint8_t pending, count;
} temperature;

static void recordTemperature(uint32_t now, unsigned ref, unsigned sensor)
{
    const int low = *TEMPSENSOR_CAL1_ADDR_CMSIS, high = *TEMPSENSOR_CAL2_ADDR_CMSIS;
    const unsigned cal = *VREFINT_CAL_ADDR_CMSIS;
    if (!ref || !sensor || !low || low > 4095 || !high || high > 4095 ||
        low == high || !cal || cal > 4095) {
        ++temperature.errors;
        return;
    }
    const int64_t delta = (int64_t)sensor * cal - (int64_t)low * ref;
    const int64_t value = 300 + 800 * delta / ((int64_t)(high - low) * ref);
    if (value < -500 || value > 1500) {
        ++temperature.errors;
        return;
    }
    if (!temperature.samples) temperature.first = (int)value;
    if (!temperature.samples || value > temperature.peak) {
        temperature.peak = (int)value;
        temperature.peakMs = now;
    }
    temperature.latest = (int)value;
    temperature.lastMs = now;
    ++temperature.samples;
}

void diag_temperature_tick(uint32_t now)
{
    const uint32_t elapsed = now - temperature.started;
    if (temperature.pending) {
        if (ADC1->SR & ADC_SR_JEOC) {
            temperature.refSum += ADC1->JDR1;
            temperature.sensorSum += ADC1->JDR2;
            if (++temperature.count == 8) {
                recordTemperature(now, temperature.refSum, temperature.sensorSum);
                temperature.refSum = temperature.sensorSum = temperature.count = 0;
            }
        } else if (elapsed < 125) {
            return;
        } else {
            ++temperature.errors;
            temperature.refSum = temperature.sensorSum = temperature.count = 0;
        }
        temperature.pending = 0;
    }
    if (elapsed < 125 || !(ADC1->CR2 & ADC_CR2_ADON)) return;
    temperature.started = now;
    ADC1->SR = ~(ADC_SR_JSTRT | ADC_SR_JEOC);
    SET_BIT(ADC1->CR2, ADC_CR2_JSWSTART);
    temperature.pending = 1;
}
#endif

static int report(FIL *f, const DiagSummary *s, const AudioCpuProfile *p)
{
#ifdef FREAKIT_EURO_STANDARD
    OUT("FREAKIT Eurorack %s diag=1 ms=%u Hz=%u budgetCycles=%u\r\n",
        FIRMWARE_VERSION, U(s->ms), U(s->clock), U(s->budget));
#ifdef STM32F765xx
    if (temperature.samples) {
        OUT("MCU_TEMP unit=0.1C first=%d last=%d max=%d maxMs=%u lastMs=%u samples=%u errors=%u\r\n",
            temperature.first, temperature.latest, temperature.peak, U(temperature.peakMs),
            U(temperature.lastMs), U(temperature.samples), U(temperature.errors));
    } else {
        OUT("MCU_TEMP unavailable samples=0 errors=%u\r\n", U(temperature.errors));
    }
#endif
#else
    OUT("FREAKIT Euro " FIRMWARE_VERSION
#ifdef FREAKIT_OPT5
        " OPT5"
#elif defined(FREAKIT_OPT4)
        " OPT4"
#elif defined(FREAKIT_OPT3)
        " OPT3"
#elif defined(FREAKIT_OPT2)
        " OPT2"
#elif defined(FREAKIT_OPT1)
        " OPT1"
#elif defined(FREAKIT_SAFE5)
        " SAFE5"
#elif defined(FREAKIT_SAFE4)
        " SAFE4"
#elif FREAKIT_LAYOUT_TEST == 2
        " SAFE3K"
#elif defined(FREAKIT_LAYOUT_TEST)
        " SAFE3L"
#elif FREAKIT_SAFE == 3
        " SAFE3"
#elif FREAKIT_SAFE == 2
        " SAFE2"
#elif defined(FREAKIT_SAFE)
        " SAFE1"
#elif defined(FREAKIT_FIXED_DJF) && defined(FREAKIT_TEST_128)
        " DJ128"
#elif defined(FREAKIT_FIXED_DJF)
        " DJ64"
#elif defined(FREAKIT_TEST_128) && defined(FREAKIT_DUO_TEST)
        " D128"
#elif defined(FREAKIT_TEST_128)
        " T128"
#elif defined(FREAKIT_DUO_TEST)
        " DUO"
#endif
        " diag=1 ms=%u Hz=%u budgetCycles=%u\r\n",
        U(s->ms), U(s->clock), U(s->budget));
#endif
#ifdef FREAKIT_OPT5
    OUT("panelRequests=%u\r\n", U(p->panelRequests));
#endif
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
    OUT("unityShape=%u\r\n", SVF_unityReady);
#endif
    OUT("st1Master=slots,DRV,DCK\r\n");
    OUT("renderMean=%u peak=%u peakMs=%u fxPeak=%u,%u,%u captureMean=%u capturePeak=%u\r\n",
        p->blocks ? U(p->totalCycles/p->blocks) : 0, U(p->peakCycles), U(p->peakMs),
        U(p->fxAPeak), U(p->fxBPeak), U(p->fxCPeak),
        captureBlocks ? U(captureTotal/captureBlocks) : 0, U(capturePeak));
    OUT("late=%u miss=%u gap=%u over=%u lastLateMs=%u lastOverMs=%u lastAspMs=%u\r\n",
        U(p->lateDma), U(p->notReady), U(p->dmaGap), U(p->overBudget),
        U(p->lastLateMs), U(p->lastOverMs), U(p->lastAspMs));
#if FREAKIT_SAFE >= 2
    OUT("startupMiss=%u startupGap=%u runtimeMiss=%u runtimeGap=%u\r\n",
        U(p->startupMiss), U(p->startupGap),
        U(p->notReady - p->startupMiss), U(p->dmaGap - p->startupGap));
#endif
    OUT("aspUnderruns=%u capped=%u minFrames=%u maxReadUs=%u wavErrors=%u diskErrors=%u stack=%u ram=%u itcm=%u\r\n",
        s->underruns,s->capped,s->minimum,s->readUs,s->wavErrors,s->diskErrors,U(s->stack),U(s->ram),U(s->itcm));
#ifdef FREAKIT_SAFE5
    OUT("[sd] launchUs=%u dmaUs=%u readyUs=%u abortUs=%u serviceMs=%u panelGapMs=%u\r\n",
        U(s->sdPeak[0]), U(s->sdPeak[1]), U(s->sdPeak[2]), U(s->sdPeak[3]), U(s->serviceMs), U(s->panelGapMs));
    OUT("[sdError] phase=%u code=%u ms=%u\r\n", U(s->sdPhase), U(s->sdError), U(s->sdFailMs));
#endif
    OUT("flags=1:peak,2:mark,4:gap,8:miss,16:over,32:asp history=128ms_max_cycles_div256_oldest_first\r\n");
#ifdef FREAKIT_SAFE5
    OUT("[retention] windows=%u capacity=%u overwritten=%u aspEvents=%u aspCapacity=%u aspOverwritten=%u\r\n",
        runCount, KIT_RUNS, U(droppedRuns), U(aspCount), ASP_SNAPSHOTS,
        U(aspCount > ASP_SNAPSHOTS ? aspCount - ASP_SNAPSHOTS : 0));
#endif
    static const char *const labels[] = {"peak","mark","worstGap","miss","over","asp0","asp1","asp2"
#ifdef FREAKIT_SAFE5
        ,"asp3","asp4","asp5","asp6","asp7"
#endif
    };
    _Static_assert(sizeof labels / sizeof *labels == sizeof events / sizeof *events, "event labels");
    for (unsigned i = 0; i < sizeof events / sizeof *events; ++i) {
        unsigned index = i;
#ifdef FREAKIT_SAFE5
        if (i >= 5 && aspCount >= ASP_SNAPSHOTS)
            index = 5 + (aspSlot + i - 5) % ASP_SNAPSHOTS;
#endif
        const DiagEvent *e = &events[index];
        if (!e->flags) continue;
        OUT("[%s] ms=%u flags=%u render=%u fx=%u,%u,%u hits=%u starved=%u lateMs=%u lateCycles=%u\r\n",
            labels[i],U(e->ms),e->flags,U(e->cycles),U(e->fx[0]),U(e->fx[1]),U(e->fx[2]),
            e->hits,e->starved,U(e->lateMs),U(e->lateCycles));
        OUT("history=%u,%u,%u,%u,%u,%u,%u,%u reading=%u wavCycles=%u wavAgeMs=%u page=%u index=%u info=%u lcd=%u\r\n",
            THREE(e->history),e->history[3],e->history[4],e->history[5],e->history[6],e->history[7],
            e->reading,U(e->sdCycles),U(e->sdAge),e->page,e->index,e->info,e->lcd);
        OUT("kit=%u scene=%u morph=%u muted=%u engine=%u,%u,%u,%u,%u,%u type=%u,%u,%u mix=%u,%u,%u return=%u,%u,%u\r\n",
            e->kit,e->scene,e->morph,e->muted,THREE(e->engine),e->engine[3],e->engine[4],e->engine[5],
            THREE(e->type),THREE(e->mix),THREE(e->level));
#ifdef FREAKIT_OPT3
        OUT("editing=%u sceneCycles=%u waitCycles=%u\r\n",
            e->editing,U(e->sceneCycles),U(e->waitCycles));
#endif
#ifdef FREAKIT_OPT5
        OUT("kickHatSetup=%u\r\n", U(e->kickHatSetup));
#endif
        OUT("sendMasks=%u,%u,%u bypass=%u\r\n",THREE(e->sends),e->bypass);
        OUT("master=%u,%u,%u,%u amount=%u,%u,%u,%u fixed=%u,%u,%u\r\n",
            THREE(e->master),e->master[3],THREE(e->amount),e->amount[3],THREE(e->fixed));
        for (unsigned j = 0; j < DIAG_STREAMS; ++j) {
            const DiagStream *v = &e->stream[j];
            if (v->voice) OUT("voice=%u wav=%s pitch=%u position=%u buffered=%u\r\n",
                v->voice,v->name,v->pitch,U(v->position),v->buffered);
        }
    }
#ifdef FREAKIT_EURO_STANDARD
    if (overall.render && !reportCost(f, events[0].kit, "global", &overall)) return 0;
#endif
    for (unsigned i = 0; i < runCount; ++i) {
        const KitRun *r = &runs[(nextRun + KIT_RUNS - runCount + i) % KIT_RUNS];
        OUT("[play] kit=%u start=%u end=%u blocks=%u hitMask=%u peak=%u over=%u miss=%u starvedBlocks=%u\r\n",
            r->slot, U(r->start), U(r->end), U(r->blocks), r->hits, U(r->peak),
            U(r->over), U(r->missed), U(r->starved));
        OUT("[playPeak] kit=%u mod=%u filters=%u fx=%u,%u,%u master=%u\r\n",
            r->slot, U(r->mod), U(r->filters), U(r->fx[0]), U(r->fx[1]), U(r->fx[2]), U(r->master));
#if FREAKIT_SAFE == 3
#ifdef FREAKIT_SAFE4
        OUT("[page] kit=%u reads=%u otherReadDecode=%u,%u,%u wait=%u,%u,%u miss=%u,%u,%u\r\n",
            U(r->slot), U(r->reads), THREE(r->stageBlocks), THREE(r->stageWait), THREE(r->stageMiss));
#endif
        OUT("[timing] kit=%u hatMean=%u,%u hatPeak=%u,%u waitPeak=%u elapsedPeak=%u firstMissMs=%u lastMissMs=%u\r\n",
            r->slot, U(r->hatTotal[0]/r->blocks), U(r->hatTotal[1]/r->blocks),
            U(r->hatMax[0]), U(r->hatMax[1]), U(r->waitMax), U(r->maxElapsed), U(r->firstMiss), U(r->lastMiss));
#ifdef FREAKIT_EURO_STANDARD
        const KitCosts *c = &costs[r - runs];
        OUT("[triggers] kit=%u hitBlocks=%u hitOver=%u first=%u repeatPeak=%u tailPeak=%u\r\n",
            r->slot, U(c->hits), U(c->hitOver), U(c->first), U(c->repeatMax), U(c->tailMax));
        if (!reportCost(f, r->slot, "render", &c->render) ||
            !reportCost(f, r->slot, "elapsed", &c->elapsed)) return 0;
#endif
#endif
    }
    OUT("END\r\n");
    return 1;
}

const char *diag_write(const DiagSummary *s, const AudioCpuProfile *p)
{
    static char path[14];
    static unsigned next = 1;
    FIL file;
    for (; next <= 9999; ++next) {
        snprintf(path,sizeof path,"/DIAG%04u.TXT",next);
        FRESULT result = f_open(&file,path,FA_CREATE_NEW | FA_WRITE);
        if (result == FR_EXIST) continue;
        if (result != FR_OK) return "SD open failed";
        ++next;
        int ok = report(&file,s,p) && f_sync(&file) == FR_OK;
        if (f_close(&file) != FR_OK || !ok) return "SD write failed";
        return path + 1;
    }
    return "Log limit 9999";
}
#endif
