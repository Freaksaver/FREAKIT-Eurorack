/*
 * MidiVoiceControl.c
 *
 *  Created on: 03.04.2012
 *
 * Copyright (C) 2012-2026 Erica Synths
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This file is part of the LXR firmware. It is licensed under the GNU General
 * Public License version 3, with the additional permission and terms in
 * NOTICE.md. See LICENSE and NOTICE.md in the root of the repository.
 */


#if LXR_CPU_PROFILE
#include "Soundengine/DiagnosticLog.h"
#endif
#ifdef FREAKIT_DUCKING
#include "Performance/Ducking.h"
#endif
#include "Soundengine/DSPAudio/ChannelRack.h"
#include <Soundengine/TriggerProcessor.h>
#include "Soundengine/MIDI/MidiVoiceControl.h"
#include "Soundengine/DSPAudio/DrumVoice.h"
#include "Soundengine/DSPAudio/Snare.h"
#include "Soundengine/DSPAudio/HiHat.h"
#include "Soundengine/MIDI/MidiMessages.h"
#include "Soundengine/DSPAudio/CymbalVoice.h"
//#include "Soundengine/Sequencer/sequencer.h"
#include "Soundengine/MIDI/Uart.h"
#include "Soundengine/MIDI/MidiParser.h"
#include "main.h"
#include "ledHandler.h"
#include "buttonHandler.h"
//#include "LCD_driver.h"

uint8_t voiceStatus[NUM_DRUM_VOICES];

static uint8_t active_voices=0;	// which voices are currently playing a note
//----------------------------------------------------------------
static uint8_t voiceQueue[7] = { 0,0,0,0,0,0,0 };
static uint8_t voiceQueueNote[7] = { 0,0,0,0,0,0,0 };
static uint8_t voiceQueueVel[7] = { 0,0,0,0,0,0,0 };
uint8_t voiceControlStarted=0;

void voiceControl_queueTrigger(uint8_t voice, uint8_t note, uint8_t vel)
{
	if(voice<7)
	{
		voiceQueue[voice] = 1;
		voiceQueueNote[voice] = note;
		voiceQueueVel[voice] = vel;
	}
}

#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
void voiceControl_queueJack(uint8_t voice, uint8_t velocity)
{
    if (voice >= 7) return;
    voiceQueueNote[voice] = SEQ_DEFAULT_NOTE;
    voiceQueueVel[voice] = velocity;
    voiceQueue[voice] = 2;
}
#endif

void voiceControl_processQueue()
{
	if(voiceControlStarted)
	{
		for(int voice=0;voice<7;voice++)
		{

			if(voiceQueue[voice])
			{
#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
                const int fromJack = voiceQueue[voice] == 2;
#endif
				voiceQueue[voice] = 0;
#if LXR_CPU_PROFILE
                diagHits |= 1u << voice;
#endif

				#ifdef FREAKIT_DUCKING
                    duck_trigger(voice);
#endif
				//only trigger unmuted voices
				const unsigned muted = buttonHandler_getMutedVoices();
                // Ducking still sees both triggers. A muted OH cannot suppress CH.
                const int openWins = voice == 5 && voiceQueue[6] && !(muted & (1u << 6));
                if (!openWins && !(muted & (1u << voice)))
				{

#if defined(FREAKIT_EURO_STANDARD) && defined(STM32F765xx)
                    if (fromJack && voice < 5) rack_trigger_jack(voice, voiceQueueVel[voice], voiceQueueNote[voice]);
                    else
#endif
					rack_trigger(voice < 6 ? voice : 5, voice == 6, voiceQueueVel[voice], voiceQueueNote[voice]);

					// PERFORM uses the SELECT LEDs for scene and mute state.
					if (!buttonHandler_getDrumButton()
#if EURORACK_MODULE
                        && buttonHandler_getMode() != SELECT_MODE_PERF
#endif
                    )
					{
						led_pulseLed(LED_2+voice);
					}
				}
			}
		}
	}
}
//----------------------------------------------------------------
void voiceControl_start()
{
	//clear all queued notes
	for(int voice=0;voice<7;voice++)
	{
		if(voiceQueue[voice])
		{
			voiceQueue[voice] = 0;
		}
	}
	//start queue processing
	voiceControlStarted = 1;
}
//----------------------------------------------------------------
// this fn assumes a valid voice is sent
void voiceControl_noteOn(uint8_t voice, uint8_t note, uint8_t vel)
{
	voiceControl_queueTrigger(voice, note, vel);
	/*
	if(voice < 3)
		//Drum_trigger(voice, vel, note);
	else if(voice < 4)
		Snare_trigger(vel, note);
	else if(voice < 5)
		Cymbal_trigger(vel, note);
	else
		HiHat_trigger(vel,voice-5,note);
	
	//only flash LEDs when not in voice select mode (DRUM)
	if(!buttonHandler_getDrumButton())
	{
		led_pulseLed(LED_2+voice);
	}
	*/
}
//----------------------------------------------------------------
void voiceControl_noteOff(uint8_t voice)
{
#if !EURORACK_MODULE
	uint8_t midiChan; // which midi channel to send a note on
#endif

	if(voice==0xff)
	{
		active_voices = 0;
#if !EURORACK_MODULE
		seq_midiNoteOff(0xff);
#endif
		return;
	}

	//only set voice inactive and send MIDI off when voice is currently playing
	if(active_voices & (1<<voice))
	{
		active_voices &= (~(1<<voice));
#if !EURORACK_MODULE
		//send midi note off
		midiChan = midi_MidiChannels[voice];

		seq_midiNoteOff(midiChan);
#endif
	}
}
//----------------------------------------------------------------
/*
uint8_t voiceControl_isVoicePlaying(uint8_t voice)
{
	return (active_voices & (1<<voice));
}
*/
