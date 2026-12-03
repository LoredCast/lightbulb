#define _POSIX_C_SOURCE 200809L
#include "../portable/neon.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
/* Allocation trap for calls made by linked project code; does not instrument libc internals. */
static _Thread_local int noalloc;
void *__real_malloc(size_t);void *__real_calloc(size_t,size_t);void *__real_realloc(void*,size_t);
void *__wrap_malloc(size_t n){assert(!noalloc);return __real_malloc(n);}void *__wrap_calloc(size_t n,size_t s){assert(!noalloc);return __real_calloc(n,s);}void *__wrap_realloc(void*p,size_t n){assert(!noalloc);return __real_realloc(p,n);}
typedef struct{const char*root;int scenario;FILE*f;uint64_t time;unsigned calls,opens;uint64_t bytes;} mock;
static uint64_t clockf(void*v){return ((mock*)v)->time;}
static int openf(void*v,uint64_t session,uint32_t seg,uint64_t deadline){mock*m=v;(void)session;(void)deadline;char p[1024];snprintf(p,sizeof p,"%s/%06u.nr2",m->root,seg);m->f=fopen(p,"wbx");m->opens++;return !m->f;}
static int writef(void*v,const uint8_t*p,size_t n,size_t*a,uint64_t d){mock*m=v;(void)d;*a=0;m->calls++;if(m->scenario==2&&m->calls==3)m->time+=300000000;if(m->scenario==3&&m->calls==3)return -1;if(m->scenario==4&&m->calls==3)return 0;if(m->scenario==1&&n>1)n=1;if(m->scenario==6&&m->calls==3)m->time+=101000000;*a=fwrite(p,1,n,m->f);m->bytes+=*a;return *a!=n;}
static int flushf(void*v,uint64_t d){(void)d;mock*m=v;return fflush(m->f)||fsync(fileno(m->f));}
static int closef(void*v,uint64_t d){(void)d;mock*m=v;int e=fclose(m->f);m->f=NULL;return e;}
static int healthf(void*v,uint64_t*b,uint64_t d){(void)d;mock*m=v;*b=m->scenario==5&&m->calls>3?0:UINT64_MAX;return m->scenario==7&&m->calls>3;}
static int lease(void*v){return v?++*(int*)v>=2:0;}
static uint64_t ns(const n_mode*m,uint64_t i){return i*1000000000ull*m->fps_d/m->fps_n;}
static n_frame makeframe(n_mode*m,uint16_t*p,uint64_t i,int*token){return (n_frame){.samples=p,.count=(size_t)m->w*m->h,.stride=m->w,.w=m->w,.h=m->h,.bits=m->bits,.cfa=m->cfa,.seq=100+i,.ns=ns(m,i),.token=token,.check=lease};}
static void pixels(n_mode*m,uint16_t*p,uint64_t i){for(size_t j=0;j<(size_t)m->w*m->h;j++)p[j]=(uint16_t)((j/2+i*17+(j%2)*200)&((1u<<m->bits)-1));}
typedef struct{n_rec*r;n_mode*m;uint16_t*p;uint64_t n;atomic_bool done;} threaded;
static void *producer(void*v){threaded*t=v;noalloc=1;for(uint64_t i=0;i<t->n;i++){while(atomic_load(&t->r->head)-atomic_load(&t->r->tail)>=t->r->cfg.depth)sched_yield();pixels(t->m,t->p,i);n_frame f=makeframe(t->m,t->p,i,NULL);assert(!n_submit(t->r,&f));}noalloc=0;atomic_store(&t->done,true);return NULL;}
int main(int argc,char**argv){assert(argc==8);const char*path=argv[1];unsigned w=atoi(argv[2]),h=atoi(argv[3]),fps=atoi(argv[4]),codec=atoi(argv[5]);int sc=atoi(argv[6]);unsigned frames=atoi(argv[7]);assert(!mkdir(path,0700));n_mode m={w,h,12,0,fps,1,codec,codec>=3?4:0};const n_codec*k=codec==1?&n_raw_codec:codec==2?&n_block_codec:codec==3?&n_quant_codec:&n_adapt_codec;size_t n=(size_t)w*h,b=k->bound(&m);unsigned depth=3;uint16_t*p=malloc(n*2),*pool=malloc(n*2*depth);uint8_t*scratch=malloc(b),prefix[96];n_slot slots[3];assert(p&&pool&&scratch);mock ctx={.root=path,.scenario=sc};n_sink s={&ctx,openf,writef,flushf,closef,healthf,clockf};n_config c={.session=1234,.segment_limit=sc==8?(b+96)*3+192:2ull*1024*1024*1024,.reserve_bytes=4096,.timeout_ns=sc==2?500000000:100000000,.depth=depth,.write_chunk=65536,.allow_lossy=codec>=3};n_rec r;assert(!n_init(&r,&c,&m,k,&n_v2_format,&s,pool,n*depth,slots,3,scratch,b,prefix,sizeof prefix));int rc=0;noalloc=1;
if(sc==9){int token=0;pixels(&m,p,0);n_frame f=makeframe(&m,p,0,&token);rc=n_submit(&r,&f);assert(rc==N_BAD&&ctx.opens==0);}
else if(sc==10){for(unsigned i=0;i<depth+1;i++){pixels(&m,p,i);n_frame f=makeframe(&m,p,i,NULL);rc=n_submit(&r,&f);if(rc)break;}assert(rc==N_FULL);}
else if(sc==11){threaded t={.r=&r,.m=&m,.p=p,.n=frames};atomic_init(&t.done,false);pthread_t th;assert(!pthread_create(&th,NULL,producer,&t));while(!atomic_load(&t.done)||atomic_load(&r.head)!=atomic_load(&r.tail)){rc=n_drain(&r);assert(rc==0||rc==N_EMPTY);if(rc==N_EMPTY)sched_yield();}pthread_join(th,NULL);rc=0;}
else for(unsigned i=0;i<frames;i++){pixels(&m,p,i);n_frame f=makeframe(&m,p,i,NULL);rc=n_submit(&r,&f);if(rc)break;rc=n_drain(&r);if(rc)break;}
int result=n_finish(&r);noalloc=0;if(sc==3||sc==4||sc==5||sc==6||sc==7||sc==9||sc==10)assert(result<0);else assert(!result&&r.stats.written==frames);assert(r.stats.high_water<=depth);printf("scenario=%d mode=%ux%u@%u codec=%u rc=%d frames=%llu segments=%u high=%u short=%llu max_write_ns=%llu\n",sc,w,h,fps,codec,result,(unsigned long long)r.stats.written,r.stats.segments,r.stats.high_water,(unsigned long long)r.stats.short_writes,(unsigned long long)r.stats.max_write_ns);free(p);free(pool);free(scratch);return 0;}
