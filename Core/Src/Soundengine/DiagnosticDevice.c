/* SPDX-License-Identifier: GPL-3.0-only */
#if LXR_CPU_PROFILE
#include "main.h"
#include "Parameters.h"
#include "Soundengine/Soundengine.h"
#include "Soundengine/DSPAudio/ChannelRack.h"
#include "Soundengine/DSPAudio/AvSampleStream.h"
#include "Soundengine/FxBus.h"
#include "Performance/OutputFx.h"
#include "Performance/Runtime.h"
#include "Performance/Playback.h"
#include "menu/menu.h"
#include "buttonHandler.h"
#include "Preset/AvSampleBrowser.h"
#include "bsp_driver_sd.h"

extern char _itcm_text_end, _estack;
extern void *_sbrk(int increment);

void diag_context(DiagEvent *e)
{
    static const unsigned sends[] = {PAR_SEND_A, PAR_SEND_B, PAR_SEND_C};
    static const unsigned bypass[] = {PAR_FX_A_BYPASS, PAR_FX_B_BYPASS, PAR_FX_C_BYPASS};
    static const unsigned returns[] = {PAR_FX_A_RETURN, PAR_FX_B_RETURN, PAR_FX_C_RETURN};
    const uint8_t *kit = lxr_scene_dsp_kit(activeParameters);
    e->kit = menu_loadedPresetNr[CURRENT_KIT];
    e->scene = lxr_perf_active() + 1;
#ifdef FREAKIT_OPT3
    e->editing = lxr_perf_editing();
#endif
    e->morph = lxr_perf_amount();
    e->reading = av_sample_sd_reading;
    e->muted = buttonHandler_getMutedVoices();
    diag_menu(e);
    for (unsigned i = 0; i < 6; ++i) e->engine[i] = rack_engine(kit,i);
    for (unsigned i = 0; i < 3; ++i) {
        const int enabled = i == 2 ? FxKit_hasThird(kit) : FxKit_hasExtension(kit);
        e->type[i] = i ? FxKit_get(kit,FxKit_busId(i,PAR_FX_TYPE)) : kit[PAR_FX_TYPE];
        e->mix[i] = i ? FxKit_get(kit,FxKit_mixId(i)) : kit[PAR_FX_DRY_WET];
        e->level[i] = enabled ? kit[returns[i]] : 100;
        e->fixed[i] = MasterFxKit_fixed_get(kit,MasterFxKit_fixed_id(i));
        if (FxKit_hasDirect(kit) && kit[bypass[i]]) e->bypass |= 1u << i;
        if (enabled) for (unsigned ch = 0; ch < 6; ++ch)
            if (kit[sends[i]+ch]) e->sends[i] |= 1u << ch;
    }
    e->fixed[0] = 0; /* Retired fixed CRS. */
    for (unsigned i = 0; i < 4; ++i) {
        e->master[i] = MasterFxKit_type(kit,i);
        e->amount[i] = MasterFxKit_value(kit,i);
    }
    diag_streams(e,kit);
}

const char *diag_export(void)
{
    if (BSP_SD_IsDetected() != SD_PRESENT) return "No SD card";
    const AvStreamStats stats = av_stream_stats();
    const uint32_t now = HAL_GetTick();
    if (stats.active || av_sample_sd_reading || diag_recent_hits(now)) return "Stop playback";
    diagPaused = 1;
    const AudioCpuProfile profile = audioCpuProfile;
    const uintptr_t heap = (uintptr_t)_sbrk(0), itcm = (uintptr_t)&_itcm_text_end;
    DiagSummary summary = {
        .ms = now, .clock = SystemCoreClock,
        .budget = SystemCoreClock / (uint32_t)REAL_FS * OUTPUT_DMA_SIZE,
        .ram = heap < (uintptr_t)&_estack ? (uintptr_t)&_estack - heap : 0,
        .itcm = itcm < 16384 ? 16384 - itcm : 0, .stack = soundengine_stackReserve(),
        .underruns = stats.underruns, .capped = stats.rejected, .minimum = stats.minimumFrames,
        .readUs = av_sample_sd_max_us(), .wavErrors = av_sample_sd_errors(), .diskErrors = av_disk_errors()
    };
#ifdef FREAKIT_SAFE5
    av_sd_timing(summary.sdPeak, &summary.sdPhase, &summary.sdError, &summary.sdFailMs);
    summary.panelGapMs = av_panel_gap_ms;
    summary.serviceMs = av_service_ms;
#endif
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
    HAL_TIM_Base_Start_IT(&htim2);
#endif
    const char *result = diag_write(&summary,&profile);
#if USE_INTERRUPT_ONLY_DURING_SAVE_PROJ
    HAL_TIM_Base_Stop_IT(&htim2);
#endif
    diag_resume();
    return result;
}
#endif
