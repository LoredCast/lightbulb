/*
 * Host verification suite for Path 2: /dev/sdd1 (Slot 2) Block-Device Interposer
 * (linux/lb_sdd1_test.c)
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "lb_sdd_abi.h"

/* Include bridge core directly for host testing */
#include "lb_sdd1_bridge.c"

static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("  PASS: %s\n", msg); } \
    else      { printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); g_fail++; } \
} while (0)

typedef struct {
    uint8_t *disk;
    uint64_t sectors;
    uint32_t syncs;
} mem_ssd_t;

static int mem_read(void *ctx, uint64_t lba, uint32_t count, void *dst)
{
    mem_ssd_t *m = (mem_ssd_t *)ctx;
    if (lba + count > m->sectors) return -5;
    memcpy(dst, m->disk + lba * LB_SDD_SECTOR_SIZE, (size_t)count * LB_SDD_SECTOR_SIZE);
    return 0;
}

static int mem_write(void *ctx, uint64_t lba, uint32_t count, const void *src)
{
    mem_ssd_t *m = (mem_ssd_t *)ctx;
    if (lba + count > m->sectors) return -5;
    memcpy(m->disk + lba * LB_SDD_SECTOR_SIZE, src, (size_t)count * LB_SDD_SECTOR_SIZE);
    return 0;
}

static int mem_sync(void *ctx)
{
    ((mem_ssd_t *)ctx)->syncs++;
    return 0;
}

static int copy_sector(void *dst, const void *src, size_t n)
{
    memcpy(dst, src, n);
    return 0;
}

