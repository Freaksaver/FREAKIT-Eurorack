#include "Performance/Runtime.h"
#include "Performance/RandomizerDevice.h"
/*
 * Soundengine.c
 *
 *  Created on: Mar 24, 2020
 *      Author: julian
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */
#include "Soundengine/Soundengine.h"
#include "Soundengine/AudioCodecManager.h"
#include "Preset/PresetManager.h"
#include <string.h>
//#include "Soundengine/USB/usb_manager.h"
#include "Soundengine/MIDI/Uart.h"

#if LXR_CPU_PROFILE
#include <stdio.h>
volatile AudioCpuProfile audioCpuProfile;

/* The reset handler moves MSP to DTCM. Only paint unused space below
   the current frame at boot, before HAL enables periodic interrupts. */
extern char _sccmstack, _dtcm_stack, _itcm_text_end, _estack;
extern void *_sbrk(int increment);
static uintptr_t paintEnd;
#define STACK_MARK UINT32_C(0x71a39db6)

void soundengine_initStackMonitor(void)
{
    uintptr_t sp = __get_MSP();
    if (sp <= (uintptr_t)&_sccmstack + 256 || sp > (uintptr_t)&_dtcm_stack) return;
    paintEnd = (sp - 256) & ~(uintptr_t)3;
    for (uintptr_t p = (uintptr_t)&_sccmstack; p < paintEnd; p += 4)
        *(volatile uint32_t *)p = STACK_MARK;
}

unsigned soundengine_stackReserve(void)
{
    uintptr_t p = (uintptr_t)&_sccmstack;
    while (p < paintEnd && *(volatile uint32_t *)p == STACK_MARK) p += 4;
    return p - (uintptr_t)&_sccmstack;
}

static unsigned percentage(uint64_t cycles, uint64_t budget)
{
    if (!budget) return 0;
    uint64_t percent = (cycles * 100 + budget / 2) / budget;
    return percent > 999 ? 999 : (unsigned)percent;
}

/* Called only by the CONFIG page. No LCD or division in the audio path. */
void soundengine_cpuInfo(unsigned page, char first[17], char second[17])
{
    const unsigned budget = SystemCoreClock / (uint32_t)REAL_FS * OUTPUT_DMA_SIZE;
    const volatile AudioCpuProfile *p = &audioCpuProfile;
    switch (page) {
    case 0: {
        /* Atomic snapshot of the two multi-word accumulators on Cortex-M7. */
        const uint32_t mask = __get_PRIMASK();
        __disable_irq();
        const uint64_t cycles = p->totalCycles, blocks = p->blocks;
        __set_PRIMASK(mask);
        snprintf(first, 17, "CPU %3u%% PK %3u%%", percentage(p->lastCycles, budget), percentage(p->peakCycles, budget));
        snprintf(second, 17, "Boot avg %3u%%", percentage(cycles, blocks * budget));
        break;
    }
    case 1:
        snprintf(first, 17, "Late %lu", (unsigned long)p->lateDma);
        snprintf(second, 17, "Over %lu", (unsigned long)p->overBudget);
        break;
    case 10:
        snprintf(first, 17, "Miss %lu", (unsigned long)p->notReady);
        snprintf(second, 17, "Gap %lu", (unsigned long)p->dmaGap);
        break;
    case 11:
        snprintf(first, 17, "PK %lus", (unsigned long)p->peakMs / 1000);
        if (p->lateDma) snprintf(second, 17, "Late %lus", (unsigned long)p->lastLateMs / 1000);
        else strcpy(second, "Late -");
        break;
    case 12:
        if (p->overBudget) snprintf(first, 17, "Over %lus", (unsigned long)p->lastOverMs / 1000);
        else strcpy(first, "Over -");
        if (p->lastAspMs) snprintf(second, 17, "ASP %lus", (unsigned long)p->lastAspMs / 1000);
        else strcpy(second, "ASP -");
        break;
    case 2:
        snprintf(first, 17, "FX peaks A B C %%");
        snprintf(second, 17, "A%3u B%3u C%3u", percentage(p->fxAPeak, budget),
                 percentage(p->fxBPeak, budget), percentage(p->fxCPeak, budget));
        break;
    default: {
        /* libnosys _sbrk(0) reports the current break without allocation. */
        const uintptr_t heap = (uintptr_t)_sbrk(0);
        const unsigned ram = heap < (uintptr_t)&_estack ? (uintptr_t)&_estack - heap : 0;
        const unsigned itcm = (uintptr_t)&_itcm_text_end;
        if (page == 3) {
            snprintf(first, 17, "RAM free %5u B", ram > 99999 ? 99999 : ram);
            snprintf(second, 17, "ITCM free %4u B", itcm < 16384 ? (unsigned)(16384 - itcm) : 0);
        } else {
            const unsigned reserve = soundengine_stackReserve();
            snprintf(first, 17, "DTCM stack min");
            snprintf(second, 17, "%u B %s", reserve, reserve < 1024 ? "LOW!" : "free");
        }
        break;
    }
    }
}
#endif

