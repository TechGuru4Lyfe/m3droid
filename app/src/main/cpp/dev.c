#define _GNU_SOURCE
/* Goldfish board devices */
#include "m3.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif
M3Config cfg;
void (*m3_on_modem)(const char*);
void m3_log(const char*f,...){ va_list a; va_start(a,f);
#ifdef __ANDROID__
    __android_log_vprint(ANDROID_LOG_INFO,"m3droid",f,a);
#else
    vfprintf(stderr,f,a); fputc('\n',stderr);
#endif
    va_end(a); }
u64 now_ns(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000000000ull+t.tv_nsec; }
static u64 t0; static u64 guest_ns(void){ return now_ns()-t0; }

/* ---- interrupt controller ---- */
static u32 ic_level,ic_en;
static void ic_up(void){ u32 a=(ic_level&ic_en)!=0; if(a&&!cpu.irq) cpu.budget=0; cpu.irq=a; }
void irq_set(int n,int l){ if(l) ic_level|=1u<<n; else ic_level&=~(1u<<n); ic_up(); }

/* ---- timer ---- */
static u64 tm_now,tm_alarm; static u32 tm_hi; static int tm_armed;

/* ---- tty ---- */
typedef struct { int irq,ien; u32 ptr,len; u8 q[8192]; u32 h,t; } Tty;
static Tty tty[2]={{.irq=4},{.irq=11}};
static void modem_byte(int c);
static char kline[512]; static int kn;
static void tty_out(int n,u8 c){
    if(n==1){ modem_byte(c); return; }
    if(c=='\n'||kn>=510){ kline[kn]=0; kn=0; if(cfg.verbose) m3_log("%s",kline); } else if(c!='\r') kline[kn++]=c;
}
static void tty_irq(Tty*t){ irq_set(t->irq,t->ien&&t->h!=t->t); }
static void tty_in(int n,const void*p,int len){ Tty*t=&tty[n]; const u8*s=p; while(len--){ u32 k=(t->h+1)&8191; if(k==t->t) break; t->q[t->h]=*s++; t->h=k; } tty_irq(t); }
static u32 tty_rd(Tty*t,u32 o){ return o==4?(t->h-t->t)&8191:0; }
static void tty_wr(int n,u32 o,u32 v){ Tty*t=&tty[n]; u8 b[256];
    switch(o){ case 0: tty_out(n,v); break; case 0x10: t->ptr=v; break; case 0x14: t->len=v; break;
    case 8: switch(v){ case 0:t->ien=0;break; case 1:t->ien=1;break;
        case 2: while(t->len){ u32 k=t->len>256?256:t->len; if(guest_copy_in(b,t->ptr,k)) break; for(u32 i=0;i<k;i++) tty_out(n,b[i]); t->ptr+=k; t->len-=k; } break;
        case 3: while(t->len&&t->h!=t->t){ b[0]=t->q[t->t]; guest_copy_out(t->ptr,b,1); t->t=(t->t+1)&8191; t->ptr++; t->len--; } break; } tty_irq(t); break; } }

/* ---- framebuffer ---- */
static u32 fb_base,fb_new,fb_int,fb_ien; static int fb_pending; static volatile int fb_blank;
static u64 fb_last; static pthread_mutex_t fb_mx=PTHREAD_MUTEX_INITIALIZER; static u16 *fb_shadow; static int fb_force;
int m3_frame(void*dst,int st,int argb){
    pthread_mutex_lock(&fb_mx); int w=cfg.width,h=cfg.height; if(!cpu.ram||!fb_shadow){ pthread_mutex_unlock(&fb_mx); return 0; } u32 b=fb_base; int bl=fb_blank;
    if(b+w*h*2>cpu.ramsize){ pthread_mutex_unlock(&fb_mx); return 0; }
    u16*s=(u16*)(cpu.ram+b); static int was;
    if(!fb_force&&was==bl&&!memcmp(fb_shadow,s,w*h*2)){ pthread_mutex_unlock(&fb_mx); return 0; }
    memcpy(fb_shadow,s,w*h*2); fb_force=0; was=bl;
    for(int y=0;y<h;y++){ u32*d=(u32*)dst+y*st; u16*p=fb_shadow+y*w; for(int x=0;x<w;x++){ u32 v=bl?0:p[x],r=v>>11,g=(v>>5)&63,bb=v&31; r=r<<3|r>>2;g=g<<2|g>>4;bb=bb<<3|bb>>2; d[x]=argb?(0xff000000u|r<<16|g<<8|bb):(0xff000000u|bb<<16|g<<8|r); } }
    pthread_mutex_unlock(&fb_mx); return 1; }

