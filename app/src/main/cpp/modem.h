/* tiny GSM modem: answers what the m3 RIL asks for (included by dev.c) */
typedef struct { int used,in,state; char num[24]; } Call; /* state: 0 active 1 held 2 dialing 3 alerting 4 incoming */
static Call calls[4]; static char mbuf[600]; static int mlen,m_wait_pdu,m_radio,m_creg=0,m_cgreg=0; static u64 modem_due;
static char m_out[2048];
static void mput(const char*s){ tty_in(1,s,strlen(s)); }
static void mline(const char*f,...){ va_list a; va_start(a,f); vsnprintf(m_out,sizeof m_out-4,f,a); va_end(a); strcat(m_out,"\r\n"); mput(m_out); }
static void mnote(const char*f,...){ char b[300]; va_list a; va_start(a,f); vsnprintf(b,sizeof b,f,a); va_end(a); if(m3_on_modem) m3_on_modem(b); }
static void modem_tick(u64 n){ modem_due=0; for(int i=0;i<4;i++) if(calls[i].used){ if(calls[i].state==2){ calls[i].state=3; modem_due=n+2500000000ull; mline("RING"); } else if(calls[i].state==3){ calls[i].state=0; mline("RING"); } } }
static void modem_incoming(const char*num){ for(int i=0;i<4;i++) if(!calls[i].used){ calls[i]=(Call){.used=1,.in=1,.state=4}; snprintf(calls[i].num,24,"%s",num); mline("RING"); return; } }
static int hx(int c){ return c<='9'?c-'0':(c|32)-'a'+10; }
static void addr(char*o,const char*num){ int plus=*num=='+'; if(plus)num++; char d[24]; int n=0; for(;*num&&n<20;num++) if(*num>='0'&&*num<='9') d[n++]=*num; sprintf(o,"%02X%02X",n,plus?0x91:0x81); o+=4; for(int i=0;i<n;i+=2){ *o++=i+1<n?d[i+1]:'F'; *o++=d[i]; } *o=0; }
static void modem_sms(const char*num,const char*txt){ char p[700],a[40]; addr(a,num); char*o=p; o+=sprintf(o,"000400"); /* SMSC len 0, then DELIVER */ o=p; o+=sprintf(o,"0004%s0008",a); time_t t=time(NULL); struct tm m; gmtime_r(&t,&m); int v[7]={m.tm_year%100,m.tm_mon+1,m.tm_mday,m.tm_hour,m.tm_min,m.tm_sec,0}; for(int i=0;i<7;i++) o+=sprintf(o,"%d%d",v[i]%10,v[i]/10);
    u16 u[70]; int n=0; const u8*s=(const u8*)txt; while(*s&&n<70){ u32 c=*s++; int k=c>=0xf0?3:c>=0xe0?2:c>=0xc0?1:0; if(k) c&=0x3f>>k; while(k--&&*s) c=c<<6|(*s++&0x3f); if(c>0xffff) c='?'; u[n++]=c; }
    o+=sprintf(o,"%02X",n*2); for(int i=0;i<n;i++) o+=sprintf(o,"%04X",u[i]); mline("+CMT: 0\r\n%s",p); }
static void sms_out(const char*p){ /* SUBMIT pdu */ int l=strlen(p); if(l<10) return; int i=2+2*(hx(p[0])*16+hx(p[1])); int fo=hx(p[i])*16+hx(p[i+1]); i+=4; int al=hx(p[i])*16+hx(p[i+1]); int ty=hx(p[i+2])*16+hx(p[i+3]); i+=4; char num[32]; int n=0; if(ty==0x91) num[n++]='+'; for(int k=0;k<al&&n<30;k++) num[n++]=p[i+(k^1)]; num[n]=0; i+=(al+1)/2*2; i+=2; int dcs=hx(p[i])*16+hx(p[i+1]); i+=2; if((fo>>3&3)==2) i+=2; else if(fo>>3&3) i+=14; int ul=hx(p[i])*16+hx(p[i+1]); i+=2; char t[330]; n=0;
    if(dcs&8){ for(int k=0;k<ul/2&&i+4<=l;k++,i+=4){ u32 c=hx(p[i])<<12|hx(p[i+1])<<8|hx(p[i+2])<<4|hx(p[i+3]); if(c<128) t[n++]=c; else if(c<2048){ t[n++]=0xc0|c>>6; t[n++]=0x80|(c&63);} else { t[n++]=0xe0|c>>12; t[n++]=0x80|(c>>6&63); t[n++]=0x80|(c&63);} } }
    else { u32 acc=0;int bits=0; for(int k=0;k<ul;){ if(bits<7){ if(i+2>l) break; acc|=(u32)(hx(p[i])*16+hx(p[i+1]))<<bits; bits+=8; i+=2; } t[n++]=acc&127; acc>>=7; bits-=7; k++; } } t[n]=0;
    for(int k=0;k<n;k++) if(t[k]==0) t[k]='@'; mnote("SMS|%s|%s",num,t); }