uint8_t soundengine_calcNextSampleBlock()
{
	if(bCurrentSampleValid!= SAMPLE_VALID)
	{
#if LXR_CPU_PROFILE
#if FREAKIT_SAFE == 2
        if (!audioCpuProfile.blocks) {
            audioCpuProfile.startupMiss = audioCpuProfile.notReady;
            audioCpuProfile.startupGap = audioCpuProfile.dmaGap;
        }
#endif
#if FREAKIT_SAFE == 3
        const uint32_t requested = audioCpuProfile.dmaRequest;
#ifdef FREAKIT_SAFE4
        audioCpuProfile.renderStage = audioCpuProfile.requestStage;
#endif
#endif
        uint32_t started = DWT->CYCCNT;
#if FREAKIT_SAFE == 3
        audioCpuProfile.waitCycles = requested ? started - requested : 0;
#endif
#endif
#if EURORACK_MODULE
        lxr_random_device_prepare_audio();
#endif
#if LXR_CPU_PROFILE && defined(FREAKIT_OPT3)
        const uint32_t sceneStart = DWT->CYCCNT;
#endif
        lxr_perf_prepare_audio();
#if LXR_CPU_PROFILE && defined(FREAKIT_OPT3)
        audioCpuProfile.sceneCycles = DWT->CYCCNT - sceneStart;
#endif
	#if USE_DAC2
		mixer_calcNextSampleBlock((int16_t*)&dma_buffer[bCurrentSampleValid*(OUTPUT_DMA_SIZE*2)],(int16_t*)&dma_buffer2[bCurrentSampleValid*(OUTPUT_DMA_SIZE*2)]);
	#else
		mixer_calcNextSampleBlock(&dma_buffer[bCurrentSampleValid*(OUTPUT_DMA_SIZE*2)],&dma_buffer2[(1-bCurrentSampleValid)*(OUTPUT_DMA_SIZE*2)]);
	#endif
#if LXR_CPU_PROFILE
        uint32_t cycles = DWT->CYCCNT - started;
        audioCpuProfile.lastCycles = cycles;
        if (cycles > audioCpuProfile.peakCycles) {
            audioCpuProfile.peakCycles = cycles;
            audioCpuProfile.peakMs = HAL_GetTick();
        }
        uint32_t budget = SystemCoreClock / (uint32_t)REAL_FS * OUTPUT_DMA_SIZE;
        if (cycles >= budget) {
            if (audioCpuProfile.overBudget != UINT32_MAX) ++audioCpuProfile.overBudget;
            audioCpuProfile.lastOverMs = HAL_GetTick();
        }
        audioCpuProfile.totalCycles += cycles;
        audioCpuProfile.blocks++;
#endif
		bCurrentSampleValid = SAMPLE_VALID;
#if LXR_CPU_PROFILE
        if (!diagPaused) {
            const uint32_t start = DWT->CYCCNT;
            diag_block(HAL_GetTick(), budget);
            diag_overhead(DWT->CYCCNT - start);
        }
#endif

		return 1;
	}

	return 0;
}

#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
#include "Soundengine/DSPAudio/UnityShape.h"
#endif

void soundengine_init()
{
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
    SVF_prepareUnity();
#endif
	mixer_init();



	// start the audio codec
//#ifndef DEBUG
	CodecInit(SYNTH_FS);
//#endif

	parameterArray_init();

#if !EURORACK_MODULE
	euklid_init();
#endif


#if OLD_LFO_ROUTING
	int i;
	for(i=0;i<6;i++)
	{
		modNode_init(&velocityModulators[i]);
	}
#endif

	//init the seq speed
#if !EURORACK_MODULE
	seq_init();
	seq_setBpm(120);
#endif
	memset(midi_MidiChannels,0,8);
//	memset(midi_NoteOverride,0,7);

	initDrumVoice();
	Snare_init();
	HiHat_init();
	Cymbal_init();

	//precalc the first dma buffer block
	soundengine_calcNextSampleBlock();

	FPU->FPDSCR |= FPU_FPDSCR_FZ_Msk ; //enable flush to zero
}

void soundengine_process()
{
#if CALC_SAMPLES_IN_INTERRUPT
	__HAL_TIM_DISABLE_IT(&htim2, TIM_IT_UPDATE);
	//HAL_TIM_Base_Stop_IT(&htim2);
#if !EURORACK_MODULE
	seq_tick();
#endif
	soundengine_calcNextSampleBlock();
	//__HAL_TIM_SetCounter(&htim2, 450);
	//HAL_TIM_Base_Start_IT(&htim2);
	__HAL_TIM_ENABLE_IT(&htim2, TIM_IT_UPDATE);
#endif
	//generate next sample if no valid sample is present
#if !CALC_SAMPLES_IN_INTERRUPT
#if 1//#ifndef DEBUG
#if !EURORACK_MODULE
	seq_tick();
#endif
		soundengine_calcNextSampleBlock();



#endif
#endif
#if !EURORACK_MODULE
		//process midi on midi port
		uart_processMidi();
#endif
		//process the sequencer
	//	seq_tick(); //moved to tim 14?
#if !EURORACK_MODULE
	usb_tick();
#endif
	//process incoming frontpanel data
		//	uart_processFront();






	preset_morph_tick();
	//preset_morph_tick();
	//preset_morph_tick();

}