/* ---- events ---- */
#define EVQ 4096
static u32 evq[EVQ],evh,evt,ev_page;
static void ev_put(u32 v){ u32 k=(evh+1)%EVQ; if(k==evt) return; evq[evh]=v; evh=k; irq_set(15,1); }
static u8 evbits[6][64]; static int evlen[6];
static void ev_setbits(int t,int a,int b){ for(int i=a;i<=b;i++) evbits[t][i>>3]|=1<<(i&7); if(b/8+1>evlen[t]) evlen[t]=b/8+1; }
static int ev_plen(void){ u32 p=ev_page; if(p==0) return 7; if(p>=0x10000&&p<0x10006) return evlen[p-0x10000]; if(p==0x20003) return 48; return 0; }
static u32 ev_pdat(u32 o){ u32 p=ev_page; if((int)o>=ev_plen()) return 0; if(p==0) return "qwerty2"[o]; if(p==0x20003){ u32 a[12]={0,cfg.width-1,0,0,0,cfg.height-1,0,0,0,1,0,0}; return ((u8*)a)[o]; } return evbits[p-0x10000][o]; }

/* ---- nand ---- */
typedef struct { const char*name; u8*d; u32 size; int ro; } Nand; static Nand nand[3]; static u32 nd_dev,nd_res,nd_data,nd_xfer,nd_lo,nd_hi;
#define NPG 2112u
static void nd_cmd(u32 c){ Nand*n=nd_dev<3?&nand[nd_dev]:NULL; nd_res=0; if(!n||!n->d) return; u64 a=((u64)nd_hi<<32)|nd_lo; u32 l=nd_xfer;
    if(c==0){ u32 k=strlen(n->name); if(l>k)l=k; guest_copy_out(nd_data,n->name,l); nd_res=l; return; }
    if(a>=n->size) return; if(a+l>n->size) l=n->size-a;
    if(c==1){ if(!guest_copy_out(nd_data,n->d+a,l)) nd_res=l; }
    else if(c==2){ static u8 tmp[65536]; if(l>sizeof tmp) l=sizeof tmp; if(!guest_copy_in(tmp,nd_data,l)){ memcpy(n->d+a,tmp,l); nd_res=l; } }
    else if(c==3){ memset(n->d+a,0xff,l); nd_res=l; }
}
static u32 nd_rd(u32 o){ Nand*n=nd_dev<3?&nand[nd_dev]:&nand[0]; switch(o){ case 0:return 1; case 4:return 3; case 0x10:return 0; case 0x14:return strlen(n->name); case 0x18:return 2048; case 0x1c:return 64; case 0x20:return 131072/2048*NPG; case 0x28:return n->size; case 0x2c:return 0; case 0x40:return nd_res; } return 0; }
static void nd_wr(u32 o,u32 v){ switch(o){ case 8:nd_dev=v;break; case 0x44:nd_cmd(v);break; case 0x48:nd_data=v;break; case 0x4c:nd_xfer=v;break; case 0x50:nd_lo=v;break; case 0x54:nd_hi=v;break; } }

/* ---- battery ---- */
static int bat_pct=100,bat_ac=1; static u32 bat_int,bat_ien;
static u32 bat_rd(u32 o){ switch(o){ case 0:{ u32 v=bat_int&bat_ien; if(v){ bat_int=0; irq_set(14,0);} return v; } case 8:return bat_ac; case 0xc:return bat_ac?(bat_pct>=100?4:1):2; case 0x10:return 1; case 0x14:return 1; case 0x18:return bat_pct; } return 0; }

/* ---- audio ---- */
#define ARING (44100/3)
static s16 aring[ARING*2]; static volatile u32 ar,aw; /* frames */
static u32 au_ptr[2],au_pend[2],au_pos[2],au_int=3,au_ien,au_order; static u64 au_last; static volatile int au_live;
static void au_irq(void){ irq_set(17,(au_int&au_ien)!=0); }
int m3_audio_pull(s16*d,int n){ au_live=1; int got=0; u32 r=ar,w=aw; __sync_synchronize(); while(got<n&&r!=w){ d[got*2]=aring[r*2]; d[got*2+1]=aring[r*2+1]; r=(r+1)%ARING; got++; } ar=r; for(int i=got;i<n;i++) d[i*2]=d[i*2+1]=0; return got; }
static void au_pump(void){
    if(!au_live&&ar!=aw){ u64 t=now_ns(); u32 k=(t-au_last)*44100/1000000000ull; if(k){ u32 av=(aw-ar+ARING)%ARING; if(k>av)k=av; ar=(ar+k)%ARING; au_last=t; } }
    for(int z=0;z<2;z++){ int b=au_order; if(!au_pend[b]) b^=1; if(!au_pend[b]) return;
        while(au_pos[b]+4<=au_pend[b]){ u32 k=(aw+1)%ARING; if(k==ar) return; u32 pa=au_ptr[b]+au_pos[b]; if(pa+4>cpu.ramsize) break; memcpy(&aring[aw*2],cpu.ram+pa,4); __sync_synchronize(); aw=k; au_pos[b]+=4; }
        au_pend[b]=0; au_order=b^1; au_int|=1<<b; au_irq(); } }
