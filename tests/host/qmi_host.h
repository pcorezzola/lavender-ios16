#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#define MIN(a,b) ((a)<(b)?(a):(b))
#define MAX(a,b) ((a)>(b)?(a):(b))
#define LCK_GRP_DECLARE(g,n) int g
#define LCK_MTX_DECLARE(m,g) int m
#define lck_mtx_lock(x) ((void)(x))
#define lck_mtx_unlock(x) ((void)(x))
extern uint64_t fake_ms; extern uint32_t arg_gps, arg_sim;
static inline uint64_t mach_absolute_time(void){return fake_ms*1000000u;}
static inline void absolutetime_to_nanoseconds(uint64_t a,uint64_t*n){*n=a;}
static inline int PE_parse_boot_argn(const char*k,void*v,int n){(void)n;uint32_t x=!strcmp(k,"lavgps")?arg_gps:arg_sim;memcpy(v,&x,4);return 1;}
