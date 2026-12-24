#ifndef XZ_SHELL_AXIS_H
#define XZ_SHELL_AXIS_H
#include "shell_internal.h"
#include <limits.h>
/* Real-time pixels per second, scaled by each deck's playing tempo rate
   (10000 + tempo_x100), matching stock Pioneer XDJ-XZ / Rekordbox behaviour.
   One wall-clock second always spans pps pixels regardless of original BPM,
   so half-time/double-time tracks (e.g. 89 vs 178 BPM) scroll at identical
   speed and align 1:2, and pitch-fader/SYNC rate changes scale smoothly with
   zero jumps on master handover and no BPM cutoff cliffs. Jog bend and SYNC
   status flags never enter this geometry. */
struct sh_wave_axis { int pps; uint32_t rate; };
static inline int64_t sh_axis_floor(int64_t a,int64_t b){int64_t q=a/b;return q-((a%b)!=0&&a<0);}
static inline struct sh_wave_axis sh_axis(int pps,const struct xz_shell_deck *d){
 int64_t rate=sh_has(d,XZ_SHELL_F_TEMPO)?10000ll+d->tempo_x100:10000;
 return (struct sh_wave_axis){.pps=pps,.rate=rate>0?(uint32_t)rate:10000u};
}
/* Binary search over sorted beat-grid timestamps (used for ruler and cue countdown). */
static inline uint32_t sh_axis_lower(const struct xz_shell_beat *g,uint32_t n,int32_t ms){
 uint32_t lo=0,hi=n;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(g[mid].ms<ms)lo=mid+1;else hi=mid;}
 return lo;
}
static inline int64_t sh_axis_px(struct sh_wave_axis a,int32_t ms){
 if(a.pps<=0)return 0;
 int64_t den=(int64_t)(a.rate?a.rate:10000u)*1000;
 return sh_axis_floor((int64_t)ms*a.pps*10000+den/2,den);
}
/* Fractional native frame coordinates without overflowing at the signed-ms
   limits. Integer-ms inputs retain exactly the existing pixel rounding. */
static inline int64_t sh_axis_ratio_us(int64_t us,int64_t mul,int64_t den){
 int64_t whole=sh_axis_floor(us,1000),fraction=us-whole*1000;
 int64_t product=whole*mul,q=sh_axis_floor(product,den),r=product-q*den;
 return q+sh_axis_floor(r*1000+fraction*mul+den*500,den*1000);
}
static inline int64_t sh_axis_px_us(struct sh_wave_axis a,int64_t us){
 if(a.pps<=0)return 0;
 return sh_axis_ratio_us(us,(int64_t)a.pps*10000,(int64_t)(a.rate?a.rate:10000u)*1000);
}
static inline int32_t sh_axis_ms(struct sh_wave_axis a,int64_t px){
 if(a.pps<=0)return 0;
 if(px<=sh_axis_px(a,INT32_MIN))return INT32_MIN;
 if(px>=sh_axis_px(a,INT32_MAX))return INT32_MAX;
 int64_t rate=(int64_t)(a.rate?a.rate:10000u);
 int64_t value=sh_axis_floor(px*1000*rate,(int64_t)a.pps*10000);
 return value<INT32_MIN?INT32_MIN:value>INT32_MAX?INT32_MAX:(int32_t)value;
}
void sh_deck_lane_axis(struct xz_canvas,struct xz_shell_rect,int amp,const struct xz_shell *,const struct xz_shell_model *,const struct xz_shell_deck *,int64_t first_px,struct sh_wave_axis);
#endif