static u32 au_rd(u32 o){ if(o==0){ u32 v=au_int&au_ien; au_int&=~v; au_irq(); return v; } return 0; }
static void au_wr(u32 o,u32 v){ switch(o){ case 4: au_ien=v; au_irq(); break; case 8:au_ptr[0]=v;break; case 0xc:au_ptr[1]=v;break;
    case 0x10:case 0x14:{ int b=(o-0x10)/4; if(!au_pend[b^1]) au_order=b; au_pend[b]=v; au_pos[b]=0; au_int&=~(1<<b); if(ar==aw) au_last=now_ns(); au_irq(); au_pump(); } break; } }

/* ---- smc91c111 ---- */
#define SPK 4
static struct { u16 tcr,rcr,ctr,ptr,cr,gpr,ercv; int bank,pnum,alloc; u8 mac[6],mt[8]; u8 data[SPK][2048]; u32 used; int rx[SPK],rxn,txd[SPK],txdn; u8 is,im; int is_alloc_wait; } S;
static const u8 guest_mac[6]={0x52,0x54,0,0x12,0x34,0x56};
static void smc_up(void){ if(S.txdn) S.is|=2; irq_set(12,(S.is&S.im)!=0); }
static int smc_new(void){ for(int i=0;i<SPK;i++) if(!(S.used>>i&1)){ S.used|=1<<i; return i; } return 0x80; }
static void smc_talloc(void){ S.alloc=smc_new(); if(S.alloc!=0x80) S.is|=8; }
static void smc_rel(int p){ S.used&=~(1u<<p); if(S.alloc==0x80&&S.is_alloc_wait){ smc_talloc(); S.is_alloc_wait=0; } }
static void smc_poprx(void){ if(S.rxn){ S.rxn--; memmove(S.rx,S.rx+1,S.rxn*sizeof(int)); } if(S.rxn) S.is|=1; else S.is&=~1; }
static void smc_tx(int n){ if(!(S.tcr&1)) return; u8*p=S.data[n]; p[0]=1;p[1]=0x40; int len=(p[2]|p[3]<<8)&0x7ff; if(len<6) return; u8 ctl=p[len-1]; len-=6; if(ctl&0x20) len++;
    if(S.ctr&0x800) smc_rel(n); else if(S.txdn<SPK) S.txd[S.txdn++]=n; S.is|=4; static u8 pk[2048]; memcpy(pk,p+4,len); net_guest_tx(pk,len); }
int smc_can_rx(void){ return (S.rcr&0x100)&&S.used!=(1<<SPK)-1&&S.rxn<SPK-1; }
int smc_rx(const u8*b,int len){ if(!smc_can_rx()||len>2000) return 0; int n=smc_new(); if(n==0x80) return 0; u8*p=S.data[n]; u8 mb[64]; if(len<60){ memset(mb,0,60); memcpy(mb,b,len); b=mb; len=60; }
    int ps=(len&~1)+6; u16 st=(b[0]&1)?0x4000:0; if(b[0]==0xff) st=0x4000; if(len&1) st|=0x1000; p[0]=st;p[1]=st>>8;p[2]=ps;p[3]=ps>>8; memcpy(p+4,b,len&~1); u8*q=p+4+(len&~1); if(len&1){ q[0]=b[len-1]; q[1]=0x60; } else { q[0]=0; q[1]=0x40; }
    S.rx[S.rxn++]=n; S.is|=1; smc_up(); return 1; }
