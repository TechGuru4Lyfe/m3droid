/* Linux test harness: script of timed actions, dumps PPM screenshots */
#include "m3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
void m3_console(const char*);
static void shot(const char*n){ u32*b=malloc(cfg.width*cfg.height*4); static u32*keep; if(!keep) keep=calloc(cfg.width*cfg.height,4); if(m3_frame(b,cfg.width,1)) memcpy(keep,b,cfg.width*cfg.height*4); FILE*f=fopen(n,"wb"); fprintf(f,"P6 %d %d 255\n",cfg.width,cfg.height); for(int i=0;i<cfg.width*cfg.height;i++){ u8 c[3]={keep[i]>>16,keep[i]>>8,keep[i]}; fwrite(c,1,3,f); } fclose(f); free(b); }
static void ev(const char*s){ fprintf(stderr,"[modem event] %s\n",s); }
static volatile int au_stop; static void*aud(void*a){ FILE*f=fopen(a,"wb"); s16 b[882]; u64 t=0,nz=0; while(!au_stop){ int g=m3_audio_pull(b,441); if(g){ fwrite(b,4,g,f); t+=g; for(int i=0;i<g*2;i++) nz+=b[i]!=0; } usleep(10000);} fclose(f); fprintf(stderr,"audio frames=%llu nonzero=%llu\n",(unsigned long long)t,(unsigned long long)nz); return 0; }
static void*ui(void*a){ char**v=a; for(;*v;v++){ char c=**v; char*p=*v+1; int x,y,z;
    if(c=='s') usleep(atof(p)*1e6); else if(c=='p') shot(p); else if(c=='k'){ x=atoi(p); m3_key(x,1); usleep(120000); m3_key(x,0); usleep(300000);} 
    else if(c=='K'){ int m; sscanf(p,"%d,%d",&m,&x); m3_key(m,1); usleep(40000); m3_key(x,1); usleep(40000); m3_key(x,0); m3_key(m,0); usleep(60000);} else if(c=='t'){ sscanf(p,"%d,%d",&x,&y); m3_touch(x,y,1); usleep(120000); m3_touch(x,y,0); usleep(300000);} else if(c=='c'){ char b[300]; snprintf(b,300,"%s\n",p); m3_console(b); }
    else if(c=='i') m3_call(p); else if(c=='m') m3_sms("+15551234567",p); else if(c=='b') m3_battery(atoi(p),0);
    else if(c=='d'){ int x2,y2; sscanf(p,"%d,%d,%d,%d",&x,&y,&x2,&y2); for(z=0;z<=12;z++){ m3_touch(x+(x2-x)*z/12,y+(y2-y)*z/12,1); usleep(16000);} m3_touch(x2,y2,0); usleep(300000);} }
    fprintf(stderr,"polls=%llu pc=%08x lr=%08x cpsrctl=%02x c5=%x/%x c6=%08x c1=%x c2=%x\n",(unsigned long long)cpu.polls,cpu.r[15],cpu.r[14],cpu.cpsr_ctl,cpu.c5d,cpu.c5i,cpu.c6,cpu.c1,cpu.c2); if(getenv("DUMP")){ FILE*f=fopen(getenv("DUMP"),"wb"); fwrite(cpu.ram,1,cpu.ramsize,f); fclose(f);} m3_quit=1; m3_wake(); return 0; }
int main(int c,char**v){ static char p[5][300]; const char*d=v[1]; const char*n[]={"kernel-qemu","ramdisk.img","system.img"}; for(int i=0;i<3;i++) snprintf(p[i],300,"%s/%s",d,n[i]); cfg.kernel=p[0];cfg.ramdisk=p[1];cfg.system=p[2]; cfg.userdata=v[2]; cfg.sdcard=getenv("SD"); cfg.width=atoi(v[3]); cfg.height=atoi(v[4]); cfg.verbose=getenv("V")?atoi(getenv("V")):0; if(getenv("HP")) net_http_proxy_port=atoi(getenv("HP")); m3_on_modem=ev;
    int r=m3_boot(); if(r){ fprintf(stderr,"boot %d\n",r); return 1; } pthread_t t,at; if(getenv("AU")) pthread_create(&at,0,aud,getenv("AU")); pthread_create(&t,0,ui,v+5); cpu_run(); pthread_join(t,0); au_stop=1; if(getenv("AU")) pthread_join(at,0); return 0; }
