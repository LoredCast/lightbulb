/* POSIX file-source and disk sink for portable Neon, not a camera adapter.
 * Input: little-endian uint16 rows, no row padding; timeline: seq ns per line.
 * Output directory must not exist. Explicit mode; never guesses bit alignment. */
#define _POSIX_C_SOURCE 200809L
#include "../portable/neon.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <inttypes.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <fcntl.h>
#include <unistd.h>
typedef struct{const char*root;int fd,dir; } disk;
static uint64_t now(void*v){(void)v;struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))abort();return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;}
static int op(void*v,uint64_t session,uint32_t seg,uint64_t d){(void)d;disk*s=v;char name[80];snprintf(name,sizeof name,"%016" PRIx64 "_%06u.nr2",session,seg);s->fd=openat(s->dir,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);return s->fd<0;}
static int wr(void*v,const uint8_t*p,size_t n,size_t*a,uint64_t d){disk*s=v;ssize_t z;do{if(now(NULL)>d)return -1;z=write(s->fd,p,n);}while(z<0&&errno==EINTR);*a=z>0?(size_t)z:0;return z<0;}
static int fl(void*v,uint64_t d){(void)d;disk*s=v;return fsync(s->fd);}
static int cl(void*v,uint64_t d){(void)d;disk*s=v;int e=close(s->fd);s->fd=-1;return e||fsync(s->dir);}
static int health(void*v,uint64_t*b,uint64_t d){(void)d;disk*s=v;struct statvfs f;if(fstatvfs(s->dir,&f))return -1;if(f.f_frsize&&f.f_bavail>UINT64_MAX/f.f_frsize)*b=UINT64_MAX;else *b=(uint64_t)f.f_bavail*f.f_frsize;return 0;}
static int lease(void*v){(void)v;return 0;} /* host-owned immutable input, not a DMA lease */
static uint64_t number(const char*s,uint64_t max){char*e;errno=0;if(!s||!*s||*s=='-'){fprintf(stderr,"invalid number\n");exit(2);}uint64_t n=strtoull(s,&e,10);if(errno||*e||n>max){fprintf(stderr,"bad number: %s\n",s);exit(2);}return n;}
int main(int argc,char**argv){if(argc!=14){fprintf(stderr,"usage: replay RAW16 TIMELINE OUT WIDTH HEIGHT BITS CFA FPS_NUM FPS_DEN SHIFT CODEC PARAM SESSION\nCFA 0 RGGB, 1 GRBG, 2 BGGR, 3 GBRG; codecs 1 raw, 2 lossless block, 3 opt-in lossy (PARAM shift), 4 opt-in adaptive (PARAM code bits); session nonzero decimal.\n");return 2;}n_mode m={(uint32_t)number(argv[4],16384),(uint32_t)number(argv[5],16384),(uint32_t)number(argv[6],16),(uint32_t)number(argv[7],3),(uint32_t)number(argv[8],UINT32_MAX),(uint32_t)number(argv[9],UINT32_MAX),(uint32_t)number(argv[11],4),(uint32_t)number(argv[12],15)};unsigned shift=number(argv[10],16);uint64_t session=number(argv[13],UINT64_MAX);if(!n_mode_valid(&m)||shift>16-m.bits||!session||!m.codec)return 2;const n_codec*k=m.codec==1?&n_raw_codec:m.codec==2?&n_block_codec:m.codec==3?&n_quant_codec:&n_adapt_codec;size_t n=(size_t)m.w*m.h,b=k->bound(&m);if(!b||n>N_MAX_POOL/2)return 2;FILE*raw=fopen(argv[1],"rb"),*timeline=fopen(argv[2],"r");if(!raw||!timeline){perror("input");return 2;}if(mkdir(argv[3],0700)){perror("new output dir");return 2;}disk ctx={.root=argv[3],.fd=-1,.dir=open(argv[3],O_RDONLY|O_DIRECTORY)};if(ctx.dir<0)return 2;uint16_t*input=malloc(n*2),*pool=malloc(n*2);uint8_t*scratch=malloc(b),prefix[N_HEADER];n_slot slot;n_rec r;n_config cfg={.session=session,.segment_limit=2ull*1024*1024*1024,.reserve_bytes=16ull*1024*1024,.timeout_ns=5000000000ull,.depth=1,.write_chunk=65536,.allow_lossy=m.codec>=3};n_sink sink={&ctx,op,wr,fl,cl,health,now};int e=n_init(&r,&cfg,&m,k,&n_v2_format,&sink,pool,n,&slot,1,scratch,b,prefix,sizeof prefix);if(!input||e){fprintf(stderr,"init failed %d\n",e);return 2;}char line[256];uint64_t begin=now(NULL);while(fgets(line,sizeof line,timeline)){uint64_t seq,ns;char extra;if(sscanf(line,"%" SCNu64 " %" SCNu64 " %c",&seq,&ns,&extra)!=2||!strchr(line,'\n')){e=N_BAD;break;}if(fread(input,2,n,raw)!=n){e=N_BAD;break;}/* Convert little-endian bytes on big-endian hosts. */uint8_t*bytes=(uint8_t*)input;for(size_t i=0;i<n;i++)input[i]=(uint16_t)(bytes[2*i]|(bytes[2*i+1]<<8));n_frame f={.samples=input,.count=n,.stride=m.w,.w=m.w,.h=m.h,.bits=m.bits,.cfa=m.cfa,.shift=shift,.seq=seq,.ns=ns,.check=lease};if((e=n_submit(&r,&f))||(e=n_drain(&r)))break;}if(!e&&(ferror(timeline)||ferror(raw)||fgetc(raw)!=EOF||!r.stats.accepted))e=N_BAD;if(e){atomic_store(&r.error,e);}int result=n_finish(&r);uint64_t elapsed=now(NULL)-begin;printf("result=%d frames=%" PRIu64 " segments=%u bytes=%" PRIu64 " max_encode_ns=%" PRIu64 " max_chunk_ns=%" PRIu64 " elapsed_ns=%" PRIu64 "\n",result,r.stats.written,r.stats.segments,r.stats.bytes,r.stats.max_encode_ns,r.stats.max_write_ns,elapsed);fclose(raw);fclose(timeline);close(ctx.dir);free(input);free(pool);free(scratch);return result?1:0;}