int main(int argc, char **argv)
{
    printf("=== Lightbulb OS Path 2: /dev/sdd1 (Slot 2) Interposer Tests ===\n");
    const uint64_t kSectors = 8192U; /* 4 MiB virtual SSD */
    uint8_t *disk = (uint8_t *)calloc(kSectors, LB_SDD_SECTOR_SIZE);
    if (!disk) return 1;

    /* Seed fake exFAT boot sector at LBA 0 */
    memcpy(disk + 3, "EXFAT   ", 8);
    disk[510] = 0x55; disk[511] = 0xAA;

    mem_ssd_t ssd = { .disk = disk, .sectors = kSectors, .syncs = 0 };
    lb_sdd1_bridge_t br;
    lb_sdd1_init(&br);

    /* 1. Slot 1 (/dev/sdd0) MUST always pass through untouched (returns 1) */
    uint32_t det = 0xDEADBEEFU;
    CHECK(lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT1, LB_SDD_IOC_SECTOR_COUNT, &det, sizeof(det)) == 1 &&
          det == 0xDEADBEEFU && br.slot1_passthroughs == 1U,
          "Slot 1 (/dev/sdd0) passes straight through untouched to stock sdd.ko");

    /* 2. Before SSD attach, Slot 2 reports card absent */
    CHECK(lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_SECTOR_COUNT, &det, sizeof(det)) == 0 &&
          det == 0U,
          "Slot 2 (/dev/sdd1) reports card absent before attach");

    /* 3. Attach virtual SSD backend */
    lb_sdd1_backend_t be = {
        .read_sectors = mem_read, .write_sectors = mem_write, .sync = mem_sync,
        .ctx = &ssd, .total_sectors = kSectors, .attached = true, .read_only = false
    };
    CHECK(lb_sdd1_attach(&br, &be) == 0, "Attach virtual USB-C SSD to Slot 2 bridge");

    /* 4. Replay exact dfs mount sequence: detect -> card_type -> card_info -> read LBA 0 */
    uint32_t ctype = 0, last_err = 99;
    lb_sdd_card_info_t info;
    memset(&info, 0, sizeof(info));
    CHECK(lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_SECTOR_COUNT, &det, 4) == 0 && det == kSectors &&
          lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_CARD_TYPE, &ctype, 4) == 0 && ctype == 2U &&
          lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_CARD_INFO, &info, sizeof(info)) == 0 &&
          info.csd[0]==0x40 && info.csd[9]==7 && !memcmp(info.cid+3, "USBSD",5) &&
          lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_GET_LAST_ERR, &last_err, 4) == 0 && last_err == 0U,
          "dfs mount ioctl sequence (0x5D05/0x5D0B/0x5D07/0x5D10) returns CID and CSD");

    uint8_t sec0[512];
    memset(sec0, 0, sizeof(sec0));
    lb_sdd_rw_req_t rreq = { .buf_ptr = (uint64_t)(uintptr_t)sec0, .lba = 0U, .sector_count = 1U };
    CHECK(lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_READ_SECTORS, &rreq, sizeof(rreq)) == 0 &&
          memcmp(sec0 + 3, "EXFAT   ", 8) == 0 && sec0[510] == 0x55 && sec0[511] == 0xAA,
          "0xC0105D0E (SDD_Read) reads exFAT boot sector from backing SSD");

    /* 5. Multi-sector H.265 MOV stream write + sync + readback verification */
    uint8_t wbuf[65536], rbuf[65536];
    for (size_t i = 0; i < sizeof(wbuf); i++) wbuf[i] = (uint8_t)((i * 37U + 13U) & 0xFFU);
    lb_sdd_rw_req_t wreq = { .buf_ptr = (uint64_t)(uintptr_t)wbuf, .lba = 1024U, .sector_count = 128U };
    lb_sdd_rw_req_t vreq = { .buf_ptr = (uint64_t)(uintptr_t)rbuf, .lba = 1024U, .sector_count = 128U };
    CHECK(lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_WRITE_SECTORS, &wreq, sizeof(wreq)) == 0 &&
          lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_SYNC_11, NULL, 0) == 0 && ssd.syncs == 1U &&
          lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_READ_SECTORS, &vreq, sizeof(vreq)) == 0 &&
          memcmp(wbuf, rbuf, sizeof(wbuf)) == 0 &&
          br.sectors_written == 128U && br.sectors_read == 129U,
          "0xC0105D0F (SDD_Write) + sync + readback verified byte-for-byte (64 KiB)");

    /* 6. Bounds & integer overflow rejection */
    lb_sdd_rw_req_t oob1 = { .buf_ptr = (uint64_t)(uintptr_t)rbuf, .lba = (uint32_t)kSectors - 2U, .sector_count = 4U };
    lb_sdd_rw_req_t oob2 = { .buf_ptr = (uint64_t)(uintptr_t)rbuf, .lba = 0xFFFFFFFEU, .sector_count = 8U };
    CHECK(lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_WRITE_SECTORS, &oob1, sizeof(oob1)) == -22 &&
          lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_READ_SECTORS, &oob2, sizeof(oob2)) == -22,
          "Out-of-bounds and 32-bit-wrap LBA requests rejected cleanly (-EINVAL)");

    /* 7. Clean detach / hot-unplug */
    lb_sdd1_detach(&br);
    CHECK(ssd.syncs == 2U &&
          lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_SECTOR_COUNT, &det, 4) == 0 && det == 0U &&
          lb_sdd1_handle_ioctl(&br, LB_SDD_MINOR_SLOT2, LB_SDD_IOC_WRITE_SECTORS, &wreq, sizeof(wreq)) == -19,
          "Clean detach syncs drive, reports card absent, and rejects further writes (-ENODEV)");

    /* Use the partition offset and length relationship from a GPT SSD.
     * Its virtual tail and prefix must never reach backing storage. */
    uint64_t start = 2048, length = kSectors - 31;
    memcpy(disk+64, &start, 8);
    memcpy(disk+72, &length, 8);
    disk[108] = 9;
    disk[110] = 1;
    disk[106] = 2;
    be.copy_sector = copy_sector;
    CHECK(lb_sdd1_partition(&br, &be, disk) == -22, "Reject dirty exFAT");
    disk[106] = 0;
    be.read_only = true;
    CHECK(!lb_sdd1_partition(&br, &be, disk) &&
          !lb_sdd1_handle_ioctl(&br, 1, LB_SDD_IOC_CARD_INFO, &info, 32) &&
          (info.csd[14]&16) && info.csd[9]==9 &&
          lb_sdd1_handle_ioctl(&br, 1, LB_SDD_IOC_WRITE_SECTORS, &wreq, 16)==-30,
          "Default read-only volume, correct SDHC capacity and write protection");
    uint8_t regs[128];
    memset(regs, 0xab, sizeof(regs));
    CHECK(!lb_sdd1_handle_ioctl(&br, 1, LB_SDD_IOC_CARD_INFO, regs, sizeof(regs)) &&
          regs[32] == 0xab && !memcmp(regs, &info, 32) &&
          !lb_sdd1_handle_ioctl(&br, 1, LB_SDD_IOC_SD_STATUS, regs, sizeof(regs)) &&
          regs[63] == 0 && regs[64] == 0xab, "Respect actual register and status copy lengths");
    CHECK(!lb_sdd1_handle_ioctl(&br, 1, LB_SDD_IOC_READ_SECTORS, &rreq, 16) &&
          sec0[450]==7 && sec0[455]==8 && sec0[510]==0x55 && sec0[511]==0xaa,
          "Virtual MBR presents exFAT at its original partition offset");
    rreq.buf_ptr=(uintptr_t)rbuf; rreq.lba=2047; rreq.sector_count=2;
    CHECK(!lb_sdd1_handle_ioctl(&br, 1, LB_SDD_IOC_READ_SECTORS, &rreq, 16) &&
          !rbuf[510] && !memcmp(rbuf+512, disk, 512), "Read across virtual prefix into volume");
    lb_sdd1_detach(&br);
    be.read_only=false;
    CHECK(!lb_sdd1_partition(&br,&be,disk), "Attach clean recording partition");
    wreq.lba=2047;
    CHECK(lb_sdd1_handle_ioctl(&br,1,LB_SDD_IOC_WRITE_SECTORS,&wreq,16)==-22,
          "Reject writes across virtual MBR gap");
    wreq.lba=(uint32_t)(start+length-127);
    CHECK(lb_sdd1_handle_ioctl(&br,1,LB_SDD_IOC_WRITE_SECTORS,&wreq,16)==-22,
          "Reject requests crossing end of exFAT into padding");
    wreq.lba = 2048+512;
    CHECK(!lb_sdd1_handle_ioctl(&br,1,LB_SDD_IOC_WRITE_SECTORS,&wreq,16) &&
          !memcmp(disk+512U*512U, wbuf, sizeof(wbuf)), "Translate full 64 KiB movie write");
    ssd.sectors = 0;
    CHECK(lb_sdd1_handle_ioctl(&br,1,LB_SDD_IOC_WRITE_SECTORS,&wreq,16)==-5 &&
          br.last_err == LB_SDD_ERR_IO, "Propagate failed device write");
    lb_sdd1_detach(&br);
    /* Optional supplied MOV/MP4 fixture. Replay sequential 64 KiB writes
     * and random access backfills to a disposable RAM partition. */
    if (argc == 2) {
        FILE *input = fopen(argv[1], "rb");
        bool valid = input && !fseek(input, 0, SEEK_END);
        long bytes = valid ? ftell(input) : -1;
        valid = valid && bytes > 32 && bytes < 512L*1024*1024 && !fseek(input,0,SEEK_SET);
        uint64_t sectors = valid ? ((uint64_t)bytes+511)/512+4096 : 0;
        uint8_t *image = valid ? calloc(sectors,512) : NULL;
        valid = valid && image;
        if (valid) {
            memcpy(image, disk, 512);
            memcpy(image+72, &sectors, 8);
            ssd.disk=image; ssd.sectors=sectors;
            be.total_sectors=sectors;
            valid = !lb_sdd1_partition(&br,&be,image);
            uint8_t head[512] = {0};
            uint64_t remaining = bytes;
            uint32_t first = 2048+512, blocks=0;
            while (valid && remaining) {
                size_t n = remaining>sizeof(wbuf) ? sizeof(wbuf) : (size_t)remaining;
                memset(wbuf, 0, sizeof(wbuf));
                valid = fread(wbuf,1,n,input)==n;
                if (!blocks) {
                    memcpy(head, wbuf, 512);
                    memset(wbuf, 0, 512);
                }
                wreq.lba=first+blocks;
                wreq.sector_count=(n+511)/512;
                valid = valid && !lb_sdd1_handle_ioctl(&br,1,LB_SDD_IOC_WRITE_SECTORS,&wreq,16);
                remaining -= n;
                blocks += wreq.sector_count;
            }
            wreq.lba=first; wreq.sector_count=1; memcpy(wbuf,head,512);
            valid = valid && !lb_sdd1_handle_ioctl(&br,1,LB_SDD_IOC_WRITE_SECTORS,&wreq,16) &&
                    !lb_sdd1_handle_ioctl(&br,1,LB_SDD_IOC_SYNC_11,NULL,0) && !fseek(input,0,SEEK_SET);
            remaining=bytes; blocks=0;
            while (valid && remaining) {
                size_t n = remaining>sizeof(wbuf) ? sizeof(wbuf) : (size_t)remaining;
                vreq.lba=first+blocks;
                vreq.sector_count=(n+511)/512;
                valid = fread(wbuf,1,n,input)==n &&
                    !lb_sdd1_handle_ioctl(&br,1,LB_SDD_IOC_READ_SECTORS,&vreq,16) && !memcmp(wbuf,rbuf,n);
                remaining -= n;
                blocks += vreq.sector_count;
            }
            lb_sdd1_detach(&br);
        }
        if (input) fclose(input);
        free(image);
        CHECK(valid, "Movie bytes match after partition translation, header backfill, sync and readback");
    }
    free(disk);
    printf("=== Path 2 /dev/sdd1 Tests: %s (failures=%d) ===\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : 0;
}
