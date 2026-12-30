/* m3droid: ARM926EJ-S + Goldfish emulator for the Android m3 (2007) images */
#pragma once
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
#define likely(x) __builtin_expect(!!(x),1)
#define unlikely(x) __builtin_expect(!!(x),0)
#define TLBN 512
#define NOTAG 0xffffffffu

typedef struct { u32 tag; u32 pad; uintptr_t add; } Tlb;
typedef struct Insn { void *h; u32 imm; u8 rd, rn, rm, rs; u16 op, off; u8 cond, sh; u16 x; } Insn;
typedef struct { u32 tag; u32 pad; Insn *code; } XTlb;

typedef struct Cpu {
    u32 r[16];
    u32 nf, zf, cf, vf;            /* N: bit31 of nf, Z: zf==0, C: 0/1, V: bit31 of vf */
    u32 qf, cpsr_ctl;              /* I,F,mode bits (T kept in thumb) */
    u32 thumb;
    s32 budget;
    u32 irq;                       /* line level */
    u32 fault, far_, fsr;
    Tlb *rt, *wt; XTlb *xt;
    u32 bank_r13[6], bank_r14[6], spsr[6], fiq_r[5], usr_r[5];
    u32 c1, c2, c3, c5d, c5i, c6, c13;
    u8 *ram; u32 ramsize;
    Insn **pg[2];                  /* decoded pages: [thumb][pfn] */
    u8 *iscode; u16 *wcount;
    Tlb rtlb[2][TLBN], wtlb[2][TLBN];
    XTlb xtlb[2][2][TLBN];         /* [priv][thumb] */
    u64 insns, polls;
} Cpu;

extern Cpu cpu;
void cpu_init(u32 ramsize);
void cpu_run(void);                /* returns when m3_quit is set */
void phys_dirty(u32 pa, u32 len);  /* after device writes to RAM */
extern volatile int m3_quit;

/* guest virtual access for devices; 0 on success */
int guest_copy_in(void *dst, u32 va, u32 len);
int guest_copy_out(u32 va, const void *src, u32 len);

/* devices */
void dev_init(void);
u32  io_read(u32 pa, int size);
void io_write(u32 pa, u32 v, int size);
void dev_poll(void);               /* called periodically from CPU loop */
void dev_wfi(void);
u64  now_ns(void);
void irq_set(int n, int level);

typedef struct {
    const char *kernel, *ramdisk, *system, *userdata, *cache, *sdcard;
    int width, height; int verbose; int tzmin;
} M3Config;
extern M3Config cfg;
int  m3_boot(void);
void m3_key(int code, int down);
void m3_touch(int x, int y, int down);
int  m3_frame(void *dst, int stride_px, int argb); /* 1 if changed */
void m3_battery(int pct, int charging);
void m3_call(const char *num);
void m3_sms(const char *num, const char *text);
int  m3_audio_pull(s16 *dst, int frames);
void m3_wake(void);
void m3_shutdown(void); void m3_sync(void); void m3_redraw(void);
extern volatile int m3_paused;
void m3_log(const char *fmt, ...);
extern void (*m3_on_modem)(const char *ev);

/* net */
void net_init(void);
void net_guest_tx(const u8 *p, int len);
int  net_fds(void *pollfds, int max);
void net_poll(void);
int  smc_rx(const u8 *p, int len);
int  smc_can_rx(void);
extern int net_http_proxy_port;    /* if nonzero, guest TCP :80 goes to 127.0.0.1:port */