static void smc_reset(void){ int b=S.bank; memset(&S,0,sizeof S); S.bank=b; S.cr=0xa0b1; S.ctr=0x1210; memcpy(S.mac,guest_mac,6); S.alloc=0x80; S.is=4; }
static u8 *smc_data(u32 o){ int n=(S.ptr&0x8000)?(S.rxn?S.rx[0]:0):S.pnum&(SPK-1); u32 p=S.ptr; if(p&0x4000) S.ptr=(p&0xf800)|((p+1)&0x7ff); else p+=o&3; return &S.data[n][p&0x7ff]; }
static u8 smc_r1(u32 o){ if(o==14) return S.bank; if(o==15) return 0x33;
    switch(S.bank*16+o){
    case 0:return S.tcr;case 1:return S.tcr>>8;case 2:return 0;case 3:return 0x40;case 4:return S.rcr;case 5:return S.rcr>>8;case 8:return SPK-__builtin_popcount(S.used);case 9:return SPK;
    case 16:return S.cr;case 17:return S.cr>>8;case 18:return 0;case 19:return 0x18;case 20:case 21:case 22:case 23:case 24:case 25:return S.mac[o-4];case 26:return S.gpr;case 27:return S.gpr>>8;case 28:return S.ctr;case 29:return S.ctr>>8;
    case 32:case 33:return 0;case 34:return S.pnum;case 35:return S.alloc;case 36:return S.txdn?S.txd[0]:0x80;case 37:return S.rxn?S.rx[0]:0x80;case 38:return S.ptr;case 39:return S.ptr>>8;
    case 40:case 41:case 42:case 43:return *smc_data(o);case 44:return S.is;case 45:return S.im;
    case 48:case 49:case 50:case 51:case 52:case 53:case 54:case 55:return S.mt[o];case 56:return 0x30;case 57:return 0x33;case 58:return 0x91;case 59:return 0x33;case 60:return S.ercv;case 61:return S.ercv>>8; }
    return 0; }
#define LO(x) x=(x&0xff00)|v
#define HI(x) x=(x&0xff)|v<<8
static void smc_w1(u32 o,u8 v){ if(o==14){ S.bank=v&7; return; } if(o==15) return;
    switch(S.bank*16+o){
    case 0:LO(S.tcr);break;case 1:HI(S.tcr);break;case 4:LO(S.rcr);break;case 5:HI(S.rcr);if(S.rcr&0x8000) smc_reset();break;
    case 16:LO(S.cr);break;case 17:HI(S.cr);break;case 20:case 21:case 22:case 23:case 24:case 25:S.mac[o-4]=v;break;case 26:LO(S.gpr);break;case 27:HI(S.gpr);break;case 28:LO(S.ctr);break;case 29:HI(S.ctr);break;
    case 32: switch(v>>5){ case 1:S.alloc=0x80;S.is&=~8;S.is_alloc_wait=1;smc_talloc();if(S.alloc!=0x80)S.is_alloc_wait=0;break; case 2:S.used=0;S.rxn=S.txdn=0;S.alloc=0x80;S.is_alloc_wait=0;break;
        case 3:smc_poprx();break; case 4:if(S.rxn){ int k=S.rx[0]; smc_poprx(); smc_rel(k); } break; case 5:smc_rel(S.pnum&(SPK-1));break; case 6:smc_tx(S.pnum&(SPK-1));break; case 7:S.txdn=0;break; } break;
    case 34:S.pnum=v;break;case 38:LO(S.ptr);break;case 39:HI(S.ptr);break;case 40:case 41:case 42:case 43:*smc_data(o)=v;break;
    case 44:S.is&=~(v&0xd6);if((v&2)&&S.txdn){ S.txdn--; memmove(S.txd,S.txd+1,S.txdn*sizeof(int)); }break;case 45:S.im=v;break;
    case 48:case 49:case 50:case 51:case 52:case 53:case 54:case 55:S.mt[o]=v;break;case 60:LO(S.ercv);break;case 61:HI(S.ercv);break; }
    smc_up(); }

/* ---- SD card ---- */
#define SDSZ (64u<<20)
static u8 *sd; static u32 mm_is,mm_ie,mm_buf,mm_arg,mm_r[4],mm_bl=512,mm_bc;
static void mm_irq(void){ irq_set(18,(mm_is&mm_ie)!=0); }
static void sd_format(u8*d){ /* 64 MB FAT16, 2 KB clusters, no partition table */
    static const u8 b[]={0xeb,0x3c,0x90,'M','S','D','O','S','5','.','0',0,2,4,1,0,2,0,2,0,0,0xf8,128,0,63,0,255,0,0,0,0,0,0,0,2,0,0x80,0,0x29,7,20,11,5,'M','3',' ',' ',' ',' ',' ',' ',' ',' ',' ','F','A','T','1','6',' ',' ',' '};
    memcpy(d,b,sizeof b); d[510]=0x55; d[511]=0xaa; for(int i=0;i<2;i++){ u8*f=d+512*(1+128*i); f[0]=0xf8; f[1]=f[2]=f[3]=0xff; } }
