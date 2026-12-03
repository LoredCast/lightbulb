#include "neon.h"
/* Canonical little-endian bit stream, independent of host endianness. */
int n_mode_valid(const n_mode*m){return m&&m->w&&m->h&&!(m->w&1)&&m->w<=16384&&m->h<=16384&&m->bits>=8&&m->bits<=16&&m->cfa<4&&m->fps_n&&m->fps_d&&(uint64_t)m->w*m->h*2<=N_MAX_PAYLOAD;}
size_t n_raw_size(const n_mode*m){return n_mode_valid(m)?((size_t)m->w*m->h*m->bits+7)/8:0;}
static size_t quant_size(const n_mode*m){return n_mode_valid(m)&&m->param>=1&&m->param<m->bits?((size_t)m->w*m->h*(m->bits-m->param)+7)/8:0;}
static size_t block_size(const n_mode*m){size_t n=n_raw_size(m);return n?n+1:0;}
typedef struct {uint8_t*p;uint32_t acc;unsigned bits;size_t pos;} bw;
static void put(bw*b,uint32_t v,unsigned k){b->acc|=v<<b->bits;b->bits+=k;while(b->bits>=8){b->p[b->pos++]=(uint8_t)b->acc;b->acc>>=8;b->bits-=8;}}
static size_t end(bw*b){if(b->bits)b->p[b->pos++]=(uint8_t)b->acc;return b->pos;}
typedef struct {const uint8_t*p;size_t n,pos;uint32_t acc;unsigned bits;} br;
static int get(br*b,unsigned k,uint32_t*v){while(b->bits<k){if(b->pos==b->n)return 0;b->acc|=(uint32_t)b->p[b->pos++]<<b->bits;b->bits+=8;}*v=b->acc&((1u<<k)-1);b->acc>>=k;b->bits-=k;return 1;}
static int clean(br*b){return b->pos==b->n&&b->acc==0;}
static size_t pack(const n_mode*m,const uint16_t*s,uint8_t*out,size_t cap,unsigned shift){size_t n=(size_t)m->w*m->h;unsigned bits=m->bits-shift;size_t z=(n*bits+7)/8;if(cap<z)return 0;uint32_t max=(1u<<m->bits)-1,invalid=0;
 if(bits==12){for(size_t i=0;i<n;i+=2){unsigned a=s[i],c=s[i+1];invalid|=a|c;a>>=shift;c>>=shift;*out++=(uint8_t)a;*out++=(uint8_t)((a>>8)|(c<<4));*out++=(uint8_t)(c>>4);}return invalid>max?0:z;}
 if(bits==8){for(size_t i=0;i<n;i++){invalid|=s[i];out[i]=(uint8_t)(s[i]>>shift);}return invalid>max?0:z;}
 if(bits==16){for(size_t i=0;i<n;i++){out[i*2]=(uint8_t)s[i];out[i*2+1]=(uint8_t)(s[i]>>8);}return z;}
 bw b={.p=out};for(size_t i=0;i<n;i++){if(s[i]>max)return 0;put(&b,s[i]>>shift,bits);}return end(&b);}
static int unpack(const n_mode*m,const uint8_t*in,size_t len,uint16_t*d,size_t cap,unsigned shift){size_t n=(size_t)m->w*m->h;unsigned bits=m->bits-shift;if(cap<n||len!=(n*bits+7)/8)return 0;br b={.p=in,.n=len};for(size_t i=0;i<n;i++){uint32_t v;if(!get(&b,bits,&v))return 0;d[i]=(uint16_t)(v<<shift);}return clean(&b);}
static size_t raw_enc(const n_mode*m,const uint16_t*s,uint8_t*d,size_t c){return n_raw_size(m)&&s&&d?pack(m,s,d,c,0):0;}
static int raw_dec(const n_mode*m,const uint8_t*s,size_t n,uint16_t*d,size_t c){return n_raw_size(m)&&s&&d&&unpack(m,s,n,d,c,0);}
static size_t quant_enc(const n_mode*m,const uint16_t*s,uint8_t*d,size_t c){return quant_size(m)&&s&&d?pack(m,s,d,c,m->param):0;}
static int quant_dec(const n_mode*m,const uint8_t*s,size_t n,uint16_t*d,size_t c){return quant_size(m)&&s&&d&&unpack(m,s,n,d,c,m->param);}
/* Fast same-color DPCM, 32-pixel blocks, max-width residual packing.
   Block tag 255 = raw block, 0..17 = zigzag residual bit width.
   Frame tag 0 = full raw fallback, 1 = block stream. */
