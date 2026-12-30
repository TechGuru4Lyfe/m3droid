#include "m3.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

Cpu cpu; volatile int m3_quit;
#define C (&cpu)

/* ---------- mode / psr ---------- */
static int bank(u32 m){ switch(m&31){case 0x11:return 1;case 0x12:return 2;case 0x13:return 3;case 0x17:return 4;case 0x1b:return 5;default:return 0;} }
static void set_tlbs(void){ int p=(C->cpsr_ctl&31)!=0x10; C->rt=C->rtlb[p]; C->wt=C->wtlb[p]; C->xt=C->xtlb[p][C->thumb]; }
static u32 get_cpsr(void){ return (C->nf&0x80000000u)|((C->zf==0)<<30)|(C->cf<<29)|((C->vf>>31)<<28)|(C->qf<<27)|(C->thumb<<5)|C->cpsr_ctl; }
static void set_mode(u32 m){
    int o=bank(C->cpsr_ctl), n=bank(m); u32 om=C->cpsr_ctl&31;
    if(o!=n){ C->bank_r13[o]=C->r[13]; C->bank_r14[o]=C->r[14];
        if(om==0x11){ memcpy(C->fiq_r,C->r+8,20); memcpy(C->r+8,C->usr_r,20); }
        else if((m&31)==0x11){ memcpy(C->usr_r,C->r+8,20); memcpy(C->r+8,C->fiq_r,20); }
        C->r[13]=C->bank_r13[n]; C->r[14]=C->bank_r14[n]; }
    C->cpsr_ctl=(C->cpsr_ctl&~31u)|(m&31);
}
static void set_flags(u32 v){ C->nf=v; C->zf=!((v>>30)&1); C->cf=(v>>29)&1; C->vf=(v<<3); C->qf=(v>>27)&1; }
static void set_cpsr(u32 v){ set_flags(v); set_mode(v&31); C->cpsr_ctl=v&0xdf; C->thumb=(v>>5)&1; set_tlbs(); C->budget=0; }
static void exc(u32 mode,u32 vec,u32 lr){
    u32 s=get_cpsr(); set_mode(mode); C->spsr[bank(mode)]=s; C->r[14]=lr;
    C->cpsr_ctl|=0x80; C->thumb=0; C->r[15]=((C->c1&0x2000)?0xffff0000u:0)+vec; set_tlbs();
}

/* ---------- mmu ---------- */
static void tlb_flush(void){
    for(int p=0;p<2;p++) for(int i=0;i<TLBN;i++){ C->rtlb[p][i].tag=C->wtlb[p][i].tag=NOTAG; C->xtlb[p][0][i].tag=C->xtlb[p][1][i].tag=NOTAG; }
}
static void wtlb_flush(void){ for(int p=0;p<2;p++) for(int i=0;i<TLBN;i++) C->wtlb[p][i].tag=NOTAG; }
static inline u32 rdphys(u32 pa){ return pa+4<=C->ramsize? *(u32*)(C->ram+pa):0; }
/* returns 0 ok; else FSR status */
static u32 walk(u32 va,int wr,int priv,u32*pa,int*cacheable){
    *cacheable=1;
    if(!(C->c1&1)){ *pa=va; return 0; }
    if(va<0x02000000) va+=C->c13&0xfe000000;
    u32 l1=rdphys((C->c2&0xffffc000)+((va>>20)<<2)); u32 dom=(l1>>5)&15, ap, sec=0;
    u32 dac=(C->c3>>(dom*2))&3;
    switch(l1&3){
    case 0: return 5;
    case 2: sec=1; ap=(l1>>10)&3; *pa=(l1&0xfff00000)|(va&0xfffff); if(dac==0||dac==2) return 9|dom<<4; break;
    default: {
        u32 l2a=(l1&3)==1? (l1&0xfffffc00)+((va>>10)&0x3fc) : (l1&0xfffff000)+((va>>8)&0xffc);
        u32 l2=rdphys(l2a);
        if(!(l2&3)) return 7|dom<<4;
        if(dac==0||dac==2) return 11|dom<<4;
        switch(l2&3){
        case 1: *pa=(l2&0xffff0000)|(va&0xffff); ap=(l2>>(4+((va>>13)&6)))&3; break;
        case 2: *pa=(l2&0xfffff000)|(va&0xfff); ap=(l2>>(4+((va>>9)&6)))&3; { u32 a=(l2>>4)&255; if(a!=(a&3)*0x55) *cacheable=0; } break;
        default:*pa=(l2&0xfffffc00)|(va&0x3ff); ap=(l2>>4)&3; *cacheable=0; }
        }
    }
    if(dac==3) return 0;
    int ok; switch(ap){
    case 0: { u32 sr=(C->c1>>8)&3; ok= !wr && (sr==1? priv : sr==2); } break;
    case 1: ok=priv; break;
    case 2: ok=priv||!wr; break;
    default: ok=1; }
    return ok?0:(sec?13:15)|dom<<4;
}
static void daf(u32 va,u32 fsr){ C->fault=1; C->far_=va; C->fsr=fsr; }

static void *H_dec;
static void code_clear_all(u32 pfn){
    for(int t=0;t<2;t++){ Insn*p=C->pg[t][pfn]; if(p) for(int i=0;i<(t?2048:1024);i++) p[i].h=H_dec; }
    C->iscode[pfn]=0; C->wcount[pfn]=0;
}
static void code_write(u32 pa,int size){
    u32 pfn=pa>>12, o=pa&0xfff;
    if(++C->wcount[pfn]>200){ code_clear_all(pfn); return; }
    if(C->pg[0][pfn]) C->pg[0][pfn][o>>2].h=H_dec;
    if(C->pg[1][pfn]){ C->pg[1][pfn][o>>1].h=H_dec; if(size==4) C->pg[1][pfn][(o>>1)|1].h=H_dec; }
}
void phys_dirty(u32 pa,u32 len){ if(!len) return; for(u32 p=pa>>12;p<=(pa+len-1)>>12;p++) if(p<(C->ramsize>>12)&&C->iscode[p]) code_clear_all(p); }