static void sd_open(const char*path){ if(!path) return; int fd=open(path,O_RDWR|O_CREAT,0600); if(fd<0) return; struct stat st; fstat(fd,&st); int fresh=st.st_size!=SDSZ; if(!fresh||ftruncate(fd,SDSZ)==0){ sd=mmap(NULL,SDSZ,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0); if(sd==MAP_FAILED) sd=NULL; else if(fresh) sd_format(sd); } close(fd); }
static void mm_cmd(u32 c){ u32 st=1,a=mm_arg; memset(mm_r,0,sizeof mm_r); if(!sd) return;
    switch(c&63){
    case 2: mm_r[3]=0x03534453; mm_r[2]=0x55303247; mm_r[1]=0x80000f74; mm_r[0]=0xe6006c55; break;
    case 3: mm_r[0]=0xe1180520; break;
    case 6: if(a==0xfffff1||a==0x80fffff1){ u8 z[64]={0}; z[13]=2; if(mm_buf+64<=cpu.ramsize){ memcpy(cpu.ram+mm_buf,z,64); phys_dirty(mm_buf,64); } st|=2; } mm_r[0]=0x920; break;
    case 7: mm_r[0]=0x700; break;
    case 9: { u32 cs=SDSZ/1024/128-1; mm_r[3]=0x00260032; mm_r[2]=0x5f5a8000|cs>>2; mm_r[1]=(0x3ef84fff&~(7u<<15)&0x3fffffff)|(cs&3)<<30|5u<<15; mm_r[0]=0x928040cb; } break;
    case 12: mm_r[0]=0xb00; break; case 13: mm_r[0]=0x900; break; case 16: mm_bl=a; mm_r[0]=0x900; break;
    case 17: mm_bc=1; /* fallthrough */
    case 18: { u32 n=mm_bc*512; if(a+n<=SDSZ&&mm_buf+n<=cpu.ramsize){ memcpy(cpu.ram+mm_buf,sd+a,n); phys_dirty(mm_buf,n); } st|=2; mm_r[0]=0x900; } break;
    case 24: mm_bc=1; /* fallthrough */
    case 25: { u32 n=mm_bc*512; if(a+n<=SDSZ&&mm_buf+n<=cpu.ramsize) memcpy(sd+a,cpu.ram+mm_buf,n); st|=2; mm_r[0]=0x900; } break;
    case 41: mm_r[0]=0x80ff8000; break;
    case 51: if(mm_buf+8<=cpu.ramsize){ u32 v[2]={0x2502,0}; memcpy(cpu.ram+mm_buf,v,8); } st|=2; mm_r[0]=0x920; break;
    case 55: mm_r[0]=0x920; break; }
    mm_is|=st; mm_irq(); }
static u32 mm_rd(u32 o){ switch(o){ case 0:return mm_is&mm_ie; case 0x14:case 0x18:case 0x1c:case 0x20:return mm_r[(o-0x14)/4]; case 0x2c:return sd?1:0; } return 0; }
static void mm_wr(u32 o,u32 v){ switch(o){ case 0:mm_is&=~v;mm_irq();break; case 4:mm_ie=v;mm_irq();break; case 8:mm_buf=v;break; case 0xc:mm_cmd(v);break; case 0x10:mm_arg=v;break; case 0x24:mm_bl=v;break; case 0x28:mm_bc=v;break; } }

/* ---- device bus ---- */
typedef struct { const char*name; int id; u32 base,size; int irq,irqn; } Dev;
static const Dev devs[]={
 {"goldfish_interrupt_controller",-1,0xff000000,0x1000,-1,0},{"goldfish_device_bus",-1,0xff001000,0x1000,1,1},{"goldfish_timer",-1,0xff003000,0x1000,3,1},{"goldfish_rtc",-1,0xff010000,0x1000,10,1},
 {"goldfish_tty",0,0xff002000,0x1000,4,1},{"goldfish_tty",1,0xff011000,0x1000,11,1},{"smc91x",0,0xff012000,0x1000,12,1},{"goldfish_fb",0,0xff013000,0x100,13,1},{"goldfish_audio",-1,0xff004000,0x100,17,1},
 {"goldfish_memlog",0,0xff006000,0x1000,-1,0},{"goldfish-battery",0,0xff014000,0x1000,14,1},{"goldfish_events",-1,0xff015000,0x1000,15,1},{"goldfish_nand",-1,0xff016000,0x1000,-1,0},{"goldfish_mmc",0,0xff005000,0x1000,18,1}};
