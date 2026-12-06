// Copyright (C) 2026 Sacrappy

/* The lifted 0x80731c40 as an oracle (tests/test_planeset_oracle.py copies its text into f_80731c40.h in a temporary folder at run time: nothing of the game is kept
   in the repo). A guest window is mapped at the runtime's host base for the lifted code's memory accesses. */
#include <math.h>
#define A64_POLL(c) ((void)0)
#include "a64.h"
#include <stdio.h>
#include <windows.h>
#include "f_80731c40.h"
void hos_fpcr_follow(void){}
uint8_t *oracle_mem(void){ return A64_PTR(0); }
int oracle_init(void){
  void *m = VirtualAlloc((void*)(A64_HOST_BASE + 0x10000), 0x100000, MEM_RESERVE|MEM_COMMIT, PAGE_READWRITE);
  void *t = VirtualAlloc((void*)(A64_HOST_BASE + 0x83e60000ULL), 0x2000, MEM_RESERVE|MEM_COMMIT, PAGE_READWRITE);
  void *u = VirtualAlloc((void*)(A64_HOST_BASE + 0x83f49000ULL), 0x1000, MEM_RESERVE|MEM_COMMIT, PAGE_READWRITE);
  return m && t && u;
}
void oracle_run(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint32_t w4, float s0, float s1){
  Ctx c; memset(&c,0,sizeof c);
  c.x[31]=0x80000; c.x[0]=x0; c.x[1]=x1; c.x[2]=x2; c.x[3]=x3; c.x[4]=w4;
  memcpy(c.vreg[0], &s0, 4); memcpy(c.vreg[1], &s1, 4);
  f_80731c40(&c);
}
