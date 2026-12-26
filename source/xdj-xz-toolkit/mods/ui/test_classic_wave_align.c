/* SPDX-License-Identifier: MIT */
/* CLASSIC's lanes on one time axis at mixed TEMPO: the real wave transaction (native_wave_runtime.c lock and unlock
   hooks) and the real column hook (layered_wave_runtime.c) over a model of stock's own drawing, decks playing for
   seconds, and every beat tick and playhead read back from the finished surface.

   The stock model is firmware 1.26, read from the disassembly: PlayInfoDataUpdate 0xf1bd0 (each deck's column scale, a
   hundredth of a sample, tied to the other deck's only while both play at one BPM), ui_Playmode_Wave_ST_Init 0x1fad48
   (the position in whole columns), ui_PLAYMODE_Set 0x1fd130 (which samples a column covers), and Ui_CycleTask 0x196cdc,
   which reads the positions some milliseconds before gui_task draws them. */
#define _GNU_SOURCE
#include "../clock_compat.h"
static double clock_ms; /* the model's monotonic clock */
static int fake_clock(clockid_t clock,struct timespec *out){
 (void)clock;out->tv_sec=(time_t)(clock_ms/1000.);out->tv_nsec=(long)((clock_ms-(double)out->tv_sec*1000.)*1e6);return 0;
}
#define xz_clock_gettime_compat fake_clock
#include <stdint.h>
#define __builtin_return_address(depth) ((void*)(uintptr_t)0x1fd058)
#ifdef XZ_WAVE_SOURCE
#include XZ_WAVE_SOURCE /* verify_classic_wave_align.py: a source with one part of the fix taken out */
#else
#include "native_wave_runtime.c"
#endif
#undef __builtin_return_address
#undef xz_clock_gettime_compat
#include "../audio/native_reader.h"
#include "../pc_control/stems.h"
#include "../pc_control/wave.h"
#include "layered_wave_source.h"
#include "../extra_timeline_projection.h"
#include <assert.h>
#ifdef NDEBUG
#error the lanes are only checked with active assertions
#endif
#define FAIL(...) do{fprintf(stderr,"FAIL " __VA_ARGS__);fputc('\n',stderr);exit(1);}while(0)
#define GR 0x5000u
#define HW 0x6000u
#define UI 0x20000u
#define WATCHER 0x30000u
#define STAT(d) (0x40000u+(d)*0x1000u)
#define ENGINE 0x50000u
#define PLAYERS 0x51000u
#define PLAYER(d) (0x60000u+(d)*0x10000u)
#define BEATS 4000

/* ---- four decks: a beat of every deck sounds at each multiple of the beat ---- */
struct model_deck {double original_bpm,tempo,first_beat_ms;int playing;double at_zero_ms;}; /* at_zero_ms: its place at time 0; stopped, always */
static struct model_deck deck[4];
static double sound_bpm(int d){return deck[d].original_bpm*(1+deck[d].tempo/100);}
static double rate_of(int d){return 1+deck[d].tempo/100;}
/* Track position at a moment of real time. */
static double position(int d,double at){
 return deck[d].at_zero_ms+(deck[d].playing?at*rate_of(d):0);
}
static struct xz_extra_beat grid[2][BEATS];
static struct xz_extra_decks fixture;
static int left_on_3,right_on_4,layout;
static void publish(double now){
 fixture.route_up=1;fixture.left_on_3=left_on_3;fixture.right_on_4=right_on_4;
 for(int i=0;i<2;i++){
  struct xz_extra_deck *x=&fixture.deck[i];int d=2+i;
  /* The players stamp each completed USB block, here every 12 ms. */
  double stamp=floor(now/12.)*12.;
  x->known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL)|
   XZ_EXTRA_KNOWN(XZ_EXTRA_F_PLAYING)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_BPM)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TEMPO)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_GRID);
  x->loaded=1;x->playing=deck[d].playing;x->total_ms=1500000;x->elapsed_ms=(int32_t)position(d,stamp);
  x->bpm_x100=(int32_t)lround(sound_bpm(d)*100);x->tempo_x100=(int32_t)lround(deck[d].tempo*100);
  x->grid=grid[i];x->grid_count=BEATS;
  struct xz_extra_timeline *t=&x->timeline;
  t->flags=XZ_EXTRA_TIMELINE_ANCHOR|XZ_EXTRA_TIMELINE_RATE|XZ_EXTRA_TIMELINE_MOTION;
  t->source_rate=44100;t->at_ms=(uint32_t)stamp;t->moving=deck[d].playing;
  t->rate_ppm=deck[d].playing?(int32_t)lround(rate_of(d)*1e6):0;
  t->source_frame=(uint64_t)llround(position(d,stamp)*44.1);t->load_revision=1;
  if(!t->transport_generation)t->transport_generation=1;
 }
}