#define NDEV (int)(sizeof devs/sizeof*devs)
static int bus_i=-1,bus_scan;

u32 io_read(u32 pa,int sz){ u32 o=pa&0xfff;
    switch(pa>>12){
    case 0xff000: if(o==0) return __builtin_popcount(ic_level&ic_en); if(o==4){ u32 p=ic_level&ic_en; return p?__builtin_ctz(p):0; } return 0;
    case 0xff001: if(o==0){ if(bus_scan&&++bus_i<NDEV) return 8; bus_scan=0; bus_i=-1; irq_set(1,0); return 0; } if(bus_i<0||bus_i>=NDEV) return 0; { const Dev*d=&devs[bus_i];
        switch(o){ case 8:return strlen(d->name); case 0xc:return d->id; case 0x10:return d->base; case 0x14:return d->size; case 0x18:return d->irq; case 0x1c:return d->irqn; } } return 0;
    case 0xff002: return tty_rd(&tty[0],o); case 0xff011: return tty_rd(&tty[1],o);
    case 0xff003: if(o==0){ tm_now=guest_ns(); return (u32)tm_now; } if(o==4) return tm_now>>32; return 0;
    case 0xff010: { static u64 r; if(o==0){ struct timespec t; clock_gettime(CLOCK_REALTIME,&t); r=((u64)t.tv_sec+cfg.tzmin*60)*1000000000ull+t.tv_nsec; return (u32)r; } if(o==4) return r>>32; return 0; }
    case 0xff004: return au_rd(o);
    case 0xff012: { u32 v=0; for(int i=0;i<sz;i++) v|=(u32)smc_r1((o&15)+i)<<(8*i); return v; }
    case 0xff013: switch(o){ case 0:return cfg.width; case 4:return cfg.height; case 8:{ u32 v=fb_int&fb_ien; fb_int&=~v; irq_set(13,0); return v; } case 0x1c:return cfg.width*254/160; case 0x20:return cfg.height*254/160; } return 0;
    case 0xff014: return bat_rd(o);
    case 0xff015: if(o==0){ if(evt==evh) return 0; u32 v=evq[evt]; evt=(evt+1)%EVQ; irq_set(15,evt!=evh); return v; } if(o==4) return ev_plen(); if(o>=8) { u32 v=0; for(int i=0;i<sz;i++) v|=ev_pdat(o-8+i)<<(8*i); return v; } return 0;
    case 0xff016: return nd_rd(o);
    case 0xff005: return mm_rd(o);
    } return 0; }
void io_write(u32 pa,u32 v,int sz){ u32 o=pa&0xfff;
    switch(pa>>12){
    case 0xff000: if(o==8) ic_en=0; else if(o==0xc) ic_en&=~(1u<<(v&31)); else if(o==0x10) ic_en|=1u<<(v&31); ic_up(); break;
    case 0xff001: if(o==0){ bus_scan=1; bus_i=-1; irq_set(1,1); } else if(o==4&&bus_i>=0) guest_copy_out(v,devs[bus_i].name,strlen(devs[bus_i].name)); break;
    case 0xff002: tty_wr(0,o,v); break; case 0xff011: tty_wr(1,o,v); break;
    case 0xff003: if(o==0xc) tm_hi=v; else if(o==8){ tm_alarm=((u64)tm_hi<<32)|v; tm_armed=1; if((s64)(tm_alarm-guest_ns())<=0){ tm_armed=0; irq_set(3,1); } } else if(o==0x10) irq_set(3,0); else if(o==0x14){ tm_armed=0; irq_set(3,0); } break;
    case 0xff004: au_wr(o,v); break;
    case 0xff006: tty_out(0,v); break;
    case 0xff012: for(int i=(sz==4&&(o&15)==12)?2:0;i<sz;i++) smc_w1((o&15)+i,v>>(8*i)); break;
    case 0xff013: if(o==0xc){ fb_ien=v; irq_set(13,(fb_int&fb_ien)!=0); } else if(o==0x10){ fb_new=v; fb_pending=1; } else if(o==0x18) fb_blank=v; break;
    case 0xff014: if(o==4) bat_ien=v; break;
    case 0xff015: if(o==0) ev_page=v; break;
    case 0xff016: nd_wr(o,v); break;
    case 0xff005: mm_wr(o,v); break;
    } }

