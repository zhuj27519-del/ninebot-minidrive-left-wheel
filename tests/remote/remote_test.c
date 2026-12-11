#include <assert.h>
#include <stdint.h>
#include <sys/time.h>
#include <sys/select.h>
#include <unistd.h>
#include <stdlib.h>
#include <time.h>

enum { CORE_HZ=64000000u, DELAY=10u*CORE_HZ, DRIVE_SECONDS=3 };
enum { USART_SR_RXNE=32, USART_SR_FE=2, USART_SR_NE=4, USART_SR_ORE=8,
       USART_SR_PE=1, USART_SR_TXE=128, RCC_APB1ENR_UART4EN=1,
       USART_CR1_UE=8192, USART_CR1_TE=8, USART_CR1_RE=4 };
struct { unsigned CYCCNT, IDR, SR, DR, APB1ENR, BRR, CR1; } regs;
#define GPIOA (&regs)
#define GPIOB (&regs)
#define GPIOC (&regs)
#define UART4 (&regs)
#define DWT (&regs)
#define RCC (&regs)
static void pin(void *gpio,unsigned n,unsigned mode){(void)gpio;(void)n;(void)mode;}
static unsigned stops;
static void bridges_off(void){++stops;}
#include "remote_control.h"

static void input(unsigned op,unsigned seq,uint32_t t){
    uint8_t frame[]={0xa7,op,seq,0};
    frame[3]=remote_crc(frame,3);
    for (int i=0;i<4;i++) remote_byte(frame[i],t);
    remote.tx_pos=5;
}
int main(int argc,char **argv){
    remote_init();
    remote_poll();
    remote_tick(3u*CORE_HZ-1,0);
    input('A',1,3u*CORE_HZ-1);
    assert(!remote.boot_ready && remote.state=='I' && remote.tx[2]=='W');
    remote_tick(3u*CORE_HZ,0);
    input('Q',2,3u*CORE_HZ);
    assert(remote.boot_ready && remote.state=='I' && remote.tx[2]=='I');
    uint32_t t=DELAY+1;
    remote_tick(t,0);
    input('F',1,t);assert(!remote_running());
    input('A',9,t);input('F',11,t);assert(!remote_running());
    input('F',10,t);assert(remote.state=='F');
    input('B',11,t);assert(remote.state=='F');
    input('K',11,t+10);assert(remote.last_command==t+10);
    input('K',11,t+20);assert(remote.last_command==t+10);
    remote_tick(t+10+CORE_HZ/4,0);assert(remote.state=='I' && stops);
    t+=CORE_HZ;
    remote_tick(t,1);input('A',20,t);assert(remote.state=='I');
    t+=CORE_HZ;remote_tick(t,1);
    input('A',255,t);input('B',0,t);assert(remote.state=='B');
    input('S',23,t);assert(!remote_running());
    t=0xffff0000u;remote_tick(t,1);
    input('A',1,t);input('F',2,t);
    remote_tick(t+CORE_HZ/4,1);assert(!remote_running());
    t+=CORE_HZ;remote_tick(t,1);input('A',3,t);input('B',4,t);
    for(unsigned i=1;i<=30;i++){
        remote_tick(t+i*(CORE_HZ/10),1);
        input('K',4+i,t+i*(CORE_HZ/10));
    }
    assert(!remote_running());
    t=0xff000000u;
    remote_tick(t,1); input('A',3,t); input('H',4,t);
    assert(remote.hold_forward && remote_running());
    for(unsigned i=1;i<=750;i++) {
        t+=CORE_HZ/10;
        remote_tick(t,1);
        input('h',(uint8_t)(4+i),t);
        assert(remote_running());
    }
    input('K',(uint8_t)(5+750),t+1);
    remote_tick(t+CORE_HZ/4,1);
    assert(!remote_running());
    remote.reason=6;remote.state='X';
    input('A',1,t);input('F',2,t);input('S',3,t);assert(remote.state=='X');
    remote_init();remote_tick(DELAY+1,0);
    for(unsigned i=0;i<4;i++) remote_byte((uint8_t[]){0xa7,'A',7,0}[i],DELAY+1);
    assert(remote.state=='I');
    if(argc!=2)return 0;
    int fd=atoi(argv[1]);
    remote_init();
    for(;;){
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC,&ts);
        uint32_t now=(uint32_t)((uint64_t)ts.tv_sec*CORE_HZ+(uint64_t)ts.tv_nsec*CORE_HZ/1000000000);
        remote.boot_ready=1;
        remote_tick(now,0);
        fd_set fds;FD_ZERO(&fds);FD_SET(fd,&fds);
        struct timeval tv={0,2000};
        if(select(fd+1,&fds,NULL,NULL,&tv)>0){
            uint8_t buf[32];int n=read(fd,buf,sizeof buf);
            if(n<=0)return 0;
            for(int i=0;i<n;i++) {
                remote_byte(buf[i],now);
                if(remote.tx_pos==0){if(write(fd,remote.tx,5)!=5)return 2;remote.tx_pos=5;}
            }
        }
    }
}
