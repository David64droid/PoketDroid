/* Fuzzer de cuelgues (necesita TU BIOS y una tarjeta con un juego; no se incluyen en el repo).
 *   gcc -O2 -w -Icore -Icore/mgba-arm/include core/test/fuzz_bios.c core/ps_core.c \
 *       core/ps_arm_extra.c core/mgba-arm/src/*.c -o fuzz
 *   PS_BIOS=bios.bin PS_CARD=doom.mcd ./fuzz 0 500 25
 * Ejecuta escenarios aleatorios (botones, reset, recargar tarjeta, RAM de sesiones anteriores,
 * lanzar el juego) y, al final de cada uno, comprueba que el emulador sigue respondiendo a los
 * botones (nº de direcciones de código distintas ejecutadas). Imprime los escenarios colgados. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ps_core.h"
static uint8_t* rd(const char* p, size_t* n){FILE*f=fopen(p,"rb");fseek(f,0,SEEK_END);*n=ftell(f);rewind(f);uint8_t*b=malloc(*n);fread(b,1,*n,f);fclose(f);return b;}
static void L(const char*fmt,...);
static uint8_t *BIOS,*CARD; static size_t NB,NC;
static uint8_t cards[7][131072+8]; static size_t clen[7]; static const char* cname[7]={"doom","vacia","corrupta-dir","ceros","FF","SC-suelto","doom-flipbits"};
static void xorsum(uint8_t*f){uint8_t x=0;for(int i=0;i<127;i++)x^=f[i];f[127]=x;}
static void build_cards(void){
  memcpy(cards[0],CARD,NC);clen[0]=NC;
  /* vacia formateada */
  memset(cards[1],0,131072);cards[1][0]='M';cards[1][1]='C';xorsum(cards[1]);
  for(int i=1;i<=15;i++){uint8_t*f=cards[1]+i*128;f[0]=0xA0;f[8]=f[9]=0xFF;xorsum(f);}
  memcpy(cards[1]+63*128,cards[1],128);clen[1]=131072;
  memcpy(cards[2],CARD,NC);for(int i=1;i<=15;i++)cards[2][i*128+127]^=0x5A;clen[2]=NC;
  memset(cards[3],0,131072);clen[3]=131072;
  memset(cards[4],0xFF,131072);clen[4]=131072;
  memcpy(cards[5],CARD+0x2000,0x6000);clen[5]=0x6000;
  memcpy(cards[6],CARD,NC);for(int k=0;k<40;k++){size_t p=0x2000+(k*997)%0x6000;cards[6][p]^=1<<(k%8);}clen[6]=NC;
}
static int cardsel;
static void loadcard(PS*ps,int k){int r=ps_load_card(ps,cards[k],clen[k]);L("CARGAR(%s%s) ",cname[k],r?"-rechazada":"");}
static uint64_t rs;
static uint32_t rnd(void){rs^=rs<<13;rs^=rs>>7;rs^=rs<<17;return (uint32_t)(rs>>11);}
static uint8_t seen[8192]; static int nseen;
static void hook(PS*ps){uint32_t pc=ps_debug_pc(ps);uint32_t k=((pc>>1)^(pc>>15))&0xFFFF;if(!(seen[k>>3]&(1<<(k&7)))){seen[k>>3]|=1<<(k&7);nseen++;}}
static char log[4096];
static void L(const char*fmt,...);
#include <stdarg.h>
static void L(const char*fmt,...){va_list a;va_start(a,fmt);size_t n=strlen(log);vsnprintf(log+n,sizeof(log)-n,fmt,a);va_end(a);}
static void frames(PS*ps,int n){for(int i=0;i<n;i++)ps_run_frame(ps);}
static void press(PS*ps,int b,int hold,int idle){ps_set_buttons(ps,b);frames(ps,hold);ps_set_buttons(ps,0);frames(ps,idle);}
/* responde? pulsa cada boton y mide cuantas direcciones de codigo distintas se ejecutan */
static int probe(PS*ps,int*halted){memset(seen,0,sizeof seen);nseen=0;ps_debug_hook=hook;
  int bs[5]={1,2,4,8,16};for(int i=0;i<5;i++){press(ps,bs[i],8,25);}ps_debug_hook=0;*halted=ps_debug_halted(ps);return nseen;}
int main(int argc,char**argv){
  BIOS=rd(getenv("PS_BIOS")?getenv("PS_BIOS"):"bios.bin",&NB);CARD=rd(getenv("PS_CARD")?getenv("PS_CARD"):"doom.mcd",&NC);build_cards();
  int s0=atoi(argv[1]),s1=atoi(argv[2]),thr=argc>3?atoi(argv[3]):25;int bad=0;
  static uint8_t snaps[8][PS_RAM_SIZE];int nsnap=0;
  for(int seed=s0;seed<s1;seed++){
    rs=0x9E3779B97F4A7C15ull*(seed+1);log[0]=0;
    PS*ps=ps_create();ps_set_fast_timers(ps,1);
    int cold=rnd()%3==0;
    ps_load_bios(ps,BIOS,NB);
    if(!cold&&nsnap){int k=rnd()%nsnap;memcpy(ps_ram(ps),snaps[k],PS_RAM_SIZE);L("RAM=snap%d ",k);}else L("RAM=fria ");
    loadcard(ps,rnd()%3==0?rnd()%7:0);
    int nact=6+rnd()%8;
    for(int a=0;a<nact;a++){
      int r=rnd()%12;int ingamebtn=(ps_debug_pc(ps)>>24)==2;(void)ingamebtn;
      if(r<7){int bs[5]={1,2,4,8,16};int b=bs[rnd()%5];int hold=2+rnd()%25,idle=5+rnd()%150;L("btn%d(%d,%d) ",b,hold,idle);press(ps,b,hold,idle);}
      else if(r==7){L("RESET ");ps_reset(ps);frames(ps,rnd()%200);}
      else if(r==8){loadcard(ps,rnd()%2?0:rnd()%7);frames(ps,rnd()%200);}
      else if(r==11&&0){}
      else if(r==9&&rnd()%2){L("LANZAR ");press(ps,8,8,80);press(ps,1,8,120);press(ps,rnd()%2?2:4,8,120);press(ps,1,8,300+rnd()%300);}
      else if(r==9){int n=30+rnd()%400;L("idle%d ",n);frames(ps,n);}
      else if(r==10){int f=rnd()%2;L("fast%d ",f);ps_set_fast_timers(ps,f);}
      else {L("BIOS ");ps_load_bios(ps,BIOS,NB);frames(ps,rnd()%100);}
      if(nsnap<8&&rnd()%5==0){memcpy(snaps[nsnap++],ps_ram(ps),PS_RAM_SIZE);}
      else if(rnd()%9==0){memcpy(snaps[rnd()%(nsnap?nsnap:1)],ps_ram(ps),PS_RAM_SIZE);}
    }
    int h;int n=probe(ps,&h);
    if(n<thr){bad++;printf("COLGADO seed=%d codigos=%d halted=%d pc=%08x :: %s\n",seed,n,h,ps_debug_pc(ps),log);}
    else if(argc>4)printf("ok seed=%d codigos=%d\n",seed,n);
    ps_destroy(ps);
    if((seed-s0)%25==24){printf("progreso %d\n",seed+1);fflush(stdout);}
  }
  printf("[%d..%d) colgados=%d\n",s0,s1,bad);
}
