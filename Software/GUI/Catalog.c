/* GPL-3.0-only. Firmware menu metadata, not a separate parameter model. */
#include "Bridge.h"
#include "Soundengine/FxBus.h"
#include "Soundengine/DSPAudio/mixer.h"
#include "menu/menu.h"
#include "menu/MenuText.h"
#include "ParameterTypes.inc"
#include "VoiceControls.inc"
#include "menu/CcNr2Text.h"
#include <stdio.h>
static int at(int voice, int index) {
 if (voice < 0 || voice >= 6 || index < 0) return -1;
 for (unsigned i = 0; i < sizeof(controls) / sizeof(*controls); ++i)
  if (controls[i].voice == voice && !index--) return i;
 return -1;
}
int lxr_mac_count(int voice) {
 int count = 0;
 for (unsigned i = 0; i < sizeof(controls) / sizeof(*controls); ++i)
  count += controls[i].voice == voice;
 return count;
}
int lxr_mac_parameter(int voice,int index){int i=at(voice,index);return i<0?-1:controls[i].id;}
const char *lxr_mac_label(int voice,int index){int i=at(voice,index);return i<0?"":controls[i].label;}
int lxr_mac_section(int voice,int index){int i=at(voice,index);return i<0?0:controls[i].section;}

static const struct { int first; const char *label; } lfoControls[LXR_LFO_CONTROL_COUNT] = {
 [LXR_LFO_FREQUENCY] = {PAR_FREQ_LFO1, "Frequency"},
 [LXR_LFO_WAVEFORM] = {PAR_WAVE_LFO1, "Waveform"},
 [LXR_LFO_PHASE_OFFSET] = {PAR_OFFSET_LFO1, "Phase Offset"},
 [LXR_LFO_RETRIGGER] = {PAR_RETRIGGER_LFO1, "Retrigger"},
};
int lxr_mac_lfo_parameter(int lfo, LxrLFOControl control) {
 return lfo >= 0 && lfo < 6 && (unsigned)control < LXR_LFO_CONTROL_COUNT
    ? lfoControls[control].first + lfo : -1;
}
const char *lxr_mac_lfo_label(LxrLFOControl control) {
 return (unsigned)control < LXR_LFO_CONTROL_COUNT ? lfoControls[control].label : "";
}

int lxr_mac_scene_amount_parameter(int channel, LxrSceneAmountControl control) {
 if (channel < 0 || channel >= 6) return -1;
 return (control == LXR_SCENE_LFO_AMOUNT ? PAR_AMOUNT_LFO1 : PAR_VELO_MOD_AMT_1) + channel;
}