/* ---- host -> guest queue ---- */
typedef struct { u8 t; int a,b,c; char s[200],s2[24]; } HEv; static HEv hq[256]; static int hh,ht; static pthread_mutex_t hmx=PTHREAD_MUTEX_INITIALIZER; static int wp[2]={-1,-1}; static volatile int hpend;
static void hput(HEv e){ pthread_mutex_lock(&hmx); int k=(hh+1)&255; if(k!=ht){ hq[hh]=e; hh=k; hpend=1; } pthread_mutex_unlock(&hmx); m3_wake(); }
void m3_wake(void){ if(wp[1]>=0){ char c=1; ssize_t r=write(wp[1],&c,1); (void)r; } }
void m3_key(int k,int d){ hput((HEv){.t=1,.a=k,.b=d}); }
void m3_touch(int x,int y,int d){ hput((HEv){.t=2,.a=x,.b=y,.c=d}); }
void m3_battery(int p,int c){ hput((HEv){.t=3,.a=p,.b=c}); }
void m3_call(const char*n){ HEv e={.t=4}; snprintf(e.s,sizeof e.s,"%s",n); hput(e); }
void m3_sms(const char*n,const char*t){ HEv e={.t=5}; snprintf(e.s2,sizeof e.s2,"%s",n); snprintf(e.s,sizeof e.s,"%s",t); hput(e); }
void m3_console(const char*s){ HEv e={.t=6}; snprintf(e.s,sizeof e.s,"%s",s); hput(e); }
static void EV(int t,int c,int v){ ev_put(t); ev_put(c); ev_put(v); }
#include "modem.h"
static void hdrain(void){ while(1){ HEv e; pthread_mutex_lock(&hmx); if(hh==ht){ hpend=0; pthread_mutex_unlock(&hmx); return; } e=hq[ht]; ht=(ht+1)&255; pthread_mutex_unlock(&hmx);
    switch(e.t){ case 1: EV(1,e.a,e.b); break;
    case 2: { static int was; if(e.a>=0){ EV(3,0,e.a); EV(3,1,e.b); EV(3,2,0); } if(e.c!=was){ EV(1,0x14a,e.c); was=e.c; } EV(0,0,0); } break;
    case 3: if(bat_pct!=e.a||bat_ac!=e.b){ bat_pct=e.a; bat_ac=e.b; bat_int|=3; if(bat_ien&3) irq_set(14,1); } break;
    case 4: modem_incoming(e.s); break; case 5: modem_sms(e.s2,e.s); break; case 6: tty_in(0,e.s,strlen(e.s)); break; } } }

static void fb_tick(u64 n){ if(fb_pending&&n-fb_last>=16000000){ pthread_mutex_lock(&fb_mx); fb_base=fb_new; pthread_mutex_unlock(&fb_mx); fb_pending=0; fb_last=n; fb_int|=3; if(fb_int&fb_ien) irq_set(13,1); } }
static u64 net_last;
volatile int m3_paused;
void dev_poll(void){ while(m3_paused&&!m3_quit) usleep(60000); u64 n=now_ns(); if(tm_armed&&(s64)(tm_alarm-(n-t0))<=0){ tm_armed=0; irq_set(3,1); }
    if(hpend) hdrain(); fb_tick(n); if(au_pend[0]|au_pend[1]) au_pump(); if(modem_due&&n>=modem_due) modem_tick(n); if(n-net_last>1000000){ net_last=n; net_poll(); } }
void dev_wfi(void){ while(!cpu.irq&&!m3_quit){ u64 n=now_ns(); s64 w=1000000000ll; if(tm_armed){ s64 d=tm_alarm-(n-t0); if(d<w)w=d; } if(fb_pending){ s64 d=fb_last+16000000-n; if(d<w)w=d; } if((au_pend[0]|au_pend[1])&&w>5000000) w=5000000; if(modem_due){ s64 d=modem_due-n; if(d<w)w=d; }
    if(w>0){ struct pollfd pf[72]; pf[0].fd=wp[0]; pf[0].events=POLLIN; int k=1+net_fds(pf+1,71); struct timespec ts={w/1000000000,w%1000000000};
        if(ppoll(pf,k,&ts,NULL)>0){ if(pf[0].revents){ char b[64]; while(read(wp[0],b,64)==64); } net_last=0; } }
    dev_poll(); } }

