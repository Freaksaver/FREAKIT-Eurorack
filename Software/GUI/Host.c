/* GPL-3.0-only. Only hardware/UI services absent from the native editor. */
#include "menu/menu.h"
#include "Soundengine/DSPAudio/modulationNode.h"
#include "Soundengine/TriggerProcessor.h"
#ifdef LXR_HOST_INSTANCES
#include "LxrHostState.h"
typedef struct {
    uint8_t v_activeParameters[NUM_PARAMS];
    uint8_t v_menu_activePage;
    uint8_t v_host_accents[6];
    uint8_t v_preset_morphValue;
} HostHostState;
LXR_HOST_STATE(HostHostState, Host, {
    .v_host_accents = {127,127,127,127,127,127},
})
LXR_HOST_ACCESSOR(LxrHost_activeParameters, activeParameters)
LXR_HOST_ACCESSOR(uint8_t, menu_activePage)
#define host_accents (hostState()->v_host_accents)
LXR_HOST_ACCESSOR(uint8_t, preset_morphValue)
void lxr_host_accent(unsigned voice, unsigned velocity) { host_accents[voice] = velocity; }
#endif

uint8_t menu_getSubPage(void){return 0;}
void menu_switchSubPage(uint8_t page,uint8_t repaint){(void)page;(void)repaint;}
void menu_debugPrint(char *text){(void)text;}
void dio_mute(uint8_t voice,uint8_t mute){(void)voice;(void)mute;}
void voiceControl_processQueue(void){}
float adc_getCvValue(uint8_t input){(void)input;return 0;}

uint8_t Trigger_getAccent(uint8_t voice){return voice<6?host_accents[voice]:0;}
/* Modulation runs in the bound audio instance. */
void preset_morph(uint8_t amount,uint8_t reset){(void)reset; *lxr_host_preset_morphValue() = amount;}
