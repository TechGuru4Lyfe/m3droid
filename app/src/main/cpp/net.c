/* user-mode NAT: ARP, ICMP echo to gateway, DHCP-less static 10.0.2.x, UDP, TCP, DNS via getaddrinfo */
#define _GNU_SOURCE
#include "m3.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
int net_http_proxy_port;
#define GW 0x0a000202u
#define DNS 0x0a000203u
#define GUEST 0x0a00020fu
static u8 gmac[6]={0x52,0x54,0,0x12,0x34,0x56}; static const u8 hmac_[6]={0x52,0x55,10,0,2,2};
#define RQ 256
static struct { int len; u8 d[1540]; } rq[RQ]; static int rh,rt_;
static int rqspace(void){ return (rt_-rh-1+RQ)%RQ; }
static void flush(void){ while(rh!=rt_&&smc_rx(rq[rt_].d,rq[rt_].len)) rt_=(rt_+1)%RQ; }
static void send_eth(const u8*p,int len){ if(cfg.verbose>2) m3_log("rx %d et %02x%02x can=%d",len,p[12],p[13],smc_can_rx()); if(!rqspace()) return; rq[rh].len=len; memcpy(rq[rh].d,p,len); rh=(rh+1)%RQ; flush(); }
static u16 g16(const u8*p){ return p[0]<<8|p[1]; } static u32 g32(const u8*p){ return (u32)p[0]<<24|p[1]<<16|p[2]<<8|p[3]; }
static void p16(u8*p,u16 v){ p[0]=v>>8;p[1]=v; } static void p32(u8*p,u32 v){ p16(p,v>>16);p16(p+2,v); }
static u32 sum(const u8*p,int n,u32 s){ for(;n>1;n-=2,p+=2) s+=g16(p); if(n) s+=p[0]<<8; return s; }
static u16 fold(u32 s){ while(s>>16) s=(s&0xffff)+(s>>16); return ~s; }
static void ip_out(int proto,u32 src,u8*pkt,int l4){ static u16 id; u8*e=pkt; memcpy(e,gmac,6); memcpy(e+6,hmac_,6); p16(e+12,0x800); u8*i=e+14; memset(i,0,20); i[0]=0x45; p16(i+2,20+l4); p16(i+4,id++); i[8]=64; i[9]=proto; p32(i+12,src); p32(i+16,GUEST); p16(i+10,fold(sum(i,20,0)));
    if(proto!=1){ u32 s=sum(i+12,8,proto+l4); int o=proto==6?16:6; p16(i+20+o,0); u16 c=fold(sum(i+20,l4,s)); if(proto==17&&!c) c=0xffff; p16(i+20+o,c); } send_eth(pkt,34+l4); }
static void udp_out(u32 src,u16 sp,u16 dp,const u8*d,int n){ u8 b[1540]; if(n>1472) return; u8*u=b+34; p16(u,sp);p16(u+2,dp);p16(u+4,8+n);p16(u+6,0); memcpy(u+8,d,n); ip_out(17,src,b,8+n); }

/* DNS */
typedef struct DnsJ { u8 q[512]; int n; u16 port; u8 out[600]; int on; volatile int done; struct DnsJ*nx; } DnsJ; static DnsJ*dj;
static void*dns_th(void*a){ DnsJ*j=a; char name[256]; int o=12,k=0; while(o<j->n&&j->q[o]){ int l=j->q[o++]; if(l>63||o+l>=j->n||k+l+2>250) break; if(k) name[k++]='.'; memcpy(name+k,j->q+o,l); k+=l; o+=l; } name[k]=0; o++; int ty=o+2<=j->n?g16(j->q+o):0; o+=4;
    if(o>j->n) o=j->n; memcpy(j->out,j->q,o); j->out[2]=0x81; j->out[3]=0x80; memset(j->out+6,0,6); int an=0,w=o;
    if(ty==1){ struct addrinfo h={.ai_family=AF_INET,.ai_socktype=SOCK_STREAM},*r=NULL; if(!getaddrinfo(name,NULL,&h,&r)){ for(struct addrinfo*p=r;p&&an<4;p=p->ai_next){ u8*d=j->out+w; p16(d,0xc00c);p16(d+2,1);p16(d+4,1);p32(d+6,60);p16(d+10,4); memcpy(d+12,&((struct sockaddr_in*)p->ai_addr)->sin_addr,4); w+=16; an++; } freeaddrinfo(r); } else j->out[3]=0x83; }
    p16(j->out+6,an); j->on=w; __sync_synchronize(); j->done=1; m3_wake(); return NULL; }