/* ---- stock ---- */
static uint16_t surface[536*268];
static double sampled_at;                 /* when Ui_CycleTask last read the positions */
static uint32_t shown_ms[2],scale_100[2]; /* what this frame draws: position, column scale in hundredths */
static uint32_t zoom_100=100;static int active_deck; /* 0 DECK 1, 1 DECK 2 */
static int jumped; /* the native decks went back a beat (a loop's end) after stock read them */
static void (*column_hook)(unsigned,unsigned,unsigned,unsigned,unsigned,float);
static void stock_sample(double at){
 sampled_at=at;
 for(int d=0;d<2;d++)shown_ms[d]=(uint32_t)ceil(floor(position(d,at)*44.1)/44.1);
 int bpm10[2]={(int)(sound_bpm(0)*10+.05),(int)(sound_bpm(1)*10+.05)};
 scale_100[0]=scale_100[1]=zoom_100;
 if(bpm10[0]==bpm10[1]){
  int other=1-active_deck;
  float ratio=(float)(uint32_t)lround(deck[active_deck].original_bpm*100)/(float)(uint32_t)lround(deck[other].original_bpm*100);
  if(ratio<.5f||ratio>2.f)ratio=1.f;
  scale_100[other]=(uint32_t)((double)((float)zoom_100*ratio)+.5);
 }
}
static void stock_draw(void){
 memset(surface,0,sizeof surface);
 for(int d=0;d<2;d++){
  float scale=(float)(scale_100[d]/100.);
  uint32_t head=(uint32_t)(shown_ms[d]/6.666666666666667/(double)scale);
  double period=60000./deck[d].original_bpm;
  for(uint32_t x=head<268?268-head:0;x<536;x++){
   uint32_t first=(uint32_t)((double)(scale*(float)(x+head-268))+.5),end=(uint32_t)((double)(scale*(float)(x+head-267))+.5);
   column_hook((unsigned)d,x,first,end,1,scale);
   /* A beat's mark is a flag of the sample it falls in (1/150 s, ui_com_draw 0x144c38). */
   double k=ceil((double)first/.15/period-deck[d].first_beat_ms/period);
   uint32_t beat=(uint32_t)((deck[d].first_beat_ms+k*period)*.15);
   if(k>=0&&beat>=first&&beat<end)for(unsigned r=0;r<10;r++)
    surface[((unsigned)d*136+4+r)*536+x]=surface[((unsigned)d*136+118+r)*536+x]=0xce59;
  }
  for(unsigned r=0;r<132;r++)surface[((unsigned)d*136+r)*536+268]=surface[((unsigned)d*136+r)*536+269]=0xf800;
 }
}
int xz_read_memory(uint32_t address,void *out,size_t size){
 static const unsigned char getter[16]={0x0c,0x30,0x90,0xe5,0x00,0x00,0x53,0xe3,0x03,0x00,0xa0,0x01,0x1e,0xff,0x2f,0x01};
 uint32_t v;
 if(size==64&&address==GR){
  uint32_t values[16]={0};values[0]=536|(268u<<16);values[2]=9;values[6]=0x41000000u;values[7]=HW;
  values[12]=131;values[13]=18;values[14]=667;values[15]=286;memcpy(out,values,64);return 0;
 }
 if(size==16&&address==0x249820){memcpy(out,getter,16);return 0;}
 if(size==8&&address==WATCHER+0xc){uint32_t f[2]={STAT(0),STAT(1)};memcpy(out,f,8);return 0;}
 if(size==8&&address==ENGINE+12){uint32_t r[2]={PLAYERS,PLAYERS+8};memcpy(out,r,8);return 0;}
 for(uint32_t d=0;d<2;d++){
  if(size==16&&address==STAT(d)+0x14){
   uint32_t bpm=(uint32_t)lround(sound_bpm((int)d)*100)+5,original=(uint32_t)lround(deck[d].original_bpm*100)+5;
   int16_t tempo=(int16_t)lround(deck[d].tempo*100);memset(out,0,16);
   memcpy(out,&bpm,4);memcpy((char*)out+4,&original,4);memcpy((char*)out+14,&tempo,2);return 0;
  }
  if(size==0x44&&address==PLAYER(d)+0xe64){
   /* The engine moves in blocks of 64 frames. */
   uint32_t frames=(uint32_t)((position((int)d,clock_ms)-(jumped?60000./deck[d].original_bpm:0))*44.1)/64u*64u;
   memset(out,0,size);memcpy((char*)out+0x14,&frames,4);((char*)out)[0x13]=(char)deck[d].playing;return 0;
  }
 }
 if(size!=4)return -1;
 switch(address){
 case 0x3eba54c:v=0x4d200c;break;case 0x3eba548:v=0x4d1f30;break;
 case 0x4d1f30+12:v=0x1fc2fc;break;case 0x4d1f30+16:v=0x1fdbe4;break;
 case 0x3c6fc7c:v=2;break;case 0x1b31f4c:v=1;break;case 0x1b31f88:v=GR;break;
 case 0x2205d10:v=(uint32_t)active_deck+1;break;
 case 0x1c8981c:v=UI;break;case UI+0x38:v=WATCHER;break;
 case 0x3c6fc58+12:v=shown_ms[0];break;case 0x3c6fc58+28:v=shown_ms[1];break;
 case 0x10e9688:v=ENGINE;break;case PLAYERS:v=PLAYER(0);break;case PLAYERS+4:v=PLAYER(1);break;
 default:return -1;
 }
 memcpy(out,&v,4);return 0;
}

