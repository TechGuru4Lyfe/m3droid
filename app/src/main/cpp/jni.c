#include <jni.h>
#include <android/bitmap.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include "m3.h"
#define F(r,n) JNIEXPORT r JNICALL Java_io_github_techguru4lyfe_m3droid_Native_##n
static pthread_t th; static int running; static pthread_mutex_t emx=PTHREAD_MUTEX_INITIALIZER; static char evs[8][320]; static int eh,et;
static void on_modem(const char*s){ pthread_mutex_lock(&emx); if((eh+1)%8!=et){ strncpy(evs[eh],s,319); evs[eh][319]=0; for(char*p=evs[eh];*p;p++) if((unsigned char)*p>=0x80) *p='?'; eh=(eh+1)%8; } pthread_mutex_unlock(&emx); }
static void*run(void*a){ (void)a; cpu_run(); return NULL; }
static char paths[5][512];
F(jint,boot)(JNIEnv*e,jclass c,jstring dir,jstring data,jint w,jint h,jint tz,jint port){
    if(running) return -9; const char*d=(*e)->GetStringUTFChars(e,dir,0),*u=(*e)->GetStringUTFChars(e,data,0);
    static const char*n[]={"kernel-qemu","ramdisk.img","system.img"}; for(int i=0;i<3;i++) snprintf(paths[i],512,"%s/%s",d,n[i]); snprintf(paths[3],512,"%s",u);
    (*e)->ReleaseStringUTFChars(e,dir,d); (*e)->ReleaseStringUTFChars(e,data,u);
    cfg.kernel=paths[0];cfg.ramdisk=paths[1];cfg.system=paths[2];cfg.userdata=paths[3];cfg.cache=NULL;{ static char sdp[520]; snprintf(sdp,520,"%s.sd",paths[3]); cfg.sdcard=sdp; }cfg.width=w;cfg.height=h;cfg.tzmin=tz;cfg.verbose=1; net_http_proxy_port=port; m3_on_modem=on_modem;
    int r=m3_boot(); if(r) return r; m3_paused=0; running=1; pthread_create(&th,NULL,run,NULL); return 0; }
F(void,shutdown)(JNIEnv*e,jclass c){ if(!running) return; m3_quit=1; m3_wake(); pthread_join(th,NULL); running=0; m3_shutdown(); }
F(void,pause)(JNIEnv*e,jclass c,jboolean p){ m3_paused=p; if(p) m3_sync(); }
F(void,key)(JNIEnv*e,jclass c,jint k,jboolean d){ m3_key(k,d); }
F(void,touch)(JNIEnv*e,jclass c,jint x,jint y,jboolean d){ m3_touch(x,y,d); }
F(void,battery)(JNIEnv*e,jclass c,jint p,jboolean ch){ m3_battery(p,ch); }
F(void,redraw)(JNIEnv*e,jclass c){ m3_redraw(); }
F(void,call)(JNIEnv*e,jclass c,jstring s){ const char*n=(*e)->GetStringUTFChars(e,s,0); m3_call(n); (*e)->ReleaseStringUTFChars(e,s,n); }
F(jboolean,frame)(JNIEnv*e,jclass c,jobject bmp){ AndroidBitmapInfo i; void*p; if(!running||AndroidBitmap_getInfo(e,bmp,&i)||(int)i.width!=cfg.width||(int)i.height!=cfg.height) return 0; if(AndroidBitmap_lockPixels(e,bmp,&p)) return 0; int r=m3_frame(p,i.stride/4,0); AndroidBitmap_unlockPixels(e,bmp); return r; }
F(jint,audio)(JNIEnv*e,jclass c,jshortArray a,jint frames){ s16 b[2048]; if(frames>1024) frames=1024; int g=m3_audio_pull(b,frames); (*e)->SetShortArrayRegion(e,a,0,frames*2,b); return g; }
F(jstring,event)(JNIEnv*e,jclass c){ jstring r=NULL; pthread_mutex_lock(&emx); if(eh!=et){ r=(*e)->NewStringUTF(e,evs[et]); et=(et+1)%8; } pthread_mutex_unlock(&emx); return r; }
