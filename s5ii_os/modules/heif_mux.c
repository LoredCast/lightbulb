/*
 * MIAF/HEIF single-frame muxer (modules/heif_mux.c)
 *
 * Takes the four things an encoder already has - VPS/SPS/PPS plus one image NAL -
 * and emits a complete .HIF byte stream. No ISP, no allocator, no libc:
 * the only external symbol is memcpy().
 *
 * Scope: this is the last stage only. Sony's implementation is
 * RAW -> digital processing -> HEVC -> MPEG-A MIAF; we inherit the first two
 * from the existing camera pipeline and implement the third.
 *
 * Verified byte-identical across x86, aarch64 (qemu-user) and aarch64 bare metal
 * (qemu-system -M virt, -ffreestanding -nostdlib). See host_test/heif_mux_test.c.
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "heif_mux.h"

#define MAX_ARRAYS 3

/* ---------- 极简 bit reader，只解 SPS 到 bit_depth ---------- */
typedef struct { const uint8_t *d; size_t n; size_t p; } br_t;

static int br_bit(br_t *b) {
    if (b->p >> 3 >= b->n) return 0;
    int v = (b->d[b->p >> 3] >> (7 - (b->p & 7))) & 1;
    b->p++;
    return v;
}
static uint32_t br_bits(br_t *b, int n) {
    uint32_t v = 0;
    while (n--) v = (v << 1) | (uint32_t)br_bit(b);
    return v;
}
static uint32_t br_ue(br_t *b) {
    int z = 0;
    while (br_bit(b) == 0) z++;
    if (z == 0) return 0;
    return (uint32_t)((1u << z) - 1 + br_bits(b, z));
}

/* 去 emulation prevention bytes（03 00 00 -> 00 00） */
static size_t epb_strip(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    size_t i = 0, o = 0; int z = 0;
    while (i < n && o < cap) {
        if (z >= 2 && in[i] == 0x03) { i++; z = 0; continue; }
        out[o++] = in[i];
        if (in[i] == 0) z++; else z = 0;
        i++;
    }
    return o;
}

typedef struct {
    uint8_t  profile_space, tier, profile_idc;
    uint32_t compat;
    uint8_t  constraint[6];
    uint8_t  level_idc;
    uint8_t  chroma_format_idc, bd_luma, bd_chroma;
    uint16_t width, height;
} sps_info_t;

/* 完整解析（含 width/height/chroma/bitdepth），用于给出 ispe 与 pixi */
static int sps_parse_full(const uint8_t *nal, size_t len, sps_info_t *out) {
    uint8_t tmp[512];
    if (len < 3) return -1;
    size_t n = epb_strip(nal + 2, len - 2, tmp, sizeof(tmp));
    br_t b = { tmp, n, 0 };
    br_bits(&b, 4);
    int max_sub = (int)br_bits(&b, 3);
    br_bits(&b, 1);
    out->profile_space = (uint8_t)br_bits(&b, 2);
    out->tier = (uint8_t)br_bits(&b, 1);
    out->profile_idc = (uint8_t)br_bits(&b, 5);
    out->compat = br_bits(&b, 32);
    for (int i = 0; i < 6; i++) out->constraint[i] = (uint8_t)br_bits(&b, 8);
    out->level_idc = (uint8_t)br_bits(&b, 8);
    for (int i = 0; i < max_sub; i++) { br_bits(&b, 1); }
    if (max_sub > 0) for (int i = max_sub; i < 8; i++) br_bits(&b, 2);
    for (int i = 0; i < max_sub; i++) br_bits(&b, 88);
    br_ue(&b);                                   /* sps_seq_parameter_set_id */
    out->chroma_format_idc = (uint8_t)br_ue(&b);
    if (out->chroma_format_idc == 3) br_bit(&b);
    out->width = (uint16_t)br_ue(&b);
    out->height = (uint16_t)br_ue(&b);
    if (br_bit(&b)) { for (int i = 0; i < 4; i++) br_ue(&b); }
    out->bd_luma = (uint8_t)(br_ue(&b) + 8);
    out->bd_chroma = (uint8_t)(br_ue(&b) + 8);
    return 0;
}