static u32 slow_read(u32 va,int size,int priv){
    if(va&(size-1)){ u32 v=0; for(int i=0;i<size;i++){ v|=slow_read(va+i,1,priv)<<(8*i); if(C->fault) return 0; } return v; }
    u32 pa; int ca; u32 f=walk(va,0,priv,&pa,&ca); if(f){ daf(va,f); return 0; }
    if(pa<C->ramsize){
        if(ca){ Tlb*t=&C->rtlb[priv][(va>>12)&(TLBN-1)]; t->tag=va&0xfffff000; t->add=(uintptr_t)C->ram+(pa&~0xfffu)-(uintptr_t)(va&~0xfffu); }
        u8*h=C->ram+pa; return size==4?*(u32*)h:size==2?*(u16*)h:*h;
    }
    if(pa>=0xff000000u) return io_read(pa,size);
    return 0;
}
static void slow_write(u32 va,u32 v,int size,int priv){
    if(va&(size-1)){ /* probe last byte first so the store is restartable */
        u32 pa; int ca; u32 f=walk(va+size-1,1,priv,&pa,&ca); if(f){ daf(va+size-1,f); return; }
        for(int i=0;i<size;i++){ slow_write(va+i,(v>>(8*i))&255,1,priv); if(C->fault) return; } return; }
    u32 pa; int ca; u32 f=walk(va,1,priv,&pa,&ca); if(f){ daf(va,f|0x000); return; }
    if(pa<C->ramsize){
        if(C->iscode[pa>>12]) code_write(pa,size);
        else if(ca){ Tlb*t=&C->wtlb[priv][(va>>12)&(TLBN-1)]; t->tag=va&0xfffff000; t->add=(uintptr_t)C->ram+(pa&~0xfffu)-(uintptr_t)(va&~0xfffu); }
        u8*h=C->ram+pa; if(size==4)*(u32*)h=v; else if(size==2)*(u16*)h=v; else *h=v; return;
    }
    if(pa>=0xff000000u) io_write(pa,v,size);
}
int guest_copy_in(void*d,u32 va,u32 len){ u8*p=d; while(len){ u32 pa;int c; if(walk(va,0,1,&pa,&c)||pa>=C->ramsize) return -1; u32 n=4096-(va&4095); if(n>len)n=len; memcpy(p,C->ram+pa,n); p+=n;va+=n;len-=n; } return 0; }
int guest_copy_out(u32 va,const void*s,u32 len){ const u8*p=s; while(len){ u32 pa;int c; if(walk(va,0,1,&pa,&c)||pa>=C->ramsize) return -1; u32 n=4096-(va&4095); if(n>len)n=len; memcpy(C->ram+pa,p,n); phys_dirty(pa,n); p+=n;va+=n;len-=n; } return 0; }

/* ---------- helpers ---------- */
static inline u32 ror(u32 v,int n){ n&=31; return n?(v>>n)|(v<<(32-n)):v; }
/* shift by immediate; encoding 0 for LSR/ASR = 32, ROR 0 = RRX */
static inline u32 shimm(u32 v,int ty,int n,u32*c){
    switch(ty){
    case 0: if(n){ *c=(v>>(32-n))&1; v<<=n; } return v;
    case 1: if(!n){ *c=v>>31; return 0; } *c=(v>>(n-1))&1; return v>>n;
    case 2: if(!n){ *c=v>>31; return (s32)v>>31; } *c=((s32)v>>(n-1))&1; return (s32)v>>n;
    default: if(!n){ u32 o=*c; *c=v&1; return (v>>1)|(o<<31); } *c=(v>>(n-1))&1; return ror(v,n);
    }
}
static inline u32 shreg(u32 v,int ty,u32 n,u32*c){
    n&=255; if(!n) return v;
    switch(ty){
    case 0: if(n<32){ *c=(v>>(32-n))&1; return v<<n; } *c=n==32?v&1:0; return 0;
    case 1: if(n<32){ *c=(v>>(n-1))&1; return v>>n; } *c=n==32?v>>31:0; return 0;
    case 2: if(n<32){ *c=((s32)v>>(n-1))&1; return (s32)v>>n; } *c=v>>31; return (s32)v>>31;
    default: n&=31; if(!n){ *c=v>>31; return v; } *c=(v>>(n-1))&1; return ror(v,n);
    }
}
static inline int cond_ok(int c){
    u32 n=C->nf>>31,z=C->zf==0,cc=C->cf,v=C->vf>>31;
    switch(c){ case 0:return z;case 1:return !z;case 2:return cc;case 3:return !cc;case 4:return n;case 5:return !n;case 6:return v;case 7:return !v;
    case 8:return cc&&!z;case 9:return !cc||z;case 10:return n==v;case 11:return n!=v;case 12:return !z&&n==v;case 13:return z||n!=v; } return 1;
}

/* ---------- opcode list ---------- */
#define DPOPS(X) X(AND) X(EOR) X(SUB) X(RSB) X(ADD) X(ADC) X(SBC) X(RSC) X(TST) X(TEQ) X(CMP) X(CMN) X(ORR) X(MOV) X(BIC) X(MVN)
#define LSOPS(X) X(LDR) X(STR) X(LDRB) X(STRB) X(LDRH) X(STRH) X(LDRSB) X(LDRSH)
#define DPE(n) OP_##n##_i,OP_##n##_r,OP_##n##_s,OP_##n##S_i,OP_##n##S_r,OP_##n##S_s,
#define LSE(n) OP_##n##_oi,OP_##n##_or,OP_##n##_pi,OP_##n##_pr,OP_##n##_qi,OP_##n##_qr,
#define MISC(X) X(dec) X(pageend) X(cond) X(pc) X(undef) X(nop) X(dpc) X(b) X(bl) X(blx) X(bin) X(blin) X(bx) X(blxr) X(bcin) X(bc) \
  X(ldrlit) X(ldrpc) X(ldst_t) X(ldrd) X(ldm) X(stm) X(mul) X(muls) X(mla) X(mull) X(swp) X(mrs) X(msr) X(clz) X(qadd) X(smla) X(swi) X(cp15) X(bkpt) \
  X(adr) X(tblh) X(tbll) X(tblx) X(ldmret)
#define ME(n) OP_##n,
enum { MISC(ME) DPOPS(DPE) LSOPS(LSE) OP_N };
static void *tab[OP_N];