/* UDP */
typedef struct { int fd; u16 gp; u32 ip; u16 p; u64 t; } Udp; static Udp us[16];
static struct sockaddr_in sa(u32 ip,u16 p){ struct sockaddr_in s={0}; s.sin_family=AF_INET; s.sin_port=htons(p); s.sin_addr.s_addr=htonl(ip==GW?INADDR_LOOPBACK:ip); return s; }
static void udp_in(const u8*u,int l,u32 dst){ if(l<8) return; u16 sp=g16(u),dp=g16(u+2); int n=g16(u+4)-8; if(n<0||n>l-8) return; u8*d=(u8*)u+8;
    if(dp==53&&(dst==DNS||dst==GW)){ if(n<12||n>512) return; DnsJ*j=calloc(1,sizeof*j); memcpy(j->q,d,n); j->n=n; j->port=sp; j->nx=dj; dj=j; pthread_t t; if(pthread_create(&t,NULL,dns_th,j)) j->done=1; else pthread_detach(t); return; }
    int f=-1,old=0; for(int i=0;i<16;i++){ if(us[i].fd>0&&us[i].gp==sp&&us[i].ip==dst&&us[i].p==dp){ f=i; break; } if(us[i].fd<=0) old=i; else if(us[old].fd>0&&us[i].t<us[old].t) old=i; }
    if(f<0){ f=old; if(us[f].fd>0) close(us[f].fd); us[f].fd=socket(AF_INET,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0); us[f].gp=sp; us[f].ip=dst; us[f].p=dp; struct sockaddr_in s=sa(dst,dp); connect(us[f].fd,(void*)&s,sizeof s); }
    us[f].t=now_ns(); send(us[f].fd,d,n,MSG_NOSIGNAL); }

/* TCP */
enum{ T_FREE,T_CONN,T_SYNR,T_EST };
#define TBUF 65536
typedef struct { int st,fd; u32 ip; u16 p,gp; u32 snd_una,snd_nxt,rcv_nxt; u32 win; int hfin,gfin,hfin_acked,dead; u8 tx[TBUF]; u32 txn; /* host->guest bytes from snd_una */ u8 rx[TBUF]; u32 rxn; u64 last,wake; int mss; } Tcp;
static Tcp*tc[48];
static void tcp_seg(Tcp*t,int fl,u32 seq,const u8*d,int n){ u8 b[1540]; u8*h=b+34; int hl=20; memset(h,0,24); p16(h,t->p);p16(h+2,t->gp);p32(h+4,seq); if(fl&16) p32(h+8,t->rcv_nxt); if(fl&2){ hl=24; h[20]=2;h[21]=4;p16(h+22,1460); } h[12]=hl<<2; h[13]=fl; u32 w=TBUF-t->rxn; if(w>65535)w=65535; p16(h+14,w); if(n) memcpy(h+hl,d,n); ip_out(6,t->ip,b,hl+n); }
static void tcp_free(int i){ if(tc[i]->fd>=0) close(tc[i]->fd); free(tc[i]); tc[i]=NULL; }
static void tcp_push(Tcp*t){ if(t->st!=T_EST) return; while(rqspace()>8){ u32 off=t->snd_nxt-t->snd_una; if(off>t->txn) break; u32 n=t->txn-off; u32 wl=t->win>off?t->win-off:0; if(n>wl)n=wl; if(n>(u32)t->mss)n=t->mss; if(!n) break; tcp_seg(t,0x18,t->snd_nxt,t->tx+off,n); t->snd_nxt+=n; t->last=now_ns(); }
    if(t->hfin==1&&t->snd_nxt-t->snd_una==t->txn){ tcp_seg(t,0x11,t->snd_nxt,NULL,0); t->snd_nxt++; t->hfin=2; t->last=now_ns(); } }
