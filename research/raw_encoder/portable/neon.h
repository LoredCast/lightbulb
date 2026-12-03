#ifndef NEON_NEXT_H
#define NEON_NEXT_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdatomic.h>
#define N_ABI 2u
#define N_CODEC_LOSSLESS 1u
#define N_HEADER 96u
#define N_MAX_PAYLOAD (64u*1024u*1024u)
#define N_MAX_POOL (28u*1024u*1024u)
enum {N_OK=0,N_EMPTY=1,N_ARG=-1,N_STATE=-2,N_IO=-3,N_TIMEOUT=-4,N_FULL=-5,N_BAD=-6,N_HEALTH=-7};
enum {N_RAW=1,N_BLOCK=2,N_QUANT=3,N_ADAPT=4};
typedef struct {uint32_t w,h,bits,cfa,fps_n,fps_d,codec,param;} n_mode;
/* Samples are unsigned native uint16_t, with stride in samples and an explicit significant-bit shift.
   Adapter owns the lease until submit returns, and must verify before/after copy. */
typedef struct {const uint16_t *samples;size_t count,stride;uint32_t w,h,bits,cfa,shift,flags;uint64_t seq,ns;void *token;int (*check)(void *token);} n_frame;
typedef struct {uint32_t abi,id,flags;size_t (*bound)(const n_mode*);size_t (*encode)(const n_mode*,const uint16_t*,uint8_t*,size_t);int (*decode)(const n_mode*,const uint8_t*,size_t,uint16_t*,size_t);} n_codec;
/* Writer calls exclusively on consumer thread. open MUST create exclusively.
   Health must return nonzero for thermal, card or preview/ISP errors; free bytes
   must be trustworthy. All callbacks must return by their supplied deadline.
   A nonreturning firmware call cannot be preempted by this library. */
typedef struct {void *ctx;int (*open)(void*,uint64_t,uint32_t,uint64_t);int (*write)(void*,const uint8_t*,size_t,size_t*,uint64_t);int (*flush)(void*,uint64_t);int (*close)(void*,uint64_t);int (*health)(void*,uint64_t*,uint64_t);uint64_t (*clock_ns)(void*);} n_sink;
typedef struct {uint32_t type,segment,count;uint64_t session,seq,ns;n_mode mode;} n_record;
/* Append-only format plugin. prefix serializes one complete bounded header.
   Payload follows immediately; begin/end have no payload. Different formats
   can supply a writer plugin; seek-based formats need a separate adapter. */
typedef struct {uint32_t abi,id;size_t max_prefix;size_t (*prefix)(const n_record*,const uint8_t*,size_t,uint8_t*,size_t);} n_format;
typedef struct {uint64_t session,segment_limit,reserve_bytes,timeout_ns,drain_timeout_ns;uint32_t depth,write_chunk;bool allow_lossy;} n_config;
typedef struct {uint64_t accepted,written,bytes,short_writes,max_write_ns,max_encode_ns,max_record_ns;uint32_t high_water,segments;} n_stats;
typedef struct {uint64_t seq,ns;} n_slot;
typedef struct {
 n_config cfg;n_mode mode;n_sink sink;const n_codec *codec;const n_format *format;
 uint16_t *pool;uint8_t *scratch,*prefix;n_slot *slots;size_t pixels,bound;uint64_t seg_bytes,last_seq,last_ns,first_seq,producer_ns,finish_deadline;
 uint32_t segment,seg_count;bool opened,done;atomic_uint_fast64_t head,tail;atomic_uint high;atomic_int error;atomic_bool stop;
 n_stats stats;
} n_rec;
extern const n_codec n_raw_codec,n_block_codec,n_quant_codec,n_adapt_codec;
extern const n_format n_v2_format;
uint32_t n_crc(const void*,size_t);
int n_mode_valid(const n_mode*);
size_t n_raw_size(const n_mode*);
int n_init(n_rec*,const n_config*,const n_mode*,const n_codec*,const n_format*,const n_sink*,uint16_t*,size_t,n_slot*,size_t,uint8_t*,size_t,uint8_t*,size_t);
/* One producer only. Nonblocking (copy + lease validation); never invokes sink. */
int n_submit(n_rec*,const n_frame*);
/* One consumer only; drains one frame, rolling segment when needed. */
int n_drain(n_rec*);
/* Producer must be joined/stopped before finish or stats access. */
int n_finish(n_rec*);
void n_stop(n_rec*);
#endif