/* ---- the rest of the runtime ---- */
static void drawn_by_stock(unsigned d,unsigned x,unsigned f,unsigned e,unsigned bg,float s){(void)d;(void)x;(void)f;(void)e;(void)bg;(void)s;}
int xz_hook_arm(uint32_t a,const unsigned char g[8],void *replacement,void **original){
 (void)g;if(a==0x1fab28){memcpy(&column_hook,&replacement,sizeof column_hook);*original=(void*)(uintptr_t)drawn_by_stock;}
 return 0;
}
void xz_log(const char *s){(void)s;}
int xz_native_raw_skin_start(int(*a)(void*,void**,int*),int(*b)(void*)){(void)a;(void)b;return 0;}
void xz_native_raw_skin_locked(void *w,void **p,int *s,uintptr_t c,int r){(void)w;(void)p;(void)s;(void)c;(void)r;}
void xz_native_raw_skin_before_unlock(void *w){(void)w;}
int xz_mods_native_style_v1(void){return 0;}
void xz_native_skin_wave_pixels(uint16_t *p,unsigned w,unsigned h,int d){(void)p;(void)w;(void)h;(void)d;}
void xz_classic_mixer_native_overview(int d,const uint16_t *p,size_t n,int x,int y){(void)d;(void)p;(void)n;(void)x;(void)y;}
int xz_deck_layout_get(void){return layout;}
void xz_deck_layout_set(int l){layout=l;}
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){(void)hold;*out=fixture;return 1;}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){(void)out;(void)hold;}
struct xz_extra_route_status xz_extra_decks_route_status(void){struct xz_extra_route_status s={0};s.state=XZ_EXTRA_ROUTE_READY;return s;}
int xz_pc_stems_native_source(unsigned p,struct xz_pc_stem_source *o){(void)p;(void)o;return 0;}
int xz_pc_wave_native_stamp(unsigned s,struct xz_pc_wave_stamp *o){(void)s;(void)o;return 0;}
int xz_pc_wave_current(unsigned p,unsigned s,uint32_t e,uint32_t r,uint32_t c){(void)p;(void)s;(void)e;(void)r;(void)c;return 0;}
int xz_pc_wave_load(unsigned p,struct xz_wave_load *o,unsigned *s,uint32_t *e,uint32_t *r){(void)p;(void)o;(void)s;(void)e;(void)r;return -1;}
void xz_pc_wave_state(void){}
int xz126_deck_source_read(xz126_read_fn r,void *c,uint32_t e,unsigned d,struct xz126_deck_source *s){(void)r;(void)c;(void)e;(void)d;(void)s;return -1;}
int xz_wave_load_three_band(const char *p,struct xz_wave_load *o){(void)p;(void)o;return -1;}
int xz_wave_load_stems(const char *p,struct xz_wave_load *o){(void)p;(void)o;return -1;}
void xz_wave_load_free(struct xz_wave_load *o){(void)o;}
uint32_t xz_wave_normalization(const uint8_t *b,uint32_t c,unsigned k){(void)b;(void)c;(void)k;return 1;}
uint32_t xz_wave_normalization_masked(const uint8_t *b,uint32_t c,unsigned k,const uint8_t *m,uint32_t n,uint32_t s){(void)b;(void)c;(void)k;(void)m;(void)n;(void)s;return 1;}
static int stock_lock_model(void *w,void **pixels,int *pitch){(void)w;*pixels=surface;*pitch=1072;return 0;}
static int stock_unlock_model(void *w){(void)w;return 0;}