/* ---------- decoder ---------- */
static void decode_arm(Insn*i,u32 w,u32 off){
    u32 cond=w>>28, rn=(w>>16)&15, rd=(w>>12)&15, rs=(w>>8)&15, rm=w&15; int op=OP_undef, pc=0;
    i->off=off; i->imm=w; i->rd=rd; i->rn=rn; i->rm=rm; i->rs=rs; i->sh=0; i->x=0; i->cond=cond;
    if(cond==15){
        i->cond=14;
        if((w&0x0e000000)==0x0a000000){ op=OP_blx; i->imm=off+8+((s32)(w<<8)>>6)+((w>>23)&2); }
        else if((w&0x0d70f000)==0x0550f000) op=OP_nop; /* PLD */
        goto out;
    }
    switch((w>>25)&7){
    case 0:
        if((w&0x90)==0x90){
            if((w&0x60)==0){
                if((w&0x0fc00000)==0){ i->rd=rn; i->rn=rd; op=(w&(1<<21))?OP_mla:(w&(1<<20))?OP_muls:OP_mul; i->x=(w>>20)&1; }
                else if((w&0x0f800000)==0x00800000) op=OP_mull;
                else if((w&0x0fb00ff0)==0x01000090) op=OP_swp;
                pc=0; goto out;
            }
            int P=(w>>24)&1,U=(w>>23)&1,I=(w>>22)&1,W=(w>>21)&1,L=(w>>20)&1,sh=(w>>5)&3; u32 im=rs<<4|rm;
            if(!L&&sh>=2){ op=OP_ldrd; pc=rn==15||(!I&&rm==15); goto out; }
            int k = L? (sh==1?OP_LDRH_oi:sh==2?OP_LDRSB_oi:OP_LDRSH_oi) : OP_STRH_oi;
            if(I) i->imm=U?im:-im; else { i->sh=0; i->x=!U; i->rs=0; }
            op=k+(P?(W?2:0):4)+(I?0:1); pc=rn==15||(!I&&rm==15)||rd==15; goto out;
        }
        if((w&0x01900000)==0x01000000){ /* misc */
            if((w&0x0fbf0fff)==0x010f0000) op=OP_mrs;
            else if((w&0x0fb0fff0)==0x0120f000) op=OP_msr;
            else if((w&0x0ffffff0)==0x012fff10||(w&0x0ffffff0)==0x012fff20){ op=OP_bx; pc=rm==15; }
            else if((w&0x0ffffff0)==0x012fff30) op=OP_blxr;
            else if((w&0x0fff0ff0)==0x016f0f10) op=OP_clz;
            else if((w&0x0f900ff0)==0x01000050) op=OP_qadd;
            else if((w&0x0f900090)==0x01000080) op=OP_smla;
            else if((w&0x0ff000f0)==0x01200070) op=OP_bkpt;
            goto out;
        } /* fallthrough */
    case 1: {
        int o=(w>>21)&15,S=(w>>20)&1;
        if((w&(1<<25))&&(w&0x01900000)==0x01000000){ if((w&0x0fb0f000)==0x0320f000) op=(w&0xf0000)?OP_msr:OP_nop; goto out; }
        int k; if(w&(1<<25)){ int r=rs*2; i->imm=ror(w&255,r); i->sh=r!=0; k=0; pc=rn==15; }
        else if(!(w&0xff0)){ k=1; pc=rn==15||rm==15; }
        else { k=2; i->sh=(w>>5)&3; if(w&16){ i->x=1; } else { i->x=0; i->rs=(w>>7)&31; } pc=rn==15||rm==15; }
        if(rd==15&&(o<8||o>11)){ op=OP_dpc; i->imm=w; pc=1; goto out; }
        op=OP_AND_i+o*6+S*3+k; goto out; }
    case 3: if(w&16) goto out; /* fallthrough */
    case 2: {
        int R=(w>>25)&1,P=(w>>24)&1,U=(w>>23)&1,B=(w>>22)&1,W=(w>>21)&1,L=(w>>20)&1; u32 im=w&0xfff;
        pc=rn==15||(R&&rm==15)||(!L&&rd==15);
        if(!P&&W){ op=OP_ldst_t; goto out; }
        if(L&&!B&&rd==15){ op=OP_ldrpc; goto out; }
        if(!R&&P&&!W&&rn==15&&L&&!B){ op=OP_ldrlit; i->imm=off+8+(U?im:-im); pc=0; goto out; }
        if(R){ i->sh=(w>>5)&3; i->rs=(w>>7)&31; i->x=!U; } else i->imm=U?im:-im;
        op=OP_LDR_oi+(B?12:0)+(L?0:6)+(P?(W?2:0):4)+R; goto out; }
    case 4: op=(w&(1<<20))?((w&0x8000)&&(w&(1<<22))?OP_ldmret:OP_ldm):OP_stm; pc=1; goto out;
    case 5: { u32 t=off+8+((s32)(w<<8)>>6); int L=(w>>24)&1; i->imm=t;
        if(t<4096){ i->imm=t>>2; op=L?OP_blin:cond==14?OP_bin:OP_bcin; } else op=L?OP_bl:cond==14?OP_b:OP_bc;
        i->x=0; if(op==OP_bcin||op==OP_bc){ i->op=op; i->h=tab[op]; return; } goto out; }
    case 6: goto out;
    case 7: if(w&(1<<24)) op=OP_swi; else if((w&0x0f000f10)==0x0e000f10) op=OP_cp15; goto out;
    }
out:
    i->op=op; i->h=tab[i->cond!=14?OP_cond:pc?OP_pc:op];
}
static void decode_thumb(Insn*i,u32 w,u32 off){
    int op=OP_undef,pc=0; u32 a=w&7,b=(w>>3)&7,c=(w>>6)&7,d=(w>>8)&7,im8=w&255;
    i->off=off; i->imm=0; i->rd=a; i->rn=b; i->rm=c; i->rs=0; i->sh=0; i->x=0; i->cond=14;
    switch(w>>13){
    case 0:
        if((w>>11&3)==3){ int k=(w>>9)&3; op=(k&1?OP_SUBS_i:OP_ADDS_i)+(k&2?0:1); i->imm=c; }
        else { i->rm=b; i->sh=(w>>11)&3; i->rs=(w>>6)&31; op=(i->sh==0&&i->rs==0)?OP_MOVS_r:OP_MOVS_s; }
        break;
    case 1: { static const u16 k[4]={OP_MOVS_i,OP_CMPS_i,OP_ADDS_i,OP_SUBS_i}; op=k[(w>>11)&3]; i->rd=i->rn=d; i->imm=im8; } break;
    case 2:
        if((w>>10)==0x10){ i->rn=a; i->rm=b; 
            switch((w>>6)&15){
            case 0:op=OP_ANDS_r;break;case 1:op=OP_EORS_r;break;
            case 2:case 3:case 4:case 7: op=OP_MOVS_s; i->rm=a; i->rs=b; i->x=1; { int k=(w>>6)&15; i->sh=k==2?0:k==3?1:k==4?2:3; } break;
            case 5:op=OP_ADCS_r;break;case 6:op=OP_SBCS_r;break;case 8:op=OP_TSTS_r;break;
            case 9:op=OP_RSBS_i;i->rn=b;i->imm=0;break;
            case 10:op=OP_CMPS_r;break;case 11:op=OP_CMNS_r;break;case 12:op=OP_ORRS_r;break;
            case 13:op=OP_muls;i->rm=a;i->rs=b;break;case 14:op=OP_BICS_r;break;case 15:op=OP_MVNS_r;break; }
        } else if((w>>10)==0x11){ int h=a|((w>>4)&8), m=(w>>3)&15; pc=h==15||m==15; i->rd=i->rn=h; i->rm=m;
            switch((w>>8)&3){
            case 0: op=OP_ADD_r; if(h==15){ op=OP_dpc; i->imm=0xe080f000|15<<16|m; } break;
            case 1: op=OP_CMPS_r; break;
            case 2: op=OP_MOV_r; if(h==15){ op=OP_dpc; i->imm=0xe1a0f000|m; } break;
            case 3: op=(w&0x80)?OP_blxr:OP_bx; break; }
        } else if((w>>11)==9){ op=OP_ldrlit; i->rd=d; i->imm=((off+4)&~3u)+im8*4; }
        else { static const u16 k[8]={OP_STR_or,OP_STRH_or,OP_STRB_or,OP_LDRSB_or,OP_LDR_or,OP_LDRH_or,OP_LDRB_or,OP_LDRSH_or}; op=k[(w>>9)&7]; }
        break;
    case 3: { u32 o=(w>>6)&31; int B=(w>>12)&1,L=(w>>11)&1; i->imm=B?o:o*4; op=B?(L?OP_LDRB_oi:OP_STRB_oi):(L?OP_LDR_oi:OP_STR_oi); } break;
    case 4: if(w&0x1000){ i->rd=d; i->rn=13; i->imm=im8*4; op=(w&0x800)?OP_LDR_oi:OP_STR_oi; }
            else { i->imm=((w>>6)&31)*2; op=(w&0x800)?OP_LDRH_oi:OP_STRH_oi; } break;
    case 5: if(!(w&0x1000)){ i->rd=d; if(w&0x800){ op=OP_ADD_i; i->rn=13; i->imm=im8*4; } else { op=OP_adr; i->imm=((off+4)&~3u)+im8*4; } }
            else if((w&0xff00)==0xb000){ op=OP_ADD_i; i->rd=i->rn=13; i->imm=(w&0x80)?-((w&127)*4):(w&127)*4; }
            else if((w&0xfe00)==0xb400){ op=OP_stm; i->rn=13; i->imm=0xe92d0000|im8|((w&0x100)?0x4000:0); }
            else if((w&0xfe00)==0xbc00){ op=OP_ldm; i->rn=13; i->imm=0xe8bd0000|im8|((w&0x100)?0x8000:0); }
            else if((w&0xff00)==0xbe00) op=OP_bkpt; break;
    case 6: if(!(w&0x1000)){ i->rn=d; if(w&0x800){ op=OP_ldm; i->imm=0xe8900000|((im8>>d&1)?0:1<<21)|d<<16|im8; } else { op=OP_stm; i->imm=0xe8a00000|d<<16|im8; } }
            else { int cc=(w>>8)&15; if(cc==15) op=OP_swi; else if(cc!=14){ u32 t=off+4+((s32)(s8)im8)*2; i->cond=cc; i->imm=t; if(t<4096){ i->imm=t>>1; op=OP_bcin; } else op=OP_bc; i->op=op; i->h=tab[op]; return; } } break;
    case 7: switch((w>>11)&3){
            case 0: { u32 t=off+4+((s32)(w<<21)>>20); i->imm=t; if(t<4096){ i->imm=t>>1; op=OP_bin; } else op=OP_b; } break;
            case 1: op=OP_tblx; i->imm=(w&0x7ff)*2; break;
            case 2: op=OP_tblh; i->imm=off+4+((s32)(w<<21)>>9); break;
            case 3: op=OP_tbll; i->imm=(w&0x7ff)*2; break; } break;
    }
    i->op=op; i->h=tab[pc?OP_pc:op];
}

