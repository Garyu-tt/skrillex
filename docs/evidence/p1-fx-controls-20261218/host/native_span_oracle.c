#define _GNU_SOURCE
#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
static void fault(int sig){_exit(sig==SIGSEGV?42:43);}
int main(void){
 size_t page=(size_t)sysconf(_SC_PAGESIZE);assert(page==4096);
 uint8_t *area=mmap(0,page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(area!=MAP_FAILED);
 assert(signal(SIGSEGV,fault)!=SIG_ERR);
 for(unsigned wide=0;wide<2;++wide)for(unsigned available=16;available<=512;available+=16){
  assert(mprotect(area+page,page,PROT_READ|PROT_WRITE)==0);
  uint8_t *input=area+page-available;memset(input,0,512);input[0]=0x7f;input[1]=3;input[24]=0x80;input[25]=0x1f;
  assert(mprotect(area+page,page,PROT_NONE)==0);pid_t child=fork();assert(child>=0);
  if(!child){_Alignas(16) uint8_t saved[512];
   if(wide)__asm__ volatile("fxsave64 (%0); fxrstor64 (%1); fxrstor64 (%0)"::"r"(saved),"r"(input):"memory");
   else __asm__ volatile("fxsave64 (%0); fxrstor (%1); fxrstor64 (%0)"::"r"(saved),"r"(input):"memory");
   _exit(0);
  }
  int status;assert(waitpid(child,&status,0)==child&&WIFEXITED(status));unsigned code=WEXITSTATUS(status);
  printf("wide=%u readable_bytes=%u exit=%u\n",wide,available,code);assert(code==0||code==42);
 }
 assert(!munmap(area,page*2));return 0;
}