/* ---- a frame, and what it shows ---- */
/* Stock starts a frame at `at`, its positions up to one 10 ms cycle old; the unlock comes when it has drawn. */
static void frame(double at,double drawing_ms){
 stock_sample(floor((at-1.3)/10.)*10.+1.3);
 clock_ms=at;publish(clock_ms);
 void *pixels=NULL;int pitch=0;
 if(lock_hook((void*)(uintptr_t)GR,&pixels,&pitch)||pixels!=surface)FAIL("the waveform lock");
 stock_draw();
 clock_ms=at+drawing_ms;
 if(unlock_hook((void*)(uintptr_t)HW))FAIL("the waveform unlock");
}
/* The lane of deck d on the finished surface: its lower tick row (clear of the deck tag), -1 when not on screen. */
static int tick_row_of(int d){
 if(layout==XZ_LAYOUT_TWO){
  int side=d&1,extra=side?right_on_4:left_on_3;
  return extra==(d>=2)?side*136+122:-1;
 }
 struct xz_four_layout g;if(!xz_four_layout_get(layout==XZ_LAYOUT_MIXER?XZ_FOUR_MIXER:XZ_FOUR_STACKED,&g))FAIL("layout");
 for(unsigned r=0;r<64;r++){unsigned s=xz_wave_lane_row(r,64);if(s>=120&&s<=126)return (int)(g.lane_y[d]+r);}
 FAIL("no tick row in a four-deck lane");
}
struct errors {double worst,sum;unsigned count;};
/* Column of the tick nearest to where a beat belongs, -1 without one within 40. */
static int tick_near(int row,double x){
 int best=-1;double off=41;
 for(int c=0;c<536;c++){
  if(surface[row*536+c]!=0xce59||c==268||c==269)continue;
  double o=fabs(c+.5-x);if(o<off){off=o;best=c;}
 }
 return best;
}
/* Every beat sounds on all decks at multiples of the beat: the same real time must be the same column. The axis is
   the active deck's: a column is zoom/150 s of its track, at its speed. With a side of 2 DECKS on DECK 3 or 4 it is
   that of the one stock lane left on screen, whose scale stock rounds. */
static void measure(struct errors e[4]){
 double beat_ms=60000./sound_bpm(0),column_ms;
 int axis=layout!=XZ_LAYOUT_TWO||left_on_3==right_on_4?active_deck:left_on_3;
 column_ms=scale_100[axis]/15./rate_of(axis);
 for(int d=0;d<4;d++){
  int row=tick_row_of(d);if(row<0)continue;
  if(surface[row*536+268]!=0xf800||surface[row*536+269]!=0xf800)FAIL("deck %d: the playhead is not at columns 268 and 269",d+1);
  unsigned seen=0;
  for(double k=ceil((sampled_at-268*column_ms)/beat_ms);;k++){
   double x=268+(k*beat_ms-sampled_at)/column_ms;
   if(x>533)break;
   if(x<3||(x>265&&x<273))continue;
   int at=tick_near(row,x);if(at<0)FAIL("deck %d: no beat tick near column %.1f",d+1,x);
   double off=at+.5-x;
   if(fabs(off)>fabs(e[d].worst))e[d].worst=off;
   e[d].sum+=off;e[d].count++;seen++;
  }
  /* No tick more than there are beats: the spacing is that of the BPM heard. */
  unsigned ticks=0;for(int c=3;c<533;c++)ticks+=surface[row*536+c]==0xce59&&(c<264||c>273);
  if(ticks>seen+2)FAIL("deck %d: %u ticks for %u beats",d+1,ticks,seen);
 }
}
static void tracks(double t1,double t2,double t3,double t4,double bpm){
 const double tempo[4]={t1,t2,t3,t4},first[4]={83,412,27,251};
 memset(&fixture,0,sizeof fixture);
 for(int d=0;d<4;d++){
  double original=bpm/(1+tempo[d]/100);
  deck[d]=(struct model_deck){original,tempo[d],first[d],1,first[d]+(40+d)*60000./original}; /* on a beat at time 0 */
 }
 for(int i=0;i<2;i++)for(int k=0;k<BEATS;k++)
  grid[i][k]=(struct xz_extra_beat){(int32_t)lround(first[2+i]+k*60000./deck[2+i].original_bpm),2,(uint16_t)lround(deck[2+i].original_bpm*100)};
}
/* Stock's own two lanes: the position in whole columns (half a pixel to the right as a rule, one and a half at most)
   and a scale rounded to a hundredth (up to 1.4 at a lane's ends). Not the mods' to change. */