/* Kit files store the firmware's raw modTargets index, including duplicates. */
int lxr_mac_destination(int value){return value>=0&&value<getNumModTargets()?modTargets[value].param:PAR_NONE;}
int lxr_mac_destination_index(int raw){return raw>=0&&raw<getNumModTargets()?raw:0;}
const char *lxr_mac_option(int parameter,int value) {
 if(parameter<0||parameter>=NUM_PARAMS||value<0)return 0;
 if(parameter>=PAR_FX_A_BYPASS && parameter<=PAR_FX_C_BYPASS) return value<2?(value?"On":"Off"):0;
 if(parameter>=PAR_CV_SRC_1 && parameter<=PAR_CV_SRC_18)return value<cvSrcNames[0][0]?cvSrcNames[value+1]:0;
 int type=parameter_dtypes[FxKit_originalId(parameter)];
 if((type&255)==DTYPE_ON_OFF || (type&255)==DTYPE_0b1)return value<2?(value?"On":"Off"):0;
 if((type&255)!=DTYPE_MENU)return 0;
 #define OPTIONS(ID,ARRAY) case ID:return value<(unsigned char)ARRAY[0][0]?ARRAY[value+1]:0;
 switch(type>>8){
 case MENU_FX: {
  const FxModule *module = FxBus_module(value);
  return module ? module->name : NULL;
 }
 OPTIONS(MENU_DIST,distNames)
 OPTIONS(MENU_RATIO,ratioNames)
 OPTIONS(MENU_DELAY,delayNames)
 OPTIONS(MENU_AUDIO_OUT_FX,outputNamesFx)
 OPTIONS(MENU_WAVEFORM,waveformNames)
 OPTIONS(MENU_FILTER,filterTypes)
 OPTIONS(MENU_AUDIO_OUT,outputNames)
 OPTIONS(MENU_TRANS,transientNames)
 OPTIONS(MENU_LFO_WAVES,lfoWaveNames)
 OPTIONS(MENU_RETRIGGER,retriggerNames)
 OPTIONS(MENU_MIX_FM,mixFmNames)
 default:return 0;
 }
}
int lxr_mac_max(int parameter) {
 if(parameter<0||parameter>=NUM_PARAMS)return 0;
 if (duck_depth_parameter(parameter) || MasterFxKit_is_fixed(parameter)) return 100;
 if (parameter == PAR_FX_B_MIX || parameter == PAR_FX_C_MIX) return 100;
 if (FilterEnvKit_control(parameter)) return FilterEnvKit_max(parameter);
 if (PerformanceFxKit_control(parameter)) return PerformanceFxKit_max(parameter);
 if (parameter >= PAR_MASTER_FX_VALUE && parameter < PAR_DUCK_TAG) return LXR_MASTER_AMOUNT_MAX;
 if (parameter >= PAR_CV_DEST_1 && parameter <= PAR_CV_DEST_18) return getNumModTargets() - 1;
 if (lxr_mac_matrix_slot(parameter) >= 0) return MATRIX_LIMIT - 1;
 if ((parameter >= PAR_SEND_A && parameter <= PAR_FX_A_RETURN) ||
     (parameter >= PAR_SEND_C && parameter < PAR_FX_C_TYPE)) return 100;
 if(parameter>=PAR_CV_MOD_AMT_1 && parameter<=PAR_CV_MOD_AMT_18)return 100;
 if(lxr_mac_option(parameter,0)){int n=0;while(lxr_mac_option(parameter,n))n++;return n-1;}
 switch(parameter_dtypes[FxKit_originalId(parameter)]&255){
 case DTYPE_0B15:return 15;case DTYPE_1B16:return 16;case DTYPE_0B100:return 100;default:return 127;
 }
}

/* Master sound fields saved in the same original kit parameter array. */
static const struct {int id;const char *label;} master[]={
 {PAR_VOICE_DECIMATION_ALL,"Master sample rate"},
 {PAR_FX_TYPE,"FX A type"},{PAR_FX_ROUTING,"FX A output"},{PAR_FX_DRY_WET,"Dry/Wet"},
 {PAR_FX_DIST_TYPE,"Distortion type"},{PAR_FX_P1,"Param 1"},{PAR_FX_P2,"Param 2"},
 {PAR_FX_P3,"Param 3"},{PAR_FX_P4,"Param 4"},{PAR_FX_RATIO,"Ratio"},
 {PAR_FX_WAVE,"Ring waveform"},{PAR_FX_DELAY_TYPE,"Delay type"},
 {PAR_FX_A_RETURN,"Return A"},
 {PAR_FX_B_TYPE,"FX B type"},{PAR_FX_B_ROUTING,"FX B output"},{PAR_FX_B_RETURN,"Return B"},
 {PAR_FX_B_DIST_TYPE,"Distortion type"},{PAR_FX_B_P1,"Param 1"},{PAR_FX_B_P2,"Param 2"},
 {PAR_FX_B_P3,"Param 3"},{PAR_FX_B_P4,"Param 4"},{PAR_FX_B_RATIO,"Ratio"},
 {PAR_FX_B_WAVE,"Ring waveform"},{PAR_FX_B_DELAY_TYPE,"Delay type"},
 {PAR_FX_C_TYPE,"FX C type"},{PAR_FX_C_ROUTING,"FX C output"},{PAR_FX_C_RETURN,"Return C"},
 {PAR_FX_C_TYPE + (PAR_FX_B_DIST_TYPE - PAR_FX_B_TYPE),"Distortion type"},
 {PAR_FX_C_TYPE + (PAR_FX_B_P1 - PAR_FX_B_TYPE),"Param 1"},
 {PAR_FX_C_TYPE + (PAR_FX_B_P2 - PAR_FX_B_TYPE),"Param 2"},
 {PAR_FX_C_TYPE + (PAR_FX_B_P3 - PAR_FX_B_TYPE),"Param 3"},
 {PAR_FX_C_TYPE + (PAR_FX_B_P4 - PAR_FX_B_TYPE),"Param 4"},
 {PAR_FX_C_TYPE + (PAR_FX_B_RATIO - PAR_FX_B_TYPE),"Ratio"},
 {PAR_FX_C_TYPE + (PAR_FX_B_WAVE - PAR_FX_B_TYPE),"Ring waveform"},
 {PAR_FX_C_TYPE + (PAR_FX_B_DELAY_TYPE - PAR_FX_B_TYPE),"Delay type"},
 {PAR_FX_B_MIX,"Dry/Wet"},{PAR_FX_C_MIX,"Dry/Wet"},
 {PAR_FX_A_BYPASS,"Bypass"},{PAR_FX_B_BYPASS,"Bypass"},{PAR_FX_C_BYPASS,"Bypass"}
};
int lxr_mac_master_count(void){return sizeof(master)/sizeof(*master);}
int lxr_mac_master_parameter(int index){return index>=0&&index<lxr_mac_master_count()?master[index].id:-1;}
const char *lxr_mac_master_label(int index){return index>=0&&index<lxr_mac_master_count()?master[index].label:"";}