/* ---------- box 写入 ---------- */
static size_t put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
    return 4;
}
static size_t put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; return 2;
}
static size_t put_type(uint8_t *p, const char *t) {
    memcpy(p, t, 4); return 4;
}
/* 写 box 头，返回头部长度；payload 由调用者填 */
static size_t box_open(uint8_t *p, const char *type, uint32_t payload_len) {
    put32(p, payload_len + 8);
    put_type(p + 4, type);
    return 8;
}

/* ---------- hvcC ---------- */
static size_t hvcc_build(uint8_t *out,
                         const sps_info_t *sps,
                         const uint8_t *vps, uint16_t vps_len,
                         const uint8_t *spsn, uint16_t sps_len,
                         const uint8_t *pps, uint16_t pps_len) {
    uint8_t *p = out;
    *p++ = 1;
    *p++ = (uint8_t)((sps->profile_space << 6) | (sps->tier << 5) | (sps->profile_idc & 0x1F));
    p += put32(p, sps->compat);
    memcpy(p, sps->constraint, 6); p += 6;
    *p++ = sps->level_idc;
    p += put16(p, 0xF000);                 /* min_spatial_segmentation_idc */
    *p++ = 0xFC;                           /* parallelismType = 0 */
    *p++ = (uint8_t)(0xFC | (sps->chroma_format_idc & 3));
    *p++ = (uint8_t)(0xF8 | ((sps->bd_luma - 8) & 7));
    *p++ = (uint8_t)(0xF8 | ((sps->bd_chroma - 8) & 7));
    p += put16(p, 0);                      /* avgFrameRate */
    *p++ = 0x0F;                           /* constFR=0,numTL=1,tidNested=1,lenSize=4 */
    *p++ = 3;                              /* numOfArrays */
    struct { uint8_t type; const uint8_t *d; uint16_t n; } arr[3] = {
        /* 注意：vps/sps/pps 是原始 NAL，含 emulation prevention */
        { 32, vps,  vps_len  }, { 33, spsn, sps_len }, { 34, pps, pps_len }
    };
    for (int i = 0; i < 3; i++) {
        *p++ = (uint8_t)(0x80 | arr[i].type);
        p += put16(p, 1);
        p += put16(p, arr[i].n);
        memcpy(p, arr[i].d, arr[i].n); p += arr[i].n;
    }
    return (size_t)(p - out);
}

/* ---------- 顶层 ---------- */
/* heif_in_t 定义见 include/heif_mux.h */

/* 预计算文件总长 */
size_t heif_file_size(const heif_in_t *in) {
    sps_info_t si; memset(&si, 0, sizeof(si));
    if (sps_parse_full(in->sps, in->sps_len, &si)) return 0;
    uint8_t hv[256];
    size_t hv_len = hvcc_build(hv, &si, in->vps, in->vps_len, in->sps, in->sps_len, in->pps, in->pps_len);
    size_t ipco = 8 + (8 + hv_len) + 19 + 20 + 16;        /* hvcC + colr + ispe + pixi */
    size_t ipma = 8 + 4 + 4 + 2 + 1 + 4;
    size_t iprp = 8 + ipco + ipma;
    size_t iinf = 8 + 4 + 2 + (8 + 4 + 2 + 2 + 4 + 1);
    size_t iloc = 8 + 4 + 2 + 2 + 2 + 4 + 2 + 4 + 4;
    size_t pitm = 8 + 4 + 2;
    size_t hdlr = 8 + 4 + 4 + 4 + 12 + 1;
    size_t meta = 8 + 4 + hdlr + pitm + iloc + iinf + iprp;
    size_t ftyp = 28;
    size_t mdat = 8 + 4 + in->pic_len;
    return ftyp + meta + mdat + 64;   /* 上界，实际以 heif_write 返回值为准 */
}