static size_t block_enc(const n_mode*m,const uint16_t*s,uint8_t*d,size_t cap){size_t raw=n_raw_size(m);if(!raw||!s||!d||cap<raw+1)return 0;size_t n=(size_t)m->w*m->h,pos=1;uint32_t max=(1u<<m->bits)-1;for(size_t i=0;i<n;i++)if(s[i]>max)return 0;d[0]=1;for(size_t y=0;y<m->h;y++)for(size_t x=0;x<m->w;x+=32){size_t z=m->w-x<32?m->w-x:32;const uint16_t*a=s+y*m->w+x;uint32_t rr[32],mask=0;for(size_t i=2;i<z;i++){int v=(int)a[i]-a[i-2];rr[i]=v<0?(uint32_t)(-2*v-1):(uint32_t)(2*v);mask|=rr[i];}unsigned k=0;while(mask){k++;mask>>=1;}size_t rb=(z*m->bits+7)/8,cb=(2*m->bits+(z-2)*k+7)/8;bool use=cb<rb;size_t b=use?cb:rb;if(pos+1+b>raw+1)goto fallback;d[pos++]=use?k:255;bw wr={.p=d+pos};if(use){put(&wr,a[0],m->bits);put(&wr,a[1],m->bits);for(size_t i=2;i<z;i++)put(&wr,rr[i],k);}else for(size_t i=0;i<z;i++)put(&wr,a[i],m->bits);pos+=end(&wr);}return pos;
fallback:d[0]=0;return pack(m,s,d+1,cap-1,0)?raw+1:0;}
static int block_dec(const n_mode*m,const uint8_t*s,size_t len,uint16_t*d,size_t cap){size_t raw=n_raw_size(m);if(!raw||!s||!d||!len||len>raw+1||cap<(size_t)m->w*m->h)return 0;if(!s[0])return unpack(m,s+1,len-1,d,cap,0);if(s[0]!=1)return 0;size_t pos=1;uint32_t max=(1u<<m->bits)-1;for(size_t y=0;y<m->h;y++)for(size_t x=0;x<m->w;x+=32){size_t z=m->w-x<32?m->w-x:32;if(pos>=len)return 0;unsigned k=s[pos++];if(k!=255&&k>m->bits+1)return 0;size_t b=((k==255?z*m->bits:2*m->bits+(z-2)*k)+7)/8;if(b>len-pos)return 0;br rd={.p=s+pos,.n=b};uint16_t*a=d+y*m->w+x;for(size_t i=0;i<z;i++){uint32_t v;if(!get(&rd,k==255||i<2?m->bits:k,&v))return 0;if(k!=255&&i>=2){int sample=(int)a[i-2]+((v&1)?-(int)((v+1)/2):(int)(v/2));if(sample<0||(uint32_t)sample>max)return 0;v=(uint32_t)sample;}a[i]=(uint16_t)v;}if(!clean(&rd))return 0;pos+=b;}return pos==len;}
const n_codec n_raw_codec={N_ABI,N_RAW,N_CODEC_LOSSLESS,n_raw_size,raw_enc,raw_dec};
const n_codec n_block_codec={N_ABI,N_BLOCK,N_CODEC_LOSSLESS,block_size,block_enc,block_dec};
const n_codec n_quant_codec={N_ABI,N_QUANT,0,quant_size,quant_enc,quant_dec};