void m3_sync(void){ if(nand[1].d) msync(nand[1].d,nand[1].size,MS_ASYNC); if(sd) msync(sd,SDSZ,MS_ASYNC); }
void m3_redraw(void){ fb_force=1; }
/* ---- boot ---- */
static u8 *rdfile(const char*p,size_t*n){ FILE*f=fopen(p,"rb"); if(!f){ m3_log("cannot open %s",p); return NULL; } fseek(f,0,SEEK_END); *n=ftell(f); rewind(f); u8*b=malloc(*n+16); size_t r=fread(b,1,*n,f); fclose(f); if(r!=*n){ free(b); return NULL; } return b; }
#define NDSZ 0x4200000u
static int nand_file(Nand*n,const char*name,const char*path,int rw){ n->name=name; n->size=NDSZ; 
    if(path&&rw){ int fd=open(path,O_RDWR|O_CREAT,0600); if(fd<0) return -1; struct stat st; fstat(fd,&st); off_t had=st.st_size; if(had<NDSZ&&ftruncate(fd,NDSZ)) { close(fd); return -1; }
        n->d=mmap(NULL,NDSZ,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0); close(fd); if(n->d==MAP_FAILED){ n->d=NULL; return -1; } if(had<NDSZ) memset(n->d+had,0xff,NDSZ-had); return 0; }
    n->d=malloc(NDSZ); memset(n->d,0xff,NDSZ); if(path){ size_t l; u8*b=rdfile(path,&l); if(!b) return -1; memcpy(n->d,b,l>NDSZ?NDSZ:l); free(b); } return 0; }
void dev_init(void){ t0=now_ns(); if(wp[0]<0&&pipe(wp)==0){ fcntl(wp[0],F_SETFL,O_NONBLOCK); fcntl(wp[1],F_SETFL,O_NONBLOCK); }
    ev_setbits(0,0,3); ev_setbits(0,5,5); ev_setbits(1,1,0x1ff); ev_setbits(2,0,1); ev_setbits(3,0,2); ev_setbits(5,0,0);
    fb_shadow=calloc(cfg.width*cfg.height,2); fb_force=1; smc_reset(); irq_set(1,1); irq_set(1,0); net_init(); }
int m3_boot(void){ cpu_init(96<<20); size_t kn_,rn; u8*k=rdfile(cfg.kernel,&kn_),*r=rdfile(cfg.ramdisk,&rn); if(!k||!r) return -1;
    if(nand_file(&nand[0],"system",cfg.system,0)||nand_file(&nand[1],"userdata",cfg.userdata,1)||nand_file(&nand[2],"cache",cfg.cache,cfg.cache!=NULL)) return -2;
    sd_open(cfg.sdcard); dev_init(); memcpy(cpu.ram+0x10000,k,kn_); memcpy(cpu.ram+0x800000,r,rn); free(k); free(r);
    u32*a=(u32*)(cpu.ram+0x100); *a++=5;*a++=0x54410001;*a++=1;*a++=4096;*a++=0; *a++=4;*a++=0x54410002;*a++=96<<20;*a++=0; *a++=4;*a++=0x54420005;*a++=0x800000;*a++=rn;
    const char*cl="qemu=1 console=ttyS0 android.checkjni=0 android.ril=ttyS1 android.ndns=1"; int w=(strlen(cl)+4)/4; *a++=2+w;*a++=0x54410009; strcpy((char*)a,cl); a+=w; *a++=0;*a++=0;
    cpu.r[0]=0; cpu.r[1]=1441; cpu.r[2]=0x100; cpu.r[15]=0x10000; return 0; }

void net_reset(void); void cpu_free(void);
void m3_shutdown(void){ /* call after cpu_run() has returned */
    pthread_mutex_lock(&fb_mx); free(fb_shadow); fb_shadow=NULL; cpu_free(); pthread_mutex_unlock(&fb_mx);
    free(nand[0].d); if(nand[1].d){ msync(nand[1].d,nand[1].size,MS_SYNC); munmap(nand[1].d,nand[1].size); } if(nand[2].d) free(nand[2].d); memset(nand,0,sizeof nand);
    if(sd){ msync(sd,SDSZ,MS_SYNC); munmap(sd,SDSZ); sd=NULL; } mm_is=mm_ie=mm_bc=0;
    ic_level=ic_en=0; tm_armed=0; tm_hi=0; tty[0]=(Tty){.irq=4}; tty[1]=(Tty){.irq=11}; kn=0; fb_base=fb_new=fb_int=fb_ien=0; fb_pending=0; fb_blank=0; evh=evt=0; bat_int=bat_ien=0;
    ar=aw=0; memset(au_pend,0,sizeof au_pend); au_int=3; au_ien=0; memset(&S,0,sizeof S); bus_i=-1; bus_scan=0; memset(calls,0,sizeof calls); mlen=m_wait_pdu=m_radio=m_creg=m_cgreg=0; modem_due=0;
    pthread_mutex_lock(&hmx); hh=ht=0; hpend=0; pthread_mutex_unlock(&hmx); net_reset(); }