static Insn *code_page(u32 pfn,int t){
    Insn*p=C->pg[t][pfn]; if(p) return p;
    int n=t?2048:1024; p=malloc((n+1)*sizeof(Insn));
    for(int i=0;i<n;i++) p[i].h=H_dec;
    p[n].h=tab[OP_pageend]; p[n].off=4096; p[n].op=OP_pageend;
    return C->pg[t][pfn]=p;
}
static Insn *fetch_page(u32 va){ /* returns decoded page or NULL with fault */
    int priv=(C->cpsr_ctl&31)!=0x10; XTlb*x=&C->xt[(va>>12)&(TLBN-1)];
    if(likely(x->tag==(va&~0xfffu))) return x->code;
    u32 pa;int ca; u32 f=walk(va,0,priv,&pa,&ca);
    if(f){ C->fsr=f; C->far_=va; return NULL; }
    if(pa>=C->ramsize){ C->fsr=8; C->far_=va; return NULL; }
    Insn*p=code_page(pa>>12,C->thumb); x->tag=va&~0xfffu; x->code=p; return p;
}

static u32 cp15_read(u32 w){
    int cn=(w>>16)&15,cm=w&15,o2=(w>>5)&7;
    switch(cn){
    case 0: return o2==1?0x1dd20d2:o2==2?0:0x41069265;
    case 1: return C->c1; case 2: return C->c2; case 3: return C->c3;
    case 5: return o2==1?C->c5i:C->c5d; case 6: return C->c6;
    case 7: if((cm==10||cm==14)&&o2==3) return 0x40000000; return 0;
    case 13: return C->c13; }
    return 0;
}
static void cp15_write(u32 w,u32 v){
    int cn=(w>>16)&15,cm=w&15,o2=(w>>5)&7;
    switch(cn){
    case 1: C->c1=v; tlb_flush(); break; case 2: C->c2=v; tlb_flush(); break; case 3: if(C->c3!=v){ C->c3=v; tlb_flush(); } break;
    case 5: if(o2==1)C->c5i=v; else C->c5d=v; break; case 6: C->c6=v; break;
    case 7: if(cm==0&&o2==4) dev_wfi(); break;
    case 8: if(o2==1){ u32 k=(v>>12)&(TLBN-1); for(int p=0;p<2;p++){ C->rtlb[p][k].tag=C->wtlb[p][k].tag=C->xtlb[p][0][k].tag=C->xtlb[p][1][k].tag=NOTAG; } } else tlb_flush(); break;
    case 13: C->c13=v; tlb_flush(); break; }
}
static u32 *user_reg(int n){ /* user bank view */
    int b=bank(C->cpsr_ctl);
    if(n>=13&&n<15&&b) return n==13?&C->bank_r13[0]:&C->bank_r14[0];
    if(n>=8&&n<13&&b==1) return &C->usr_r[n-8];
    return &C->r[n];
}

