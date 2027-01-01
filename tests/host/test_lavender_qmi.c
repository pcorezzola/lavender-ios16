/* Host test: fake modem on the other end of lavender_wlan_qrtr_data(). */
#define LAV_QMI_HOST_TEST
#include <stdint.h>
uint64_t fake_ms=1000; uint32_t arg_gps=1, arg_sim=2;
static int64_t q_fp(uint64_t,unsigned,unsigned,uint64_t);
#include "../../drivers/wifi/lavender_qmi.c"
#include <assert.h>
#include <sys/mman.h>
#include <unistd.h>
static uint8_t last[64]; static uint32_t last_n,last_src; static unsigned sent, allocs; static int mute;
static uint16_t log_msg[64];
int lavender_wlan_qrtr_data(uint32_t s,uint32_t n,uint32_t p,const void*d,uint32_t l){(void)n;(void)p;assert(l<=48);memcpy(last,d,l);last_n=l;last_src=s;log_msg[sent++%64]=(uint16_t)(last[3]|last[4]<<8);return 1;}
int lavender_modem_share_alloc(uint32_t s,uint64_t*pa){(void)s;allocs++;*pa=0x90000000;return 0;}
static uint32_t mk(uint8_t*b,uint8_t t,uint16_t txn,uint16_t m,uint32_t n){q_head(b,n,t,txn,m);return n;}
static int64_t dbl(double x){uint64_t b;memcpy(&b,&x,8);return q_fp(b,52,11,10000000);}
static void answer(const uint8_t*tl,uint32_t tn){uint8_t b[256];uint32_t n=7;uint16_t r[2]={0,0},txn,m;memcpy(&txn,last+1,2);memcpy(&m,last+3,2);q_put(b,256,&n,2,r,4);if(tn){memcpy(b+n,tl,tn);n+=tn;}mk(b,2,txn,m,n);assert(lavender_qmi_rx(0,50+last_src,last_src,b,n)==1);}
static void run(unsigned ms){while(ms--){unsigned s=sent;fake_ms++;lavender_qmi_tick();if(sent!=s&&!mute)answer(0,0);}}
int main(void){
 assert(dbl(-34.6037)==-346037000);assert(dbl(180.0)==1800000000);assert(dbl(0.0)==0);assert(dbl(-58.3815931)==-583815931);assert(dbl(1e300)==0);assert(dbl(1e-9)==0);assert(dbl(0.0/1.0)==0);
 uint8_t b[600];uint32_t n,v;double d;float f;char t[256];
 /* memshare */
 n=7;v=0;q_put(b,600,&n,1,&v,4);mk(b,0,9,0x24,n);lavender_qmi_rx(0,5,0x4010,b,n);assert(last_n==7+7+7);memcpy(&v,last+17,4);assert(v==0x200000);
 n=7;v=0x200000;q_put(b,600,&n,1,&v,4);v=0;q_put(b,600,&n,2,&v,4);q_put(b,600,&n,3,&v,4);v=77;q_put(b,600,&n,4,&v,4);mk(b,0,10,0x22,n);
 lavender_qmi_rx(0,5,0x4010,b,n);lavender_qmi_rx(0,5,0x4010,b,n);assert(allocs==1&&last_n==37);assert(last[0]==2&&last[1]==10&&last[14]==0x10&&last[17]==77&&last[21]==0x11&&last[22]==13&&last[24]==1&&last[28]==0x90);
 n=7;v=0x200001;q_put(b,600,&n,1,&v,4);v=0;q_put(b,600,&n,2,&v,4);mk(b,0,11,0x22,n);lavender_qmi_rx(0,5,0x4010,b,n);assert(last[10]==1&&last[12]==2);
 /* loc sequence, with a silent start */
 sent=0;lavender_qmi_service(0x10,2,0,50+0x4011);mute=1;run(16500);assert(sent==4&&log_msg[0]==0x21&&log_msg[2]==0x21&&log_msg[3]==0x4a);
 mute=0;answer(0,0);run(3000);assert(log_msg[4]==0x3a&&log_msg[5]==0x22&&sent==6);run(60000);assert(sent==6);
 /* position */
 n=7;v=0;q_put(b,600,&n,1,&v,4);d=-34.6037;q_put(b,600,&n,0x10,&d,8);d=-58.3816;q_put(b,600,&n,0x11,&d,8);f=4.5f;q_put(b,600,&n,0x12,&f,4);{uint8_t u[5]={2,1,0,2,0};q_put(b,600,&n,0x2c,u,5);}mk(b,4,0,0x24,n);
 lavender_qmi_rx(0,50+0x4011,0x4011,b,n);q_gps_text(t,256);puts(t);assert(strstr(t,"lat=-34.6037000 lon=-58.3816000 acc_cm=450")&&strstr(t,"used=2"));
 n=7;v=1;q_put(b,600,&n,1,&v,4);mk(b,4,0,0x24,n);lavender_qmi_rx(0,50+0x4011,0x4011,b,n);q_gps_text(t,256);assert(strstr(t,"fix=0")&&strstr(t,"lat=0 "));
 {uint8_t s[1+56]={2};f=38.7f;memcpy(s+1+24,&f,4);n=7;q_put(b,600,&n,0x10,s,57);mk(b,4,0,0x25,n);lavender_qmi_rx(0,50+0x4011,0x4011,b,n);assert(g_gps.seen==1&&g_gps.best_snr==38);}
 /* sim */
 lavender_qmi_service(0x0b,2,0,50+0x4012);
 {uint8_t c[64]={0};uint32_t o=8;c[o++]=2;/*card0 absent*/o+=6;c[o]=1;c[o+5]=1;o+=6;c[o]=2;c[o+1]=7;c[o+6]=3;o+=7+3;c[o+1]=3;c[o+2]=3;o+=7;n=7;q_put(b,600,&n,0x10,c,(uint16_t)o);mk(b,4,0,0x32,n);
  lavender_qmi_rx(0,50+0x4012,0x4012,b,n);q_sim_text(t,256);puts(t);assert(strstr(t,"card=1 error=0 app=2 state=7 pin1=3 pin1_left=3"));
  for(uint32_t k=0;k<n;k++)lavender_qmi_rx(0,50+0x4012,0x4012,b,k);}
 /* modem mode: get, set online, get */
 sent=0;fake_ms+=100;lavender_qmi_service(2,1,0,50+0x4013);q_c[C_UIM].up=0;run(5000);assert(log_msg[0]==0x2d&&log_msg[1]==0x2e&&log_msg[2]==0x2d);
 /* lavsim=2: a "detected" application gets activated, once */
 {uint8_t c[64]={0};uint32_t o=8;c[o++]=1;c[o]=1;c[o+5]=1;o+=6;c[o]=2;c[o+1]=1;c[o+6]=3;c[o+7]=0xa0;c[o+9]=0x87;o+=7+3+7;n=7;q_put(b,600,&n,0x10,c,(uint16_t)o);mk(b,4,0,0x32,n);
  q_simlvl=2;q_activated=0;g_sim.mode=0;lavender_qmi_service(0x0b,2,0,50+0x4012);q_c[C_UIM].up=1;q_c[C_UIM].step=1;q_c[C_UIM].pending=0;q_c[C_UIM].next=0;
  lavender_qmi_rx(0,50+0x4012,0x4012,b,n);assert(g_sim.aid_len==3&&g_sim.aid_slot==1);sent=0;run(100);assert(sent==1&&log_msg[0]==0x38&&q_activated);
  assert(q_c[C_UIM].req_len==7+5+8&&q_c[C_UIM].req[7]==1&&q_c[C_UIM].req[10]==0&&q_c[C_UIM].req[11]==1&&q_c[C_UIM].req[12]==0x10&&q_c[C_UIM].req[15]==1&&q_c[C_UIM].req[16]==3&&q_c[C_UIM].req[17]==0xa0);}
 q_c[C_UIM].up=0;
 /* network name and signal */
 {uint8_t s[7]={1,1,1,1,1,8,0},p[]={0xd2,2,0x36,1,5,'C','l','a','r','o'},l[6]={0xc0,0xf6,0xa6,0xff,0,0};n=7;q_put(b,600,&n,1,s,6);q_put(b,600,&n,0x12,p,sizeof(p));mk(b,2,0,0x24,n);sim_network(b,n);assert(g_sim.rat==8&&!strcmp(g_sim.name,"Claro")&&g_sim.mnc==310);
  n=7;q_put(b,600,&n,0x14,l,6);mk(b,2,0,0x4f,n);sim_signal(b,n);assert(g_sim.dbm==-90);for(uint32_t k=0;k<n;k++){sim_signal(b,k);sim_network(b,k);}q_sim_text(t,256);puts(t);}
 /* junk */
 size_t pg=(size_t)getpagesize();uint8_t*guard=mmap(0,2*pg,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(guard!=MAP_FAILED&&!mprotect(guard+pg,pg,PROT_NONE));
 srand(1);for(int i=0;i<300000;i++){uint8_t j[80];uint32_t l=(uint32_t)rand()%80;for(uint32_t k=0;k<l;k++)j[k]=(uint8_t)rand();if(l>6){j[0]=(uint8_t)(rand()%3*2);uint8_t ms[]={0x20,0x22,0x24,0x25,0x2c,0x32,0x2f,0x4f};j[3]=ms[rand()%8];j[4]=0;j[7]=0x10;}uint8_t*h=guard+pg-l;memcpy(h,j,l);fflush(stdout);if(!freopen("/dev/null","w",stdout))return 1;lavender_qmi_rx(0,50+0x4011+i%4,0x4010+i%5,h,l);}
 fprintf(stderr,"PASS\n");return 0;}