/* 生成完整文件；返回写入字节数，0 表示失败 */
size_t heif_write(uint8_t *out, size_t cap, const heif_in_t *in) {
    sps_info_t si; memset(&si, 0, sizeof(si));
    if (sps_parse_full(in->sps, in->sps_len, &si)) return 0;
    if (si.width != in->width || si.height != in->height) return 0;   /* 自洽守卫 */

    uint8_t hv[256];
    size_t hv_len = hvcc_build(hv, &si, in->vps, in->vps_len, in->sps, in->sps_len, in->pps, in->pps_len);

    size_t total = heif_file_size(in);
    if (total == 0 || total > cap) return 0;

    uint8_t *p = out;

    /* ftyp */
    p += box_open(p, "ftyp", 20);
    p += put_type(p, "heic");
    p += put32(p, 0);
    p += put_type(p, "mif1");
    p += put_type(p, "heic");
    p += put_type(p, "miaf");

    /* meta：长度先占位，写完回填 */
    size_t meta_size_pos = (size_t)(p - out);
    p += box_open(p, "meta", 0);
    p += put32(p, 0);    /* version/flags */

    /* hdlr */
    p += box_open(p, "hdlr", 25);
    p += put32(p, 0);              /* version/flags */
    p += put32(p, 0);              /* pre_defined */
    p += put_type(p, "pict");
    memset(p, 0, 12); p += 12;
    *p++ = 0;

    /* pitm */
    p += box_open(p, "pitm", 6);
    p += put32(p, 0);
    p += put16(p, 1);

    /* iloc：base_offset 指向 mdat payload（绝对偏移） */
    size_t iloc_off_pos;
    {
        p += box_open(p, "iloc", 26);
        p += put32(p, 0);
        *p++ = 0x44; *p++ = 0x40;      /* offset=4,length=4,base=4 */
        p += put16(p, 1);
        p += put16(p, 1); p += put16(p, 0);
        iloc_off_pos = (size_t)(p - out);
        p += put32(p, 0);   /* base_offset 占位，末尾回填 */
        p += put16(p, 1);
        p += put32(p, 0);
        p += put32(p, in->pic_len + 4);   /* extent 含 4 字节长度前缀 */
    }

    /* iinf -> infe(hvc1) */
    p += box_open(p, "iinf", 27);
    p += put32(p, 0);
    p += put16(p, 1);
    p += box_open(p, "infe", 13);
    p += put32(p, (uint32_t)(2 << 24));       /* version=2 */
    p += put16(p, 1);
    p += put16(p, 0);
    p += put_type(p, "hvc1");
    *p++ = 0;

    /* iprp */
    {
        size_t iprp_pos = (size_t)(p - out);
        p += box_open(p, "iprp", 0); (void)iprp_pos;   /* 长度稍后回填 */
        size_t ipco_pos = (size_t)(p - out);
        p += box_open(p, "ipco", 0);

        /* hvcC */
        p += box_open(p, "hvcC", (uint32_t)hv_len);
        memcpy(p, hv, hv_len); p += hv_len;

        /* colr nclx */
        p += box_open(p, "colr", 11);
        p += put_type(p, "nclx");
        p += put16(p, 1); p += put16(p, 1); p += put16(p, 1);
        *p++ = 0;

        /* ispe */
        p += box_open(p, "ispe", 12);
        p += put32(p, 0);
        p += put32(p, in->width);
        p += put32(p, in->height);

        /* pixi */
        p += box_open(p, "pixi", 8);
        p += put32(p, 0);
        *p++ = 3;
        *p++ = in->bitdepth; *p++ = in->bitdepth; *p++ = in->bitdepth;

        /* 回填 ipco 长度 */
        {
            size_t ipco_len = (size_t)(p - out) - ipco_pos;
            put32(out + ipco_pos, (uint32_t)ipco_len);
        }

        /* ipma */
        p += box_open(p, "ipma", 15);
        p += put32(p, 0);
        p += put32(p, 1);
        p += put16(p, 1);
        *p++ = 4;
        *p++ = 0x81; *p++ = 0x02; *p++ = 0x03; *p++ = 0x04;

        /* 回填 iprp 长度 */
        {
            size_t iprp_len = (size_t)(p - out) - iprp_pos;
            put32(out + iprp_pos, (uint32_t)iprp_len);
        }
    }

    /* mdat */
    p += box_open(p, "mdat", (uint32_t)(4 + in->pic_len));
    p += put32(p, in->pic_len);
    memcpy(p, in->pic, in->pic_len); p += in->pic_len;

    {
        size_t real = (size_t)(p - out);
        size_t mdat_payload_off = real - (size_t)in->pic_len - 4;
        put32(out + iloc_off_pos, (uint32_t)mdat_payload_off);
        size_t mdat_total = 8 + 4 + (size_t)in->pic_len;
        size_t meta_real = real - 28 - mdat_total;
        put32(out + meta_size_pos, (uint32_t)meta_real);
    }
    return (size_t)(p - out);
}