void cpu_init(u32 rs){
    memset(C,0,sizeof *C); C->ramsize=rs; C->ram=calloc(1,rs+4096);
    for(int t=0;t<2;t++) C->pg[t]=calloc(rs>>12,sizeof(Insn*));
    C->iscode=calloc(rs>>12,1); C->wcount=calloc(rs>>12,2);
    C->cpsr_ctl=0xd3; C->zf=1; tlb_flush(); set_tlbs();
    m3_quit=1; cpu_run(); m3_quit=0; /* first call only fills the label table */
}

void cpu_free(void){ for(int t=0;t<2;t++){ if(!C->pg[t]) continue; for(u32 i=0;i<C->ramsize>>12;i++) free(C->pg[t][i]); free(C->pg[t]); } free(C->iscode); free(C->wcount); free(C->ram); memset(C,0,sizeof *C); }

/* ---------- interpreter ---------- */
#define R(n) C->r[n]
#define NEXT do{ ip++; goto *ip->h; }while(0)
#define DAB goto dabort
#define LOADW(d,va) do{ u32 a_=(va); Tlb*t_=&C->rt[(a_>>12)&(TLBN-1)]; if(likely((a_&0xfffff003u)==t_->tag)) d=*(u32*)(t_->add+a_); else { d=slow_read(a_,4,PRIV); if(unlikely(C->fault)) DAB; } }while(0)
#define LOADH(d,va) do{ u32 a_=(va); Tlb*t_=&C->rt[(a_>>12)&(TLBN-1)]; if(likely((a_&0xfffff001u)==t_->tag)) d=*(u16*)(t_->add+a_); else { d=slow_read(a_,2,PRIV); if(unlikely(C->fault)) DAB; } }while(0)
#define LOADB(d,va) do{ u32 a_=(va); Tlb*t_=&C->rt[(a_>>12)&(TLBN-1)]; if(likely((a_&0xfffff000u)==t_->tag)) d=*(u8*)(t_->add+a_); else { d=slow_read(a_,1,PRIV); if(unlikely(C->fault)) DAB; } }while(0)
#define STOREW(va,v) do{ u32 a_=(va); Tlb*t_=&C->wt[(a_>>12)&(TLBN-1)]; if(likely((a_&0xfffff003u)==t_->tag)) *(u32*)(t_->add+a_)=(v); else { slow_write(a_,v,4,PRIV); if(unlikely(C->fault)) DAB; } }while(0)
#define STOREH(va,v) do{ u32 a_=(va); Tlb*t_=&C->wt[(a_>>12)&(TLBN-1)]; if(likely((a_&0xfffff001u)==t_->tag)) *(u16*)(t_->add+a_)=(v); else { slow_write(a_,(v)&0xffff,2,PRIV); if(unlikely(C->fault)) DAB; } }while(0)
#define STOREB(va,v) do{ u32 a_=(va); Tlb*t_=&C->wt[(a_>>12)&(TLBN-1)]; if(likely((a_&0xfffff000u)==t_->tag)) *(u8*)(t_->add+a_)=(v); else { slow_write(a_,(v)&0xff,1,PRIV); if(unlikely(C->fault)) DAB; } }while(0)
#define PRIV ((C->cpsr_ctl&31)!=0x10)
#define CURPC (pgva+ip->off)
#define ILEN (C->thumb?2:4)
#define JUMP(t) do{ npc=(t); goto jump; }while(0)

