/* GPL-3.0-only. Original preset_loadDefaultGlobals body; local buffer instead of hardware state. */
static void native_default_globals(uint8_t *globals)
{
	globals[PAR_BPM] = 120;

	globals[PAR_MIDI_CHAN_1] = 1;
	globals[PAR_MIDI_CHAN_2] = 1;
	globals[PAR_MIDI_CHAN_3] = 1;
	globals[PAR_MIDI_CHAN_4] = 1;
	globals[PAR_MIDI_CHAN_5] = 1;
	globals[PAR_MIDI_CHAN_6] = 1;
	globals[PAR_MIDI_CHAN_7] = 1;

	globals[PAR_MIDI_NOTE1] = 48;
	globals[PAR_MIDI_NOTE2] = 48;
	globals[PAR_MIDI_NOTE3] = 48;
	globals[PAR_MIDI_NOTE4] = 48;
	globals[PAR_MIDI_NOTE5] = 48;
	globals[PAR_MIDI_NOTE6] = 48;
	globals[PAR_MIDI_NOTE7] = 48;


	globals[PAR_CV_SAVE] = 0;
	globals[PAR_FOLLOW] = 0;

	globals[PAR_QUANTISATION] = 0;

	globals[PAR_SCREENSAVER_ON_OFF] = 1;

	globals[PAR_MIDI_ROUTING] = 0;
	globals[PAR_MIDI_FILT_TX] = 15;	//all
	globals[PAR_MIDI_FILT_RX] = 15; //all

	globals[PAR_PRESCALER_CLOCK_IN] = 0; //all
	globals[PAR_PRESCALER_CLOCK_OUT1] = 0; //all
	globals[PAR_PRESCALER_CLOCK_OUT2] = 0; //all
	globals[PAR_TRIG_GATE_MODE] = 0; //all

	globals[PAR_BAR_RESET_MODE] = 1; //all
	globals[PAR_MIDI_CHAN_GLOBAL] = 0; //all

	globals[PAR_PATTERN_MODE] = 1; //auto

}
