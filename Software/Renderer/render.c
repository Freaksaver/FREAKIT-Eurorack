/* Minimal offline host, GPL-3.0-only. DSP is linked from the untouched firmware. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "Soundengine/DSPAudio/DrumVoice.h"
#include "Soundengine/DSPAudio/Snare.h"
#include "Soundengine/DSPAudio/CymbalVoice.h"
#include "Soundengine/DSPAudio/HiHat.h"
#include "Soundengine/MIDI/valueShaper.h"
#include "Preset/InitKit.h"
#include "Parameters.h"
#include <string.h>
#include "Soundengine/FxBus.h"
#ifndef LXR_HOST_INSTANCES
FxBus fxBus;
#else
uint32_t *lxr_host_random(void);
#endif
RNG_HandleTypeDef hrng;
uint32_t HAL_RNG_GetRandomNumber(RNG_HandleTypeDef *h) {
#ifdef LXR_HOST_INSTANCES
 uint32_t *state = lxr_host_random();
#else
 static uint32_t seed = 1;
 uint32_t *state = &seed;
#endif
 (void)h;
 uint32_t seedValue = *state;
 seedValue ^= seedValue << 13;
 seedValue ^= seedValue >> 17;
 seedValue ^= seedValue << 5;
 return *state = seedValue;
}
static unsigned p(unsigned i) { return i+8 < INIT_KIT_SIZE ? initKit[i+8] : 0; }
static void defaults(void) {
 initDrumVoice();
 DrumVoice *v=&voiceArray[0];
 v->osc.waveform=p(PAR_OSC_WAVE_DRUM1);
 v->modOsc.waveform=p(PAR_MOD_WAVE_DRUM1);
 v->osc.midiFreq=(p(PAR_COARSE1)<<8)|p(PAR_FINE1);
 v->modOsc.midiFreq=(p(PAR_FM_FREQ1)<<8)|64;
 slopeEg2_setAttack(&v->oscVolEg,p(PAR_VELOA1),AMP_EG_SYNC);
 slopeEg2_setDecay(&v->oscVolEg,p(PAR_VELOD1),AMP_EG_SYNC);
 slopeEg2_setSlope(&v->oscVolEg,p(PAR_VOL_SLOPE1));
 DecayEg_setDecay(&v->oscPitchEg,p(PAR_MOD_EG1));
 DecayEg_setSlope(&v->oscPitchEg,p(PAR_PITCH_SLOPE1));
 float a=p(PAR_MODAMNT1)/127.f; v->egPitchModAmount=a*a*PITCH_AMOUNT_FACTOR;
 v->fmModAmount=p(PAR_FMAMNT1)/127.f;
 v->vol=p(PAR_VOL1)/127.f; v->pan=p(PAR_PAN1);
 v->mixOscs=p(PAR_MIX_MOD_1); v->volumeMod=p(PAR_VOLUME_MOD_ON_OFF1);
 v->pwm=p(PAR_PWM_1)/127.f;
 v->filterType=p(PAR_FILTER_TYPE_1)+1;
 SVF_directSetFilterValue(&v->filter,valueShaperF2F(p(PAR_FILTER_FREQ_1)/127.f,FILTER_SHAPER));
 SVF_setReso(&v->filter,p(PAR_RESO_1)/127.f);
 setDistortionShape(&v->distortion,p(PAR_DRIVE1)/127.f);
 SVF_setDrive(&v->filter,p(PAR_FILTER_DRIVE_1)/127.f);
 transient_setWaveform(&v->transGen,p(PAR_TRANS1_WAVE));
 v->transGen.volume=p(PAR_TRANS1_VOL)/127.f;
 v->transGen.pitch=0.25f+p(PAR_TRANS1_FREQ)/33.9f;
 Snare_init(); Cymbal_init(); HiHat_init();
 {
 DrumVoice *v=&voiceArray[1];
 v->osc.waveform=p(PAR_OSC_WAVE_DRUM2);
 v->modOsc.waveform=p(PAR_MOD_WAVE_DRUM2);
 v->osc.midiFreq=(p(PAR_COARSE2)<<8)|p(PAR_FINE2);
 v->modOsc.midiFreq=(p(PAR_FM_FREQ2)<<8)|64;
 slopeEg2_setAttack(&v->oscVolEg,p(PAR_VELOA2),AMP_EG_SYNC);
 slopeEg2_setDecay(&v->oscVolEg,p(PAR_VELOD2),AMP_EG_SYNC);
 slopeEg2_setSlope(&v->oscVolEg,p(PAR_VOL_SLOPE2));
 DecayEg_setDecay(&v->oscPitchEg,p(PAR_MOD_EG2));
 DecayEg_setSlope(&v->oscPitchEg,p(PAR_PITCH_SLOPE2));
 float a=p(PAR_MODAMNT2)/127.f; v->egPitchModAmount=a*a*PITCH_AMOUNT_FACTOR;
 v->fmModAmount=p(PAR_FMAMNT2)/127.f;
 v->vol=p(PAR_VOL2)/127.f; v->pan=p(PAR_PAN2);
 v->mixOscs=p(PAR_MIX_MOD_2); v->volumeMod=p(PAR_VOLUME_MOD_ON_OFF2);
 v->pwm=p(PAR_PWM_2)/127.f;
 v->filterType=p(PAR_FILTER_TYPE_2)+1;
 SVF_directSetFilterValue(&v->filter,valueShaperF2F(p(PAR_FILTER_FREQ_2)/127.f,FILTER_SHAPER));
 SVF_setReso(&v->filter,p(PAR_RESO_2)/127.f);
 setDistortionShape(&v->distortion,p(PAR_DRIVE2)/127.f);
 SVF_setDrive(&v->filter,p(PAR_FILTER_DRIVE_2)/127.f);
 transient_setWaveform(&v->transGen,p(PAR_TRANS2_WAVE));
 v->transGen.volume=p(PAR_TRANS2_VOL)/127.f;
 v->transGen.pitch=0.25f+p(PAR_TRANS2_FREQ)/33.9f;
 }
 {
 DrumVoice *v=&voiceArray[2];
 v->osc.waveform=p(PAR_OSC_WAVE_DRUM3);
 v->modOsc.waveform=p(PAR_MOD_WAVE_DRUM3);
 v->osc.midiFreq=(p(PAR_COARSE3)<<8)|p(PAR_FINE3);
 v->modOsc.midiFreq=(p(PAR_FM_FREQ3)<<8)|64;
 slopeEg2_setAttack(&v->oscVolEg,p(PAR_VELOA3),AMP_EG_SYNC);
 slopeEg2_setDecay(&v->oscVolEg,p(PAR_VELOD3),AMP_EG_SYNC);
 slopeEg2_setSlope(&v->oscVolEg,p(PAR_VOL_SLOPE3));
 DecayEg_setDecay(&v->oscPitchEg,p(PAR_MOD_EG3));
 DecayEg_setSlope(&v->oscPitchEg,p(PAR_PITCH_SLOPE3));
 float a=p(PAR_MODAMNT3)/127.f; v->egPitchModAmount=a*a*PITCH_AMOUNT_FACTOR;
 v->fmModAmount=p(PAR_FMAMNT3)/127.f;
 v->vol=p(PAR_VOL3)/127.f; v->pan=p(PAR_PAN3);
 v->mixOscs=p(PAR_MIX_MOD_3); v->volumeMod=p(PAR_VOLUME_MOD_ON_OFF3);
 v->pwm=p(PAR_PWM_3)/127.f;
 v->filterType=p(PAR_FILTER_TYPE_3)+1;
 SVF_directSetFilterValue(&v->filter,valueShaperF2F(p(PAR_FILTER_FREQ_3)/127.f,FILTER_SHAPER));
 SVF_setReso(&v->filter,p(PAR_RESO_3)/127.f);
 setDistortionShape(&v->distortion,p(PAR_DRIVE3)/127.f);
 SVF_setDrive(&v->filter,p(PAR_FILTER_DRIVE_3)/127.f);
 transient_setWaveform(&v->transGen,p(PAR_TRANS3_WAVE));
 v->transGen.volume=p(PAR_TRANS3_VOL)/127.f;
 v->transGen.pitch=0.25f+p(PAR_TRANS3_FREQ)/33.9f;
 }
 {
 __typeof__(snareVoice) *v=&snareVoice;
 v->osc.waveform=p(PAR_OSC_WAVE_SNARE);
 v->osc.midiFreq=(p(PAR_COARSE4)<<8)|p(PAR_FINE4);
 v->vol=p(PAR_VOL4)/127.f; v->pan=p(PAR_PAN4);
 slopeEg2_setAttack(&v->oscVolEg,p(PAR_VELOA4),0);
 slopeEg2_setSlope(&v->oscVolEg,p(PAR_VOL_SLOPE4));
 v->filterType=p(PAR_FILTER_TYPE_4)+1;
 SVF_directSetFilterValue(&v->filter,valueShaperF2F(p(PAR_FILTER_FREQ_4)/127.f,FILTER_SHAPER));
 SVF_setReso(&v->filter,p(PAR_RESO_4)/127.f);
 SVF_setDrive(&v->filter,p(PAR_FILTER_DRIVE_4)/127.f);
 setDistortionShape(&v->distortion,p(PAR_SNARE_DISTORTION)/127.f);
 v->volumeMod=p(PAR_VOLUME_MOD_ON_OFF4); v->pwm=p(PAR_PWM_4)/127.f;
 transient_setWaveform(&v->transGen,p(PAR_TRANS4_WAVE));
 v->transGen.volume=p(PAR_TRANS4_VOL)/127.f; v->transGen.pitch=0.25f+p(PAR_TRANS4_FREQ)/33.9f;
 slopeEg2_setDecay(&v->oscVolEg,p(PAR_VELOD4),0); v->oscVolEg.repeat=p(PAR_REPEAT4);
 v->noiseOsc.freq=p(PAR_NOISE_FREQ1)/127.f*22000; v->mix=p(PAR_MIX1)/127.f;
 DecayEg_setDecay(&v->oscPitchEg,p(PAR_MOD_EG4)); DecayEg_setSlope(&v->oscPitchEg,p(PAR_PITCH_SLOPE4));
 float a=p(PAR_MODAMNT4)/127.f; v->egPitchModAmount=a*a*PITCH_AMOUNT_FACTOR;
 }
 {
 __typeof__(cymbalVoice) *v=&cymbalVoice;
 v->osc.waveform=p(PAR_WAVE1_CYM);
 v->osc.midiFreq=(p(PAR_COARSE5)<<8)|p(PAR_FINE5);
 v->vol=p(PAR_VOL5)/127.f; v->pan=p(PAR_PAN5);
 slopeEg2_setAttack(&v->oscVolEg,p(PAR_VELOA5),0);
 slopeEg2_setSlope(&v->oscVolEg,p(PAR_VOL_SLOPE5));
 v->filterType=p(PAR_FILTER_TYPE_5)+1;
 SVF_directSetFilterValue(&v->filter,valueShaperF2F(p(PAR_FILTER_FREQ_5)/127.f,FILTER_SHAPER));
 SVF_setReso(&v->filter,p(PAR_RESO_5)/127.f);
 SVF_setDrive(&v->filter,p(PAR_FILTER_DRIVE_5)/127.f);
 setDistortionShape(&v->distortion,p(PAR_CYMBAL_DISTORTION)/127.f);
 v->volumeMod=p(PAR_VOLUME_MOD_ON_OFF5); v->pwm=p(PAR_PWM_5)/127.f;
 transient_setWaveform(&v->transGen,p(PAR_TRANS5_WAVE));
 v->transGen.volume=p(PAR_TRANS5_VOL)/127.f; v->transGen.pitch=0.25f+p(PAR_TRANS5_FREQ)/33.9f;
 slopeEg2_setDecay(&v->oscVolEg,p(PAR_VELOD5),0); v->oscVolEg.repeat=p(PAR_REPEAT5);
 v->modOsc.waveform=p(PAR_WAVE2_CYM); v->modOsc2.waveform=p(PAR_WAVE3_CYM);
 v->modOsc.midiFreq=(p(PAR_MOD_OSC_F1_CYM)<<8)|64; v->modOsc2.midiFreq=(p(PAR_MOD_OSC_F2_CYM)<<8)|64;
 v->fmModAmount1=p(PAR_MOD_OSC_GAIN1_CYM)/127.f; v->fmModAmount2=p(PAR_MOD_OSC_GAIN2_CYM)/127.f;
 }
 {
 __typeof__(hatVoice) *v=&hatVoice;
 v->osc.waveform=p(PAR_WAVE1_HH);
 v->osc.midiFreq=(p(PAR_COARSE6)<<8)|p(PAR_FINE6);
 v->vol=p(PAR_VOL6)/127.f; v->pan=p(PAR_PAN6);
 slopeEg2_setAttack(&v->oscVolEg,p(PAR_VELOA6),0);
 slopeEg2_setSlope(&v->oscVolEg,p(PAR_VOL_SLOPE6));
 v->filterType=p(PAR_FILTER_TYPE_6)+1;
 SVF_directSetFilterValue(&v->filter,valueShaperF2F(p(PAR_FILTER_FREQ_6)/127.f,FILTER_SHAPER));
 SVF_setReso(&v->filter,p(PAR_RESO_6)/127.f);
 SVF_setDrive(&v->filter,p(PAR_FILTER_DRIVE_6)/127.f);
 setDistortionShape(&v->distortion,p(PAR_HAT_DISTORTION)/127.f);
 v->volumeMod=p(PAR_VOLUME_MOD_ON_OFF6); v->pwm=p(PAR_PWM_6)/127.f;
 transient_setWaveform(&v->transGen,p(PAR_TRANS6_WAVE));
 v->transGen.volume=p(PAR_TRANS6_VOL)/127.f; v->transGen.pitch=0.25f+p(PAR_TRANS6_FREQ)/33.9f;
 v->modOsc.waveform=p(PAR_WAVE2_HH); v->modOsc2.waveform=p(PAR_WAVE3_HH);
 v->modOsc.midiFreq=(p(PAR_MOD_OSC_F1)<<8)|64; v->modOsc2.midiFreq=(p(PAR_MOD_OSC_F2)<<8)|64;
 v->fmModAmount1=p(PAR_MOD_OSC_GAIN1)/127.f; v->fmModAmount2=p(PAR_MOD_OSC_GAIN2)/127.f;
 v->decayClosed=slopeEg2_calcDecay(p(PAR_VELOD6_CLOSED)); v->decayOpen=slopeEg2_calcDecay(p(PAR_VELOD6_OPEN));
 }

}
static void trigger(unsigned v) {
 if(v<3)Drum_trigger(v,127,60); else if(v==3)Snare_trigger(127,60);
 else if(v==4)Cymbal_trigger(127,60); else HiHat_trigger(127,0,60);
}
static void render_block(unsigned v,int16_t *buf) {
 if(v<3){calcDrumVoiceAsync(v);calcDrumVoiceSyncBlock(v,buf,OUTPUT_DMA_SIZE);}
 else if(v==3){Snare_calcAsync();Snare_calcSyncBlock(buf,OUTPUT_DMA_SIZE);}
 else if(v==4){Cymbal_calcAsync();Cymbal_calcSyncBlock(buf,OUTPUT_DMA_SIZE);}
 else {HiHat_calcAsync();HiHat_calcSyncBlock(buf,OUTPUT_DMA_SIZE);}
}
static void u16(FILE*f,unsigned v){fputc(v&255,f);fputc((v>>8)&255,f);}
static void u32(FILE*f,unsigned v){u16(f,v);u16(f,v>>16);}
int main(int argc,char**argv){
 const char *names[]={"bd","drum2","drum3","snare","cymbal","hihat","demo"};
 unsigned selected=0; const char *out="bass-drum-140bpm.wav";
 if(argc==4 && !strcmp(argv[1],"--voice")){
  for(selected=0;selected<7 && strcmp(argv[2],names[selected]);selected++);
  if(selected==7){fprintf(stderr,"Unknown voice\n");return 1;} out=argv[3];
 } else if(argc==2)out=argv[1];
 else if(argc!=1){fprintf(stderr,"Usage: %s [--voice bd|drum2|drum3|snare|cymbal|hihat|demo] output.wav\n",argv[0]);return 1;}
 const unsigned rate=44140,frames=(selected==6?6:3)*rate; int16_t *audio=calloc(frames,sizeof(*audio));
 if(!audio)return 1; defaults(); unsigned next=0,beat=0,nonzero=0,peak=0; double energy=0;
 /* Keep firmware block cadence; triggers are quantized to the next block. */
 for(unsigned n=0;n<frames;n+=OUTPUT_DMA_SIZE){
  if(n>=next){trigger(selected==6?beat%6:selected);next=(unsigned)llround(++beat*rate*60.0/140);}
  int16_t block[OUTPUT_DMA_SIZE]={0};
  if(selected<6)render_block(selected,block);
  else {int32_t mix[OUTPUT_DMA_SIZE]={0};
   for(unsigned v=0;v<6;v++){int16_t part[OUTPUT_DMA_SIZE]={0};render_block(v,part);for(unsigned j=0;j<OUTPUT_DMA_SIZE;j++)mix[j]+=part[j];}
   /* Fixed headroom for a sum of six voices, without clipping. */
   for(unsigned j=0;j<OUTPUT_DMA_SIZE;j++)block[j]=mix[j]/6;
  }
  unsigned count=frames-n; if(count>OUTPUT_DMA_SIZE)count=OUTPUT_DMA_SIZE;
  for(unsigned j=0;j<count;j++)audio[n+j]=block[j];
 }
 for(unsigned i=0;i<frames;i++){int v=audio[i];nonzero+=v!=0;if(abs(v)>peak)peak=abs(v);energy+=(double)v*v;}
 printf("frames=%u duration=%us rate=%u hits=%u nonzero=%u peak=%u rms=%.2f\n",frames,frames/rate,rate,beat,nonzero,peak,sqrt(energy/frames));
 if(!nonzero||!peak){free(audio);return 2;}
 FILE*f=fopen(out,"wb");if(!f){perror("WAV");free(audio);return 1;}
 fwrite("RIFF",1,4,f);u32(f,36+frames*2);fwrite("WAVEfmt ",1,8,f);u32(f,16);u16(f,1);u16(f,1);u32(f,rate);u32(f,rate*2);u16(f,2);u16(f,16);fwrite("data",1,4,f);u32(f,frames*2);
 for(unsigned i=0;i<frames;i++)u16(f,(uint16_t)audio[i]);
 int failed=ferror(f);if(fclose(f))failed=1;free(audio);return failed?1:0;
}