void cpu_run(void){
#define ML(n) tab[OP_##n]=&&L_##n;
#define DL(n) tab[OP_##n##_i]=&&L_##n##_i; tab[OP_##n##_r]=&&L_##n##_r; tab[OP_##n##_s]=&&L_##n##_s; tab[OP_##n##S_i]=&&L_##n##S_i; tab[OP_##n##S_r]=&&L_##n##S_r; tab[OP_##n##S_s]=&&L_##n##S_s;
#define LL(n) tab[OP_##n##_oi]=&&L_##n##_oi; tab[OP_##n##_or]=&&L_##n##_or; tab[OP_##n##_pi]=&&L_##n##_pi; tab[OP_##n##_pr]=&&L_##n##_pr; tab[OP_##n##_qi]=&&L_##n##_qi; tab[OP_##n##_qr]=&&L_##n##_qr;
    if(!H_dec){ MISC(ML) DPOPS(DL) LSOPS(LL) H_dec=tab[OP_dec]; }
    Insn *base=NULL,*ip=NULL; u32 pgva=0,npc=C->r[15];
    if(m3_quit) return;
jump:
    if(unlikely(--C->budget<0)) goto poll;
jump2:
    npc&=C->thumb?~1u:~3u;
    base=fetch_page(npc);
    if(unlikely(!base)){ C->c5i=C->fsr; C->c6=C->far_; exc(0x17,0xc,npc+4); npc=C->r[15]; goto jump2; }
    pgva=npc&~0xfffu; ip=base+((npc&0xfff)>>(C->thumb?1:2));
    goto *ip->h;
poll:
    C->r[15]=npc; C->budget=6000; C->polls++;
    dev_poll();
    if(m3_quit) return;
    if(C->irq&&!(C->cpsr_ctl&0x80)){ exc(0x12,0x18,npc+4); npc=C->r[15]; }
    goto jump2;
dabort:
    C->fault=0; C->c5d=C->fsr; C->c6=C->far_; npc=CURPC; exc(0x17,0x10,npc+8); npc=C->r[15]; goto jump2;

L_dec: {
    u32 off=(u32)(ip-base)<<(C->thumb?1:2), pa; int ca; walk(pgva+off,0,1,&pa,&ca);
    if(!C->iscode[pa>>12]){ C->iscode[pa>>12]=1; C->wcount[pa>>12]=0; wtlb_flush(); }
    if(C->thumb) decode_thumb(ip,*(u16*)(C->ram+pa),off); else decode_arm(ip,*(u32*)(C->ram+pa),off);
    goto *ip->h; }
L_pageend: npc=pgva+4096; goto jump2;
L_cond: if(!cond_ok(ip->cond)) NEXT; /* fallthrough */
L_pc: C->r[15]=CURPC+(C->thumb?4:8); goto *tab[ip->op];
L_undef: { u32 pc=CURPC; exc(0x1b,4,pc+ILEN); npc=C->r[15]; goto jump2; }
L_bkpt: C->c5i=2; { u32 pc=CURPC; exc(0x17,0xc,pc+4); npc=C->r[15]; goto jump2; }
L_swi: { u32 pc=CURPC; exc(0x13,8,pc+ILEN); npc=C->r[15]; goto jump2; }
L_nop: NEXT;

#define BUDGET(t) if(unlikely(--C->budget<0)){ npc=(t); goto poll; }
L_bin: BUDGET(pgva+(ip->imm<<(C->thumb?1:2))) ip=base+ip->imm; goto *ip->h;
L_bcin: if(!cond_ok(ip->cond)) NEXT; goto L_bin;
L_blin: C->r[14]=CURPC+4; goto L_bin;
L_b: JUMP(pgva+ip->imm);
L_bc: if(!cond_ok(ip->cond)) NEXT; JUMP(pgva+ip->imm);
L_bl: C->r[14]=CURPC+4; JUMP(pgva+ip->imm);
L_blx: C->r[14]=CURPC+4; C->thumb=1; set_tlbs(); JUMP(pgva+ip->imm);
L_bx: npc=R(ip->rm); if((npc&1)!=C->thumb){ C->thumb=npc&1; set_tlbs(); } goto jump;
L_blxr: npc=R(ip->rm); C->r[14]=(CURPC+ILEN)|C->thumb; if((npc&1)!=C->thumb){ C->thumb=npc&1; set_tlbs(); } goto jump;
L_tblh: C->r[14]=pgva+ip->imm; NEXT;
L_tbll: npc=C->r[14]+ip->imm; C->r[14]=(CURPC+2)|1; goto jump;
L_tblx: npc=(C->r[14]+ip->imm)&~3u; C->r[14]=(CURPC+2)|1; C->thumb=0; set_tlbs(); goto jump;
L_adr: R(ip->rd)=pgva+ip->imm; NEXT;
L_ldrlit: { u32 v; LOADW(v,pgva+ip->imm); R(ip->rd)=v; NEXT; }

/* data processing */
#define NZ(x) C->nf=C->zf=(x)
#define O_i u32 b=ip->imm; if(ip->sh) c=b>>31;
#define O_r u32 b=R(ip->rm);
#define O_s u32 b= ip->x? shreg(R(ip->rm)+(ip->rm==15?4:0),ip->sh,R(ip->rs),&c) : shimm(R(ip->rm),ip->sh,ip->rs,&c);
#define LOGIC(n,expr,wr) \
 L_##n##_i:{ u32 c=C->cf; O_i u32 a=R(ip->rn),r=expr; (void)a;(void)c; if(wr) R(ip->rd)=r; NEXT; } \
 L_##n##_r:{ O_r u32 a=R(ip->rn),r=expr; (void)a; if(wr) R(ip->rd)=r; NEXT; } \
 L_##n##_s:{ u32 c=C->cf; O_s u32 a=R(ip->rn),r=expr; (void)a; if(wr) R(ip->rd)=r; NEXT; } \
 L_##n##S_i:{ u32 c=C->cf; O_i u32 a=R(ip->rn),r=expr; (void)a; if(wr) R(ip->rd)=r; NZ(r); C->cf=c; NEXT; } \
 L_##n##S_r:{ O_r u32 a=R(ip->rn),r=expr; (void)a; if(wr) R(ip->rd)=r; NZ(r); NEXT; } \
 L_##n##S_s:{ u32 c=C->cf; O_s u32 a=R(ip->rn),r=expr; (void)a; if(wr) R(ip->rd)=r; NZ(r); C->cf=c; NEXT; }
#define ADDF(x,y,ci) { u32 x_=x,y_=y; u64 s_=(u64)x_+y_+(ci); r=(u32)s_; C->cf=(u32)(s_>>32); C->vf=(x_^r)&(y_^r); NZ(r); }
#define ARITH(n,XX,YY,ci,wr) \
 L_##n##_i:{ u32 c=0; O_i (void)c; u32 a=R(ip->rn); (void)a; if(wr) R(ip->rd)=(XX)+(YY)+(ci); NEXT; } \
 L_##n##_r:{ O_r u32 a=R(ip->rn); (void)a; if(wr) R(ip->rd)=(XX)+(YY)+(ci); NEXT; } \
 L_##n##_s:{ u32 c=C->cf; O_s u32 a=R(ip->rn)+((ip->x&&ip->rn==15)?4:0); (void)a; if(wr) R(ip->rd)=(XX)+(YY)+(ci); NEXT; } \
 L_##n##S_i:{ u32 c=0; O_i (void)c; u32 a=R(ip->rn),r; ADDF(XX,YY,ci) if(wr) R(ip->rd)=r; NEXT; } \
 L_##n##S_r:{ O_r u32 a=R(ip->rn),r; ADDF(XX,YY,ci) if(wr) R(ip->rd)=r; NEXT; } \
 L_##n##S_s:{ u32 c=C->cf; O_s u32 a=R(ip->rn),r; ADDF(XX,YY,ci) if(wr) R(ip->rd)=r; NEXT; }
LOGIC(AND,a&b,1) LOGIC(EOR,a^b,1) LOGIC(TST,a&b,0) LOGIC(TEQ,a^b,0) LOGIC(ORR,a|b,1) LOGIC(MOV,b,1) LOGIC(BIC,a&~b,1) LOGIC(MVN,~b,1)
ARITH(SUB,a,~b,1,1) ARITH(RSB,b,~a,1,1) ARITH(ADD,a,b,0,1) ARITH(ADC,a,b,C->cf,1) ARITH(SBC,a,~b,C->cf,1) ARITH(RSC,b,~a,C->cf,1) ARITH(CMP,a,~b,1,0) ARITH(CMN,a,b,0,0)

L_dpc: { u32 w=ip->imm,a=R((w>>16)&15),b,c=C->cf,r; int o=(w>>21)&15;
    if(w&(1<<25)) b=ror(w&255,(w>>7)&30); else if(w&16) b=shreg(R(w&15),(w>>5)&3,R((w>>8)&15),&c); else b=shimm(R(w&15),(w>>5)&3,(w>>7)&31,&c);
    switch(o){ case 0:r=a&b;break;case 1:r=a^b;break;case 2:r=a-b;break;case 3:r=b-a;break;case 4:r=a+b;break;case 5:r=a+b+C->cf;break;case 6:r=a+~b+C->cf;break;case 7:r=b+~a+C->cf;break;
      case 12:r=a|b;break;case 13:r=b;break;case 14:r=a&~b;break;default:r=~b; }
    if(w&(1<<20)) set_cpsr(C->spsr[bank(C->cpsr_ctl)]);
    JUMP(r); }

/* loads & stores */
#define A_oi u32 ad=R(ip->rn)+ip->imm;
#define A_or u32 ad; { u32 c_=C->cf,o_=shimm(R(ip->rm),ip->sh,ip->rs,&c_); ad=R(ip->rn)+(ip->x?-o_:o_); }
#define A_qi u32 ad=R(ip->rn), nb=ad+ip->imm;
#define A_qr u32 ad=R(ip->rn), nb; { u32 c_=C->cf,o_=shimm(R(ip->rm),ip->sh,ip->rs,&c_); nb=ad+(ip->x?-o_:o_); }
#define LD(n,LOAD,cast) \
 L_##n##_oi:{ A_oi u32 v; LOAD(v,ad); R(ip->rd)=cast v; NEXT; } \
 L_##n##_or:{ A_or u32 v; LOAD(v,ad); R(ip->rd)=cast v; NEXT; } \
 L_##n##_pi:{ A_oi u32 v; LOAD(v,ad); R(ip->rn)=ad; R(ip->rd)=cast v; NEXT; } \
 L_##n##_pr:{ A_or u32 v; LOAD(v,ad); R(ip->rn)=ad; R(ip->rd)=cast v; NEXT; } \
 L_##n##_qi:{ A_qi u32 v; LOAD(v,ad); R(ip->rn)=nb; R(ip->rd)=cast v; NEXT; } \
 L_##n##_qr:{ A_qr u32 v; LOAD(v,ad); R(ip->rn)=nb; R(ip->rd)=cast v; NEXT; }
#define ST(n,STORE) \
 L_##n##_oi:{ A_oi STORE(ad,R(ip->rd)); NEXT; } \
 L_##n##_or:{ A_or STORE(ad,R(ip->rd)); NEXT; } \
 L_##n##_pi:{ A_oi STORE(ad,R(ip->rd)); R(ip->rn)=ad; NEXT; } \
 L_##n##_pr:{ A_or STORE(ad,R(ip->rd)); R(ip->rn)=ad; NEXT; } \
 L_##n##_qi:{ A_qi STORE(ad,R(ip->rd)); R(ip->rn)=nb; NEXT; } \
 L_##n##_qr:{ A_qr STORE(ad,R(ip->rd)); R(ip->rn)=nb; NEXT; }
LD(LDR,LOADW,) LD(LDRB,LOADB,) LD(LDRH,LOADH,) LD(LDRSB,LOADB,(s32)(s8)) LD(LDRSH,LOADH,(s32)(s16))
ST(STR,STOREW) ST(STRB,STOREB) ST(STRH,STOREH)

L_ldrpc: { u32 w=ip->imm,a=R(ip->rn),o,c=C->cf,v; if(w&(1<<25)) o=shimm(R(ip->rm),(w>>5)&3,(w>>7)&31,&c); else o=w&0xfff; if(!(w&(1<<23))) o=-o;
    u32 ad=(w&(1<<24))?a+o:a; LOADW(v,ad); if(!(w&(1<<24))||(w&(1<<21))) R(ip->rn)=a+o;
    if(v&1){ C->thumb=1; set_tlbs(); } JUMP(v); }
L_ldst_t: { u32 w=ip->imm,a=R(ip->rn),o,c=C->cf,v; if(w&(1<<25)) o=shimm(R(ip->rm),(w>>5)&3,(w>>7)&31,&c); else o=w&0xfff; if(!(w&(1<<23))) o=-o;
    int sz=(w&(1<<22))?1:4;
    if(w&(1<<20)){ v=slow_read(a,sz,0); if(C->fault) DAB; R(ip->rn)=a+o; R(ip->rd)=v; } else { slow_write(a,sz==1?R(ip->rd)&255:R(ip->rd),sz,0); if(C->fault) DAB; R(ip->rn)=a+o; }
    NEXT; }
L_ldrd: { u32 w=ip->imm,a=R(ip->rn),o=(w&(1<<22))?((w>>4)&0xf0)|(w&15):R(w&15); if(!(w&(1<<23))) o=-o; u32 ad=(w&(1<<24))?a+o:a; int rd=ip->rd&14;
    if((w>>5&3)==2){ u32 x,y; LOADW(x,ad); LOADW(y,ad+4); if(!(w&(1<<24))||(w&(1<<21))) R(ip->rn)=a+o; R(rd)=x; R(rd+1)=y; }
    else { STOREW(ad,R(rd)); STOREW(ad+4,R(rd+1)); if(!(w&(1<<24))||(w&(1<<21))) R(ip->rn)=a+o; }
    NEXT; }
L_ldm: { u32 w=ip->imm,l=w&0xffff,a=R(ip->rn),n=__builtin_popcount(l)*4,ad,v,tmp[16]; int P=(w>>24)&1,U=(w>>23)&1,k=0; u32 nb=U?a+n:a-n;
    ad=U?(P?a+4:a):(P?a-n:a-n+4); ad&=~3u;
    Tlb*t=&C->rt[(ad>>12)&(TLBN-1)];
    if(likely(ad==(ad&0xfffffffcu)&&(ad&~0xfffu)==t->tag&&((ad+n-4)&~0xfffu)==t->tag)){ u32*h=(u32*)(t->add+ad); 
        if(!(w&(1<<22))){ if(w&(1<<21)) R(ip->rn)=nb; for(u32 m=l;m;m&=m-1) R(__builtin_ctz(m))=*h++;
            if(l&0x8000){ v=C->r[15]; if((v&1)!=C->thumb){ C->thumb=v&1; set_tlbs(); } JUMP(v); } NEXT; }
        for(u32 m=l;m;m&=m-1) tmp[k++]=*h++; }
    else for(u32 m=l;m;m&=m-1,ad+=4){ LOADW(v,ad); tmp[k++]=v; }
    k=0; if(w&(1<<21)) R(ip->rn)=nb;
    if(w&(1<<22)){ for(u32 m=l;m;m&=m-1) *user_reg(__builtin_ctz(m))=tmp[k++]; NEXT; }
    for(u32 m=l;m;m&=m-1) R(__builtin_ctz(m))=tmp[k++];
    if(l&0x8000){ v=C->r[15]; if((v&1)!=C->thumb){ C->thumb=v&1; set_tlbs(); } JUMP(v); }
    NEXT; }
L_ldmret: { u32 w=ip->imm,l=w&0xffff,a=R(ip->rn),n=__builtin_popcount(l)*4,ad,v,tmp[16]; int P=(w>>24)&1,U=(w>>23)&1,k=0; u32 nb=U?a+n:a-n;
    ad=(U?(P?a+4:a):(P?a-n:a-n+4))&~3u;
    for(u32 m=l;m;m&=m-1,ad+=4){ LOADW(v,ad); tmp[k++]=v; }
    k=0; if(w&(1<<21)) R(ip->rn)=nb; for(u32 m=l;m;m&=m-1) R(__builtin_ctz(m))=tmp[k++];
    v=C->r[15]; set_cpsr(C->spsr[bank(C->cpsr_ctl)]); JUMP(v); }
L_stm: { u32 w=ip->imm,l=w&0xffff,a=R(ip->rn),n=__builtin_popcount(l)*4,ad; int P=(w>>24)&1,U=(w>>23)&1; u32 nb=U?a+n:a-n;
    ad=(U?(P?a+4:a):(P?a-n:a-n+4))&~3u;
    Tlb*t=&C->wt[(ad>>12)&(TLBN-1)];
    if(likely(!(w&(1<<22))&&(ad&~0xfffu)==t->tag&&((ad+n-4)&~0xfffu)==t->tag)){ u32*h=(u32*)(t->add+ad); for(u32 m=l;m;m&=m-1) *h++=R(__builtin_ctz(m)); }
    else for(u32 m=l;m;m&=m-1,ad+=4){ u32 v=(w&(1<<22))?*user_reg(__builtin_ctz(m)):R(__builtin_ctz(m)); STOREW(ad,v); }
    if(w&(1<<21)) R(ip->rn)=nb; NEXT; }

/* multiply etc. */
L_mul: R(ip->rd)=R(ip->rm)*R(ip->rs); NEXT;
L_muls: { u32 r=R(ip->rm)*R(ip->rs); R(ip->rd)=r; NZ(r); NEXT; }
L_mla: { u32 r=R(ip->rm)*R(ip->rs)+R(ip->rn); R(ip->rd)=r; if(ip->x) NZ(r); NEXT; }
L_mull: { u32 w=ip->imm; u64 r=(w&(1<<22))?(u64)((s64)(s32)R(ip->rm)*(s32)R(ip->rs)):(u64)R(ip->rm)*R(ip->rs);
    if(w&(1<<21)) r+=((u64)R(ip->rn)<<32)|R(ip->rd); R(ip->rd)=(u32)r; R(ip->rn)=r>>32; if(w&(1<<20)){ C->nf=r>>32; C->zf=(u32)r|(u32)(r>>32); } NEXT; }
L_swp: { u32 a=R(ip->rn),v,n=R(ip->rm); if(ip->imm&(1<<22)){ LOADB(v,a); STOREB(a,n); } else { LOADW(v,a); STOREW(a,n); } R(ip->rd)=v; NEXT; }
L_clz: { u32 v=R(ip->rm); R(ip->rd)=v?__builtin_clz(v):32; NEXT; }
#define SAT(x) ({ s64 q_=(x); if(q_>0x7fffffffLL){q_=0x7fffffff;C->qf=1;} else if(q_<-0x80000000LL){q_=-0x80000000LL;C->qf=1;} (s32)q_; })
L_qadd: { s64 m=(s32)R(ip->rm),n=(s32)R(ip->rn); u32 k=(ip->imm>>21)&3; if(k&2) n=SAT(n*2); R(ip->rd)=(k&1)?SAT(m-n):SAT(m+n); NEXT; }
L_smla: { u32 w=ip->imm; s32 m=(w&32)?(s32)R(ip->rm)>>16:(s16)R(ip->rm), s=(w&64)?(s32)R(ip->rs)>>16:(s16)R(ip->rs); int rd=ip->rn, rn=ip->rd;
    switch((w>>21)&3){
    case 0:{ s64 r=(s64)(m*s)+(s32)R(rn); if(r!=(s32)r) C->qf=1; R(rd)=(u32)r; } break;
    case 1:{ s32 p=(s32)(((s64)(s32)R(ip->rm)*s)>>16); if(w&32) R(rd)=p; else { s64 r=(s64)p+(s32)R(rn); if(r!=(s32)r) C->qf=1; R(rd)=(u32)r; } } break;
    case 2:{ u64 r=(((u64)R(rd)<<32)|R(rn))+(s64)(m*s); R(rn)=(u32)r; R(rd)=r>>32; } break;
    default: R(rd)=m*s; }
    NEXT; }
L_mrs: R(ip->rd)=(ip->imm&(1<<22))?C->spsr[bank(C->cpsr_ctl)]:get_cpsr(); NEXT;
L_msr: { u32 w=ip->imm,v=(w&(1<<25))?ror(w&255,(w>>7)&30):R(w&15),m=0; if(w&(1<<16)) m|=0xff; if(w&(1<<17)) m|=0xff00; if(w&(1<<18)) m|=0xff0000; if(w&(1<<19)) m|=0xff000000u;
    if(w&(1<<22)){ int b=bank(C->cpsr_ctl); C->spsr[b]=(C->spsr[b]&~m)|(v&m); NEXT; }
    if(!PRIV) m&=0xff000000u; m&=~0x20u; if(!(m&0xff)){ if(m&0xff000000u) set_flags(v); NEXT; }
    u32 o=get_cpsr(); set_cpsr((o&~m)|(v&m)); npc=CURPC+4;
    if(C->irq&&!(C->cpsr_ctl&0x80)) goto poll; C->budget=500; goto jump2; }
L_cp15: { u32 w=ip->imm; if(!PRIV) goto L_undef;
    if(w&(1<<20)){ u32 v=cp15_read(w); if(ip->rd==15) set_flags(v); else R(ip->rd)=v; NEXT; }
    int cn=(w>>16)&15; cp15_write(w,R(ip->rd)); if(cn==1||cn==2||cn==8||cn==13||cn==7){ if(cn==7&&(w&15)!=0) NEXT; npc=CURPC+4; if((w&15)==0&&cn==7) goto poll; goto jump2; } NEXT; }
}