static void rst(const u8*h,u32 dst){ Tcp t={0}; t.ip=dst; t.p=g16(h+2); t.gp=g16(h); t.rcv_nxt=g32(h+4)+((h[13]&2)?1:0); tcp_seg(&t,0x14,(h[13]&16)?g32(h+8):0,NULL,0); }
static void tcp_in(const u8*h,int l,u32 dst){ if(l<20) return; int hl=(h[12]>>4)*4,n=l-hl; if(n<0) return; u16 gp=g16(h),p=g16(h+2); u32 seq=g32(h+4),ack=g32(h+8); int fl=h[13],i,fr=-1; Tcp*t=NULL;
    for(i=0;i<48;i++){ if(!tc[i]){ if(fr<0) fr=i; continue; } if(tc[i]->gp==gp&&tc[i]->p==p&&tc[i]->ip==dst){ t=tc[i]; break; } }
    if(!t){ if(fl&4) return; if(!(fl&2)||(fl&16)||fr<0){ rst(h,dst); return; }
        t=calloc(1,sizeof*t); tc[fr]=t; t->ip=dst;t->p=p;t->gp=gp; t->rcv_nxt=seq+1; t->snd_una=t->snd_nxt=(u32)now_ns(); t->win=g16(h+14); t->mss=536; for(int o=20;o+1<hl&&h[o];){ if(h[o]==1){o++;continue;} if(h[o]==2&&o+3<hl) t->mss=g16(h+o+2); if(h[o+1]<2) break; o+=h[o+1]; } if(t->mss>1460)t->mss=1460;
        t->fd=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0); struct sockaddr_in s=sa(dst,p); if(net_http_proxy_port&&((p==80&&dst!=GW)||(dst==0xd89ba532u&&p==8080))){ s.sin_port=htons(net_http_proxy_port); s.sin_addr.s_addr=htonl(INADDR_LOOPBACK); }
        t->st=T_CONN; t->last=now_ns(); if(connect(t->fd,(void*)&s,sizeof s)&&errno!=EINPROGRESS){ rst(h,dst); tcp_free(fr); } return; }
    if(fl&4){ tcp_free(i); return; }
    if(fl&2){ if(t->st==T_SYNR) tcp_seg(t,0x12,t->snd_una,NULL,0); return; }
    if(!(fl&16)) return; t->win=g16(h+14);
    if(t->st==T_SYNR){ if(ack==t->snd_una+1){ t->st=T_EST; t->snd_una=t->snd_nxt=ack; } else return; }
    if(t->st!=T_EST) return;
    u32 a=ack-t->snd_una,out=t->snd_nxt-t->snd_una; if(a&&a<=out){ u32 dn=a>t->txn?t->txn:a; memmove(t->tx,t->tx+dn,t->txn-dn); t->txn-=dn; t->snd_una=ack; if(t->hfin==2&&ack==t->snd_nxt) t->hfin_acked=1; t->last=now_ns(); }
    const u8*d=h+hl; int doack=n>0||(fl&1);
    if(n>0){ s32 ov=t->rcv_nxt-seq; if(ov>=0&&ov<n){ d+=ov; n-=ov; u32 room=TBUF-t->rxn; if((u32)n>room) n=room,fl&=~1; memcpy(t->rx+t->rxn,d,n); t->rxn+=n; t->rcv_nxt+=n; } else if(ov<0) fl&=~1; else if(ov>n) fl&=~1; }
    if((fl&1)&&!t->gfin&&g32(h+4)+(l-hl)==t->rcv_nxt){ t->rcv_nxt++; t->gfin=1; }
    if(doack) tcp_seg(t,0x10,t->snd_nxt,NULL,0);
    tcp_push(t); }

void net_guest_tx(const u8*p,int len){ if(cfg.verbose>2){ char b[200]; int k=0; for(int i=0;i<len&&i<54;i++) k+=sprintf(b+k,"%02x",p[i]); m3_log("tx %d %s",len,b); } if(len<34) return; int et=g16(p+12);
    if(et==0x806&&len>=42){ if(g16(p+20)!=1) return; u32 tip=g32(p+38); if((tip&0xffffff00)!=0x0a000200||tip==GUEST) return; memcpy(gmac,p+6,6); u8 b[60]={0}; memcpy(b,p+6,6); memcpy(b+6,hmac_,6); p16(b+12,0x806); memcpy(b+14,p+14,6); p16(b+20,2); memcpy(b+22,hmac_,6); memcpy(b+28,p+38,4); memcpy(b+32,p+22,10); send_eth(b,60); return; }
    if(et!=0x800) return; const u8*i=p+14; int hl=(i[0]&15)*4,tl=g16(i+2); if(tl>len-14||hl<20||tl<hl||(g16(i+6)&0x3fff)) return; u32 dst=g32(i+16);
    if(i[9]==1){ if(i[hl]==8&&(dst==GW||dst==DNS)){ u8 b[1540]; int n=tl-hl; memcpy(b+34,i+hl,n); b[34]=0; p16(b+36,0); p16(b+36,fold(sum(b+34,n,0))); ip_out(1,dst,b,n); } }
    else if(i[9]==17) udp_in(i+hl,tl-hl,dst); else if(i[9]==6) tcp_in(i+hl,tl-hl,dst); }