#define IS(x) (!strcmp(s,x))
#define PF(x) (!strncmp(s,x,strlen(x)))
static void modem_cmd(char*s){
    if(cfg.verbose>1) m3_log("modem< %s",s);
    if(m_wait_pdu){ m_wait_pdu=0; sms_out(s); mline("+CMGS: 1"); mline("OK"); return; }
    if((s[0]|32)=='a'&&(s[1]|32)=='t') s+=2;
    if(PF("+CFUN=")){ m_radio=s[6]=='1'; if(!m_radio) memset(calls,0,sizeof calls); }
    else if(IS("+CFUN?")) mline("+CFUN: %d",m_radio);
    else if(IS("+CPIN?")) mline("+CPIN: READY");
    else if(IS("+CSQ")) mline("+CSQ: 25,99");
    else if(IS("+CIMI")) mline("310260000000000");
    else if(IS("+CGSN")) mline("000000000000000");
    else if(IS("+CREG?")) mline(m_creg==2?"+CREG: 2,1, \"0001\", \"0001\"":"+CREG: %d,1",m_creg);
    else if(IS("+CGREG?")) mline(m_cgreg==2?"+CGREG: 2,1,\"0001\",\"0001\",\"0003\"":"+CGREG: %d,1",m_cgreg);
    else if(PF("+CREG=")) m_creg=s[6]-'0'; else if(PF("+CGREG=")) m_cgreg=s[7]-'0';
    else if(PF("+COPS=3,0;+COPS?")){ mline("+COPS: 0,0,\"Android\"\r\n+COPS: 0,1,\"Android\"\r\n+COPS: 0,2,\"310260\""); }
    else if(IS("+COPS?")) mline("+COPS: 0,0,\"Android\"");
    else if(IS("+COPS=?")) mline("+COPS: (2,\"Android\",\"Android\",\"310260\")");
    else if(IS("+CSMS=1")) mline("+CSMS: 1, 1, 1");
    else if(IS("+CNMI?")) mline("+CNMI: 1,2,2,1,1");
    else if(IS("+CGACT?")) mline("+CGACT: 1,1");
    else if(IS("+CLCC")){ for(int i=0;i<4;i++) if(calls[i].used) mline("+CLCC: %d,%d,%d,0,0,\"%s\",%d",i+1,calls[i].in,calls[i].state,calls[i].num,calls[i].num[0]=='+'?145:129); }
    else if(PF("+CMGS=")){ m_wait_pdu=1; mput("> "); return; }
    else if(PF("+CMGW=")){ mline("+CMS ERROR: 302"); return; }
    else if(PF("+CRSM=")){ static const char*const R[]={
        "192,28436","144,0,000000146f1404001aa0aa01020000","176,28436","144,0,416e64726f6964ffffffffffffffffffffffffff","192,28433","144,0,000000016f11040011a0aa01020000","176,28433","144,0,55","192,12258","144,0,0000000a2fe204000fa0aa01020000","176,12258","144,0,98101430121181157002",
        "192,28435","144,0,000000016f13040011a0aa01020000","176,28435","144,0,55","192,28472","144,0,0000000f6f3804001aa0aa01020000","176,28472","144,0,ff30ffff3c003c03000c0000f03f00","192,28617","144,0,000000086fc9040011a0aa01020104","178,28617","144,0,01000000","192,28618","144,0,0000000a6fca040011a0aa01020105","178,28618","144,0,0000000000",0};
        int f=0; for(int i=0;R[i];i+=2) if(!strncmp(s+6,R[i],strlen(R[i]))){ mline("+CRSM: %s",R[i+1]); f=1; break; } if(!f){ mline("+CRSM: 148,4,"); } }
    else if(PF("D*99")){ mline("CONNECT"); return; }
    else if(s[0]=='D'){ int i; for(i=0;i<4&&calls[i].used;i++) {} if(i<4){ calls[i]=(Call){.used=1,.state=2}; int n=0; for(char*q=s+1;*q&&*q!=';'&&n<23;q++) calls[i].num[n++]=*q; calls[i].num[n]=0; modem_due=now_ns()+1500000000ull; mnote("CALL|%s",calls[i].num); } }
    else if(IS("A")){ for(int i=0;i<4;i++) if(calls[i].used&&calls[i].state==4) calls[i].state=0; else if(calls[i].used&&calls[i].state==0) calls[i].state=1; }
    else if(IS("H")){ memset(calls,0,sizeof calls); }
    else if(PF("+CHLD=")){ int k=s[6]-'0',x=s[7]?s[7]-'0':0; for(int i=0;i<4;i++) if(calls[i].used) switch(k){
        case 0: if(calls[i].state==1||calls[i].state==4) calls[i].used=0; break;
        case 1: if(x){ if(i==x-1) calls[i].used=0; } else if(calls[i].state!=1&&calls[i].state!=4) calls[i].used=0; else calls[i].state=0; break;
        case 2: if(calls[i].state==0) calls[i].state=1; else if(calls[i].state==1||calls[i].state==4) calls[i].state=0; break;
        case 3: calls[i].state=0; break; } }
    mline("OK"); }
static void modem_byte(int c){ if(c=='\r'||c==0x1a||(c=='\n'&&mlen)){ mbuf[mlen]=0; mlen=0; if(mbuf[0]||m_wait_pdu) modem_cmd(mbuf); } else if(c!='\n'&&c!=0x1b&&mlen<598) mbuf[mlen++]=c; }
