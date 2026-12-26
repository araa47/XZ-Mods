/* SPDX-License-Identifier: MIT */
#ifndef XZ_LANE_AXIS_H
#define XZ_LANE_AXIS_H
#include <stdint.h>
/* CLASSIC's DECK 3/4 lanes on the time axis of stock's own lanes beside them.

   Stock (firmware 1.26, PlayInfoDataUpdate 0xf1bd0, ui_Playmode_Wave_ST_Init 0x1fad48) gives each native deck its own
   column scale. The active deck's column is the zoom, a fixed length of track. While both decks play at the same BPM
   the other deck's is the zoom times active BPM as analysed / its own BPM as analysed, which is its speed / the active
   deck's speed: a column is then the same real time on both, and beats that sound together stand together. Stock
   leaves the zoom alone when that ratio is outside 0.5 to 2.

   A software lane does the same against one native deck: that deck's column times lane speed / its speed. The lanes
   shared one native deck's column as it was until 2026-12-27, so a lane was right only at that deck's own TEMPO. */
#define XZ_LANE_AXIS_ZOOM_US 6667u /* one PWV7 sample a column: the stock zoom, before a native lane was seen */
struct xz_lane_native {
 uint32_t column_us;      /* track time a column of this deck's lane showed this frame; 0: it drew none */
 int known;               /* the two below were read */
 int32_t bpm_x100,tempo_x100;
};
static inline uint32_t xz_lane_axis_scaled(uint32_t column_us,int32_t lane_tempo_x100,int32_t native_tempo_x100){
 int64_t lane=10000+(int64_t)lane_tempo_x100,native=10000+(int64_t)native_tempo_x100;
 if(lane<=0||native<=0||lane*2<native||lane>native*2)return column_us;
 return (uint32_t)(((int64_t)column_us*lane+native/2)/native);
}
/* The native deck a lane at bpm_x100 (0 unknown) is drawn against: the one whose BPM is nearest, since stock's two
   lanes share an axis only at one BPM; the active deck (0 or 1, -1 unknown) when both are as near, because its column
   is the zoom itself where the other's is rounded to a hundredth of a sample. -1: no native lane on screen. */
static inline int xz_lane_axis_native(const struct xz_lane_native n[2],int active,int32_t bpm_x100){
 int best=-1;int64_t best_off=0;
 for(int i=0;i<2;i++){
  int d=active==1?1-i:i;
  if(!n[d].column_us)continue;
  int64_t off=n[d].known&&n[d].bpm_x100>0&&bpm_x100>0?(int64_t)n[d].bpm_x100-bpm_x100:INT32_MAX;
  if(off<0)off=-off;
  off/=10; /* stock compares tenths of a BPM */
  if(best<0||off<best_off){best=d;best_off=off;}
 }
 return best;
}
/* Track time a column of a software lane shows. rest_us: the column of a lane at TEMPO 0 while no native lane is on
   screen (the caller keeps xz_lane_axis_rest of the last one), 0 for the stock zoom. */
static inline uint32_t xz_lane_axis_column(const struct xz_lane_native n[2],int active,uint32_t rest_us,
 int32_t bpm_x100,int32_t tempo_x100){
 int d=xz_lane_axis_native(n,active,bpm_x100);
 if(d<0)return xz_lane_axis_scaled(rest_us?rest_us:XZ_LANE_AXIS_ZOOM_US,tempo_x100,0);
 return n[d].known?xz_lane_axis_scaled(n[d].column_us,tempo_x100,n[d].tempo_x100):n[d].column_us;
}
/* How long before now a native lane's position was true, microseconds: stock reads the positions on another task and
   draws them later in its frame. engine_frames is the engine's position now (44.1 kHz), drawn_ms what the lane shows.
   0 when the two do not belong together (a seek, a load, a reverse). */
#define XZ_LANE_AXIS_LAG_MAX_US 100000
static inline uint32_t xz_lane_axis_lag_us(uint32_t engine_frames,uint32_t drawn_ms,int32_t tempo_x100){
 int64_t rate=10000+(int64_t)tempo_x100;
 int64_t behind=(int64_t)engine_frames*1000000/44100-(int64_t)drawn_ms*1000;
 if(rate<=0||behind<=0)return 0;
 behind=behind*10000/rate;
 return behind>XZ_LANE_AXIS_LAG_MAX_US?0u:(uint32_t)behind;
}
#endif