#define STOCK_LIMIT 2.9
#define LANE_LIMIT 1.0 /* DECK 3 and 4: within a pixel */
#define JUMP_LIMIT 2.4 /* and in the one frame after a native deck jumped: stock's reading may be 10 ms newer or older than
                          the last measured one, 1.6 of a pixel */
static void play(const char *name,double seconds){
 struct errors e[4]={{0,0,0}},after[4]={{0,0,0}};unsigned frames=0;
 for(double at=2000;at<2000+seconds*1000;at+=32.4+(frames%7==3?16.2:0)){
  jumped=frames%11==10;frame(at,6+(jumped?frames-1:frames)%5*2.7);measure(jumped?after:e);frames++;
 }
 printf("%-44s %3u frames",name,frames);
 for(int d=0;d<4;d++)if(e[d].count)printf("  DECK %d %+5.2f px (mean %+.2f)",d+1,e[d].worst,e[d].sum/e[d].count);
 puts("");fflush(stdout);
 for(int d=0;d<4;d++)if(e[d].count&&fabs(e[d].worst)>(d<2?STOCK_LIMIT:LANE_LIMIT))
  FAIL("%s: DECK %d's beats are up to %.1f px from where they sound",name,d+1,fabs(e[d].worst));
 for(int d=2;d<4;d++)if(fabs(after[d].worst)>JUMP_LIMIT)
  FAIL("%s: DECK %d's beats are %.1f px out as a native deck jumps",name,d+1,fabs(after[d].worst));
}
/* lane_axis.h and the step back in time, at their edges. */
static void edges(void){
 struct xz_lane_native n[2]={{6667,1,13005,565},{6300,1,13005,0}};
 assert(xz_lane_axis_native(n,-1,13000)==0&&xz_lane_axis_native(n,0,13000)==0&&xz_lane_axis_native(n,1,13000)==1);
 assert(xz_lane_axis_column(n,0,0,13000,565)==6667&&xz_lane_axis_column(n,1,0,13000,0)==6300);
 n[0].bpm_x100=12800;assert(xz_lane_axis_native(n,0,13000)==1&&xz_lane_axis_native(n,0,12805)==0&&xz_lane_axis_native(n,0,0)==0);
 n[1].column_us=0;assert(xz_lane_axis_native(n,1,13000)==0);
 n[0].known=0;assert(xz_lane_axis_column(n,0,0,13000,660)==6667); /* unread: the native zoom, as before */
 n[0].column_us=0;assert(xz_lane_axis_native(n,0,13000)==-1);
 assert(xz_lane_axis_column(n,0,0,13000,1000)==7334&&xz_lane_axis_column(n,0,5000,13000,-1000)==4500);
 /* Stock's bounds: a ratio outside 0.5 to 2 leaves the column alone; a stopped or reversed rate too. */
 assert(xz_lane_axis_scaled(6667,10000,0)==13334&&xz_lane_axis_scaled(6667,10001,0)==6667&&xz_lane_axis_scaled(6667,-5001,0)==6667);
 assert(xz_lane_axis_scaled(6667,-10000,0)==6667&&xz_lane_axis_scaled(6667,0,-10000)==6667);
 assert(xz_lane_axis_lag_us(44100,980,0)==20000&&xz_lane_axis_lag_us(44100,980,10000)==10000);
 assert(!xz_lane_axis_lag_us(44100,1001,0)&&!xz_lane_axis_lag_us(44100,800,0)&&!xz_lane_axis_lag_us(44100,980,-10000));
 struct xz_extra_deck d={0};double at;
 d.known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_LOOP);
 d.timeline.flags=XZ_EXTRA_TIMELINE_ANCHOR|XZ_EXTRA_TIMELINE_RATE|XZ_EXTRA_TIMELINE_MOTION;
 d.timeline.source_rate=44100;d.timeline.source_frame=441000;d.timeline.at_ms=5000;d.timeline.moving=1;d.timeline.rate_ppm=1100000;
 assert(xz_extra_project_lagged_us(&d,5010500,20000,&at)&&fabs(at-9989)<.01);
 assert(xz_extra_project_lagged_us(&d,5010500,0,&at)&&fabs(at-10011)<.01);
 d.loop.active=1;d.loop.in_ms=10000;d.loop.out_ms=11000;assert(xz_extra_project_lagged_us(&d,5010500,20000,&at)&&at==10000);
 d.timeline.rate_ppm=-1000000;d.timeline.source_frame=44100*11-441;assert(xz_extra_project_lagged_us(&d,5000500,20000,&at)&&at==11000);
 d.timeline.moving=0;assert(xz_extra_project_lagged_us(&d,5010500,20000,&at)&&fabs(at-10990)<.01);
}
int main(void){
 edges();
 stock_lock=stock_lock_model;stock_unlock=stock_unlock_model;focus_verified=1;
 if(xz_layered_wave_start()||!column_hook)FAIL("the column hook");
 static const char *const active_name[2]={"DECK 1 active","DECK 2 active"};
 char name[96];
 for(active_deck=0;active_deck<2;active_deck++)for(int z=1;z<=2;z++){
  zoom_100=(uint32_t)z*100;
  /* The report: four decks at 130.0, TEMPO +5.65, 0, 0 and +6.60. */
  tracks(5.65,0,0,6.60,130);
  layout=XZ_LAYOUT_FOUR;left_on_3=right_on_4=0;
  snprintf(name,sizeof name,"4 DECKS, %s, zoom %d",active_name[active_deck],z);play(name,6);
  layout=XZ_LAYOUT_MIXER;snprintf(name,sizeof name,"4 DECKS mixer order, %s, zoom %d",active_name[active_deck],z);play(name,2);
  layout=XZ_LAYOUT_TWO;
  static const char *const sides[4]={"1 2","3 2","1 4","3 4"};
  for(int pair=1;pair<4;pair++){
   left_on_3=pair&1;right_on_4=pair>>1;
   snprintf(name,sizeof name,"2 DECKS %s, %s, zoom %d",sides[pair],active_name[active_deck],z);play(name,3);
  }
 }
 left_on_3=right_on_4=0;layout=XZ_LAYOUT_FOUR;zoom_100=100;active_deck=0;
 tracks(-3.2,4.1,-7.9,15.5,128);play("4 DECKS, -3.20 +4.10 -7.90 +15.50",6);
 tracks(0,0,0,0,130);play("4 DECKS, all at 0.00",3);jumped=0;
 /* DECK 3 starts to play beside running decks: its ticks only ever move left, though stock's positions are old. */
 tracks(5.65,0,0,6.60,130);deck[2].playing=0;
 int row=tick_row_of(2),before=0;
 for(int i=0;i<12;i++){
  double at=2160.5+(i-4)*32.4; /* it starts half a millisecond before the fifth frame, 9 ms after stock read its decks */
  if(i==4){deck[2].playing=1;deck[2].at_zero_ms-=(at-.5)*rate_of(2);fixture.deck[0].timeline.transport_generation++;}
  frame(at,2);
  int tick=-1;for(int c=300;c<533&&tick<0;c++)if(surface[row*536+c]==0xce59)tick=c;
  if(tick<0)FAIL("no tick right of the playhead on DECK 3");
  if(i&&tick>before&&tick-before<40)FAIL("DECK 3 steps back %d px as it starts to play",tick-before);
  before=tick;
 }
 puts("PASS CLASSIC lanes: beats that sound together stand together on four decks at mixed TEMPO, in 2 and 4 DECKS");
 return 0;
}
