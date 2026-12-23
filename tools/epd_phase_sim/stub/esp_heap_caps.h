#pragma once
#include <stdlib.h>
#define MALLOC_CAP_8BIT 1
#define MALLOC_CAP_INTERNAL 2
#define MALLOC_CAP_SPIRAM 4
extern int sim_fail_alt;
static inline void* heap_caps_malloc(size_t n,int caps){ (void)caps; if(sim_fail_alt && (n==1024 || n==2560)) return NULL; return malloc(n);}
static inline void* heap_caps_calloc(size_t a,size_t b,int c){(void)c;return calloc(a,b);}
static inline void heap_caps_free(void* p){free(p);}
static inline void* heap_caps_aligned_alloc(size_t al,size_t n,int c){(void)c;void* p=NULL;if(posix_memalign(&p,al<sizeof(void*)?sizeof(void*):al,n)) return NULL;return p;}