int net_fds(void*v,int max){ struct pollfd*f=v; int n=0; for(int i=0;i<16&&n<max;i++) if(us[i].fd>0){ f[n].fd=us[i].fd; f[n++].events=POLLIN; }
    for(int i=0;i<48&&n<max;i++) if(tc[i]&&tc[i]->fd>=0){ int e=0; Tcp*t=tc[i]; if(t->st==T_CONN||t->rxn) e|=POLLOUT; if(t->st==T_EST&&!t->hfin&&t->txn<TBUF) e|=POLLIN; if(!e) continue; f[n].fd=t->fd; f[n++].events=e; } return n; }
void net_poll(void){ flush();
    for(DnsJ**j=&dj;*j;){ if((*j)->done){ DnsJ*k=*j; udp_out(DNS,53,k->port,k->out,k->on); *j=k->nx; free(k); } else j=&(*j)->nx; }
    for(int i=0;i<16;i++) if(us[i].fd>0){ u8 b[1500]; int n; while((n=recv(us[i].fd,b,1472,0))>0) udp_out(us[i].ip,us[i].p,us[i].gp,b,n); }
    u64 now=now_ns();
    for(int i=0;i<48;i++){ Tcp*t=tc[i]; if(!t) continue;
        if(t->st==T_CONN){ struct pollfd p={t->fd,POLLOUT,0}; if(poll(&p,1,0)>0){ int e=0; socklen_t l=sizeof e; getsockopt(t->fd,SOL_SOCKET,SO_ERROR,&e,&l); if(e){ tcp_seg(t,0x14,0,NULL,0); tcp_free(i); continue; } int one=1; setsockopt(t->fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one); t->st=T_SYNR; tcp_seg(t,0x12,t->snd_una,NULL,0); } else if(now-t->last>30000000000ull){ tcp_seg(t,0x14,0,NULL,0); tcp_free(i); } continue; }
        if(t->st!=T_EST){ if(now-t->last>30000000000ull) tcp_free(i); continue; }
        if(t->rxn){ int n=send(t->fd,t->rx,t->rxn,MSG_NOSIGNAL); if(n>0){ int full=t->rxn>TBUF/2; memmove(t->rx,t->rx+n,t->rxn-n); t->rxn-=n; if(full) tcp_seg(t,0x10,t->snd_nxt,NULL,0); } else if(errno!=EAGAIN){ tcp_seg(t,0x14,t->snd_nxt,NULL,0); tcp_free(i); continue; } }
        if(t->gfin==1&&!t->rxn){ shutdown(t->fd,SHUT_WR); t->gfin=2; }
        if(!t->hfin&&t->txn<TBUF){ int n=recv(t->fd,t->tx+t->txn,TBUF-t->txn,0); if(n>0) t->txn+=n; else if(n==0) t->hfin=1; else if(errno!=EAGAIN){ tcp_seg(t,0x14,t->snd_nxt,NULL,0); tcp_free(i); continue; } }
        if(t->snd_nxt!=t->snd_una&&now-t->last>1000000000ull){ t->snd_nxt=t->snd_una; if(t->hfin==2) t->hfin=1; t->last=now; }
        tcp_push(t);
        if(t->hfin_acked&&t->gfin==2) tcp_free(i); } }
void net_init(void){}

void net_reset(void){ for(int i=0;i<16;i++) if(us[i].fd>0) close(us[i].fd); memset(us,0,sizeof us); for(int i=0;i<48;i++) if(tc[i]) tcp_free(i); rh=rt_=0; }