/* Fixed-rate, bounded-loss adaptive per-Bayer-row blocks. 64 samples, two
 * local ranges (one per color parity), 8-byte LE min/step header, k-bit codes.
 * k=4 is 5 bits/sample for full blocks. This is not a lossless codec. */
static size_t adapt_size(const n_mode*m){if(!n_mode_valid(m)||m->param<2||m->param>8||m->param>=m->bits)return 0;size_t full=m->w/64,tail=m->w%64,k=m->param;return m->h*(full*(8+8*k)+(tail?8+(tail*k+7)/8:0));}
static void a16(uint8_t*p,unsigned v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static unsigned g16(const uint8_t*p){return p[0]|((unsigned)p[1]<<8);}
static size_t adapt_enc(const n_mode*m,const uint16_t*s,uint8_t*d,size_t cap){size_t bound=adapt_size(m);if(!bound||!s||!d||cap<bound)return 0;unsigned max=(1u<<m->bits)-1,levels=(1u<<m->param)-1;size_t pos=0;for(size_t y=0;y<m->h;y++)for(size_t x=0;x<m->w;x+=64){size_t z=m->w-x<64?m->w-x:64;const uint16_t*a=s+y*m->w+x;unsigned lo[2]={max,max},hi[2]={0,0},step[2];for(size_t i=0;i<z;i++){unsigned v=a[i],j=i&1;if(v>max)return 0;if(v<lo[j])lo[j]=v;if(v>hi[j])hi[j]=v;}for(unsigned j=0;j<2;j++){step[j]=(hi[j]-lo[j]+levels-1)/levels;a16(d+pos+4*j,lo[j]);a16(d+pos+4*j+2,step[j]);}pos+=8;if(m->param==4){for(size_t i=0;i<z;i+=2){unsigned q0=step[0]?(a[i]-lo[0]+step[0]/2)/step[0]:0,q1=step[1]?(a[i+1]-lo[1]+step[1]/2)/step[1]:0;if(q0>levels)q0=levels;if(q1>levels)q1=levels;d[pos++]=(uint8_t)(q0|(q1<<4));}}else{bw b={.p=d+pos};for(size_t i=0;i<z;i++){unsigned j=i&1,q=step[j]?(a[i]-lo[j]+step[j]/2)/step[j]:0;if(q>levels)q=levels;put(&b,q,m->param);}pos+=end(&b);}}return pos;}
static int adapt_dec(const n_mode*m,const uint8_t*s,size_t n,uint16_t*d,size_t cap){size_t bound=adapt_size(m);if(!bound||!s||!d||n!=bound||cap<(size_t)m->w*m->h)return 0;unsigned max=(1u<<m->bits)-1,levels=(1u<<m->param)-1;size_t pos=0;for(size_t y=0;y<m->h;y++)for(size_t x=0;x<m->w;x+=64){size_t z=m->w-x<64?m->w-x:64,bytes=(z*m->param+7)/8;unsigned lo[2],step[2];for(unsigned j=0;j<2;j++){lo[j]=g16(s+pos+4*j);step[j]=g16(s+pos+4*j+2);if(lo[j]>max||step[j]>(max-lo[j]+levels-1)/levels)return 0;}pos+=8;br b={.p=s+pos,.n=bytes};for(size_t i=0;i<z;i++){uint32_t q;unsigned j=i&1;if(!get(&b,m->param,&q)||(!step[j]&&q))return 0;unsigned v=lo[j]+q*step[j];d[y*m->w+x+i]=(uint16_t)(v>max?max:v);}if(!clean(&b))return 0;pos+=bytes;}return pos==n;}
const n_codec n_adapt_codec={N_ABI,N_ADAPT,0,adapt_size,adapt_enc,adapt_dec};
