#include <stddef.h>
#include "Soundengine/DSPAudio/DrumVoice.h"

/* Firmware ABI of the voice array in DTCM. */
_Static_assert(sizeof(DrumVoice) == 696, "DrumVoice size changed");
_Static_assert(offsetof(DrumVoice, distortion) == 520, "DrumVoice envelope layout changed");
_Static_assert(offsetof(DrumVoice, combinedVolume) == 644, "DrumVoice mixer layout changed");

/* GNU ld uses input section numbers when ordering Cortex-M7 branch veneers.
   Preserve the two removed function sections without emitting any bytes. */
__asm__(".pushsection .text.layout_voice,\"ax\",%progbits\n.popsection\n"
        ".pushsection .text.layout_gain,\"ax\",%progbits\n.popsection");