int lxr_mac_send_parameter(int bus, int channel) {
 static const int sends[] = { PAR_SEND_A, PAR_SEND_B, PAR_SEND_C };
 _Static_assert(sizeof(sends)/sizeof(*sends) == LXR_LIBRARY_SENDS, "Eurorack Send FX map");
 return bus >= 0 && bus < LXR_LIBRARY_SENDS && channel >= 0 && channel < LXR_LIBRARY_VOICES ? sends[bus] + channel : -1;
}

int lxr_mac_fx_control_id(int bus, int type, int index)
{
 const FxModule *module = FxBus_module(type);
 if (!module || index < 0 || index >= FX_MODULE_MAX_CONTROLS) return PAR_NONE;
 return FxKit_busId(bus, module->controls[index].id);
}

const char *lxr_mac_fx_control_label(int type, int index)
{
 const FxModule *module = FxBus_module(type);
 return module && index >= 0 && index < FX_MODULE_MAX_CONTROLS ? module->controls[index].label : NULL;
}

const char *lxr_mac_fx_module_id(int type)
{
 const FxModule *module = type >= 0 ? FxBus_module(type) : NULL;
 return module ? module->id : NULL;
}

int lxr_mac_fx_module_version(int type)
{
 const FxModule *module = type >= 0 ? FxBus_module(type) : NULL;
 return module ? module->version : 0;
}

int lxr_mac_output_parameter(int channel)
{
 return channel >= 0 && channel < 6 ? PAR_AUDIO_OUT1 + channel : -1;
}

int lxr_mac_is_direct_output(int value, int bus)
{
 return bus >= 0 && bus < LXR_LIBRARY_SENDS && value == MIXER_ROUTING_FX_BUS + bus;
}

int lxr_mac_fx_header(int bus, LxrFxControl control)
{
 if (bus < 0 || bus >= 3) return PAR_NONE;
 switch (control) {
 case LXR_FX_TYPE: return FxKit_busId(bus, PAR_FX_TYPE);
 case LXR_FX_OUTPUT: return FxKit_busId(bus, PAR_FX_ROUTING);
 case LXR_FX_RETURN: return bus ? FxKit_busId(bus, PAR_FX_DRY_WET) : PAR_FX_A_RETURN;
 case LXR_FX_MIX: return FxKit_mixId(bus);
 case LXR_FX_BYPASS: return PAR_FX_A_BYPASS + bus;
 default: return PAR_NONE;
 }
}
