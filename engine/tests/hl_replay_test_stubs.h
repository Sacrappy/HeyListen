// Copyright (C) 2026 Sacrappy

/* What host/hl_replay.c takes from the engine, for tests/hl_replay_test.c (HL_REPLAY_TEST): a made-up register file and guest memory
   window, the log into a buffer the test reads, the clock, and the translated-function lookup the test fills. */
#ifndef HL_REPLAY_TEST_STUBS_H
#define HL_REPLAY_TEST_STUBS_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef A64_H   /* (the oracle tests, tests/hl_oracle_env.h, include the real a64.h first: its Ctx and A64Fn) */
typedef struct Ctx { uint64_t x[32]; uint64_t vreg[32][2]; uint64_t fpcr, fpsr; uint8_t n, z, c, v; } Ctx;
typedef void (*A64Fn)(Ctx *);
#endif
extern uint8_t *rt_mem;
#define GP(a) ((void *)(rt_mem + (uint64_t)(a)))
#define HOS_WRITTEN(p, n) ((void)(p), (void)(n))
void hos_log(const char *fmt, ...);
int64_t hos_now_ns(void);
A64Fn hl_translated(uint64_t guest);
int hl_supported_build(void);
#endif
