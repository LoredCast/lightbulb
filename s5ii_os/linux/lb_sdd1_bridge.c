// SPDX-License-Identifier: GPL-2.0
/* Private Slot 2 endpoint for a camera Linux development build.
 * The stock SD driver retains ownership of both physical slots.
 * A separate character device lets a DFS instance opt into the USB
 * volume for its second slot. No kernel text or file tables are altered. */
#include "lb_sdd_abi.h"

#ifdef __KERNEL__
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/blkdev.h>
#include <linux/miscdevice.h>
#include <linux/vmalloc.h>
#include <linux/version.h>
#else
#include <errno.h>
#include <string.h>
#endif

typedef struct {
    int  (*read_sectors)(void *ctx, uint64_t lba, uint32_t count, void *dst);
    int  (*write_sectors)(void *ctx, uint64_t lba, uint32_t count, const void *src);
    int  (*copy_sector)(void *dst, const void *src, size_t count);
    int  (*sync)(void *ctx);
    void  *ctx;
    uint64_t total_sectors;
    bool     attached;
    bool     read_only;
} lb_sdd1_backend_t;

typedef struct {
    lb_sdd1_backend_t backend;
    uint32_t          last_err;
    uint64_t          reads_ok;
    uint64_t          writes_ok;
    uint64_t          sectors_read;
    uint64_t          sectors_written;
    uint64_t          slot1_passthroughs;
    uint32_t          partition_start;
    uint32_t          partition_length;
} lb_sdd1_bridge_t;

static void lb_sdd1_init(lb_sdd1_bridge_t *br)
{
    if (!br) return;
    memset(br, 0, sizeof(*br));
}

static int lb_sdd1_attach(lb_sdd1_bridge_t *br, const lb_sdd1_backend_t *be)
{
    if (!br || !be || !be->read_sectors || (!be->read_only && !be->write_sectors) ||
        be->total_sectors < 2048ULL || be->total_sectors > LB_SDD_MAX_SECTORS_32B)
        return -22; /* -EINVAL */
    if (br->backend.attached) return -16;
    br->partition_start = 0;
    br->partition_length = (uint32_t)be->total_sectors;
    br->backend = *be;
    br->backend.attached = true;
    br->last_err = LB_SDD_OK;
    return 0;
}

static void lb_sdd1_detach(lb_sdd1_bridge_t *br)
{
    if (!br) return;
    if (br->backend.attached && br->backend.sync)
        (void)br->backend.sync(br->backend.ctx);
    br->backend.attached = false;
    br->backend.total_sectors = 0ULL;
    br->last_err = LB_SDD_ERR_NO_CARD;
}

/* Expose the exFAT partition in a virtual MBR. Preserve its offset so
 * both exFAT boot regions remain valid. GPT and other partitions are
 * unreachable through the backend, even if DFS attempts a format. */
static int lb_sdd1_partition(lb_sdd1_bridge_t *br, const lb_sdd1_backend_t *part,
                             const uint8_t boot[512])
{
    uint64_t start, sectors;
    lb_sdd1_backend_t device = *part;
    int rc;
    if (memcmp(boot+3, "EXFAT   ", 8) || boot[510]!=0x55 || boot[511]!=0xaa ||
        boot[108]!=9 || boot[110]!=1 || (boot[106] & 0x0e)) return -22;
    memcpy(&start, boot+64, 8);
    memcpy(&sectors, boot+72, 8);
    if (!start || start>1048576 || sectors<2048 || sectors>part->total_sectors ||
        sectors>LB_SDD_MAX_SECTORS_32B-start) return -22;
    device.total_sectors = (start + sectors + 1023) & ~1023ULL;
    rc = lb_sdd1_attach(br, &device);
    if (!rc) {
        br->partition_start = (uint32_t)start;
        br->partition_length = (uint32_t)sectors;
    }
    return rc;
}

static void virtual_mbr(const lb_sdd1_bridge_t *br, uint8_t sector[512])
{
    memset(sector, 0, 512);
    sector[450] = 7;
    memcpy(sector+454, &br->partition_start, 4);
    memcpy(sector+458, &br->partition_length, 4);
    sector[510] = 0x55;
    sector[511] = 0xaa;
}

static uint8_t register_crc(const uint8_t *reg)
{
    unsigned crc=0, i, bit;
    for (i=0; i<15; ++i) {
        crc ^= reg[i];
        for (bit=0; bit<8; ++bit)
            crc = ((crc<<1) ^ ((crc & 128) ? 0x12 : 0)) & 255;
    }
    return (uint8_t)(crc|1);
}

static void card_registers(const lb_sdd1_backend_t *be, lb_sdd_card_info_t *info)
{
    uint32_t size = (uint32_t)(be->total_sectors / 1024 - 1);
    lb_sdd_card_info_t reg = {
        {0xff,'L','B','U','S','B','S','D',0x10,0,0,0,1,1,0xa1,0},
        {0x40,0x0e,0,0x32,0x5b,0x59,0,0,0,0,0x7f,0x80,0x0a,0x40,0,0}
    };
    reg.csd[7]=(uint8_t)(size>>16);
    reg.csd[8]=(uint8_t)(size>>8);
    reg.csd[9]=(uint8_t)size;
    if (be->read_only) reg.csd[14] |= 0x10;
    reg.cid[15]=register_crc(reg.cid);
    reg.csd[15]=register_crc(reg.csd);
    *info=reg;
}

static bool range_ok(const lb_sdd1_backend_t *be, uint32_t lba, uint32_t count)
{
    if (!be->attached || count == 0U) return false;
    uint64_t end = (uint64_t)lba + (uint64_t)count;
    if (end < (uint64_t)lba) return false; /* overflow */
    return end <= be->total_sectors;
}

/* Core Slot 2 ioctl dispatcher.
 * Returns:
 *   1  -> minor != 1 (Slot 1 /dev/sdd0): caller MUST forward untouched to stock sdd.ko!
 *   0  -> handled cleanly for Slot 2 (/dev/sdd1)
 *  <0  -> POSIX negative errno (-EINVAL, -ENODEV, -EIO, -EROFS, -EFAULT)
 */
static int lb_sdd1_handle_ioctl(lb_sdd1_bridge_t *br, unsigned minor, uint32_t cmd,
                         void *arg_ptr, size_t arg_cap)
{
    if (!br) return -22;
    if (minor != LB_SDD_MINOR_SLOT2) {
        br->slot1_passthroughs++;
        return 1; /* NEVER intercept Slot 1 (/dev/sdd0)! */
    }

    switch (cmd) {
    case LB_SDD_IOC_GET_LAST_ERR: {
        if (!arg_ptr || arg_cap < 4U) return -14;
        uint32_t v = br->last_err;
        memcpy(arg_ptr, &v, 4U);
        return 0;
    }

    case LB_SDD_IOC_SECTOR_COUNT: {
        if (!arg_ptr || arg_cap < 4U) return -14;
        /* The v2 probe returned 249999360 for the 249999360-sector
         * card. This is the sector count at +0x18c, zero when absent. */
        uint32_t sectors = br->backend.attached ? (uint32_t)br->backend.total_sectors : 0U;
        memcpy(arg_ptr, &sectors, 4U);
        br->last_err = LB_SDD_OK;
        return 0;
    }

    case LB_SDD_IOC_CARD_TYPE: {
        if (!arg_ptr || arg_cap < 4U) return -14;
        if (!br->backend.attached) {
            br->last_err = LB_SDD_ERR_NO_CARD;
            return -19; /* -ENODEV */
        }
        /* Stock sdd.ko sub[49] returns 2 for SDHC/SDXC high-capacity cards */
        uint32_t ctype = 2U;
        memcpy(arg_ptr, &ctype, 4U);
        br->last_err = LB_SDD_OK;
        return 0;
    }

    case LB_SDD_IOC_CARD_INFO: {
        if (!arg_ptr || arg_cap < 32U) return -14;
        if (!br->backend.attached) {
            br->last_err = LB_SDD_ERR_NO_CARD;
            return -19;
        }
        lb_sdd_card_info_t info;
        card_registers(&br->backend, &info);
        memcpy(arg_ptr, &info, sizeof(info));
        br->last_err = LB_SDD_OK;
        return 0;
    }

    case LB_SDD_IOC_READ_SECTORS: {
        if (!arg_ptr || arg_cap < sizeof(lb_sdd_rw_req_t)) return -14;
        if (!br->backend.attached) {
            br->last_err = LB_SDD_ERR_NO_CARD;
            return -19;
        }
        lb_sdd_rw_req_t req;
        memcpy(&req, arg_ptr, sizeof(req));
        if (!req.buf_ptr || !range_ok(&br->backend, req.lba, req.sector_count)) {
            br->last_err = LB_SDD_ERR_INVAL;
            return -22;
        }
        uint64_t lba = req.lba;
        uint64_t end = lba + req.sector_count;
        uint64_t limit = (uint64_t)br->partition_start + br->partition_length;
        uint8_t *dst = (void *)(uintptr_t)req.buf_ptr;
        int rc = 0;
        if (req.buf_ptr > ~0ULL - (uint64_t)req.sector_count*512) return -14;
        while (lba < end) {
            uint32_t count = 1;
            if (lba < br->partition_start || lba >= limit) {
                uint8_t sector[512] = {0};
                if (lba == 0) virtual_mbr(br, sector);
                if (!br->backend.copy_sector) return -14;
                rc = br->backend.copy_sector(dst, sector, 512);
            } else {
                count = (uint32_t)((limit < end ? limit : end) - lba);
                rc = br->backend.read_sectors(br->backend.ctx, lba-br->partition_start, count, dst);
            }
            if (rc) break;
            lba += count;
            dst += (size_t)count*512;
        }
        if (rc != 0) {
            br->last_err = LB_SDD_ERR_IO;
            return -5;
        }
        br->reads_ok++;
        br->sectors_read += req.sector_count;
        br->last_err = LB_SDD_OK;
        return 0;
    }

    case LB_SDD_IOC_WRITE_SECTORS: {
        if (!arg_ptr || arg_cap < sizeof(lb_sdd_rw_req_t)) return -14;
        if (!br->backend.attached) {
            br->last_err = LB_SDD_ERR_NO_CARD;
            return -19;
        }
        if (br->backend.read_only) {
            br->last_err = LB_SDD_ERR_IO;
            return -30; /* -EROFS */
        }
        lb_sdd_rw_req_t req;
        memcpy(&req, arg_ptr, sizeof(req));
        if (!req.buf_ptr || !range_ok(&br->backend, req.lba, req.sector_count)) {
            br->last_err = LB_SDD_ERR_INVAL;
            return -22;
        }
        if (req.buf_ptr > ~0ULL - (uint64_t)req.sector_count*512) return -14;
        if (req.lba < br->partition_start ||
            (uint64_t)req.lba+req.sector_count > (uint64_t)br->partition_start+br->partition_length) {
            br->last_err = LB_SDD_ERR_INVAL;
            return -22;
        }
        int rc = br->backend.write_sectors(br->backend.ctx, req.lba-br->partition_start, req.sector_count,
                                           (const void *)(uintptr_t)req.buf_ptr);
        if (rc != 0) {
            br->last_err = LB_SDD_ERR_IO;
            return -5;
        }
        br->writes_ok++;
        br->sectors_written += req.sector_count;
        br->last_err = LB_SDD_OK;
        return 0;
    }

    case LB_SDD_IOC_SYNC_11:
    case LB_SDD_IOC_SYNC_12: {
        if (!br->backend.attached) {
            br->last_err = LB_SDD_ERR_NO_CARD;
            return -19;
        }
        if (br->backend.sync && br->backend.sync(br->backend.ctx) != 0) {
            br->last_err = LB_SDD_ERR_IO;
            return -5;
        }
        br->last_err = LB_SDD_OK;
        return 0;
    }

    case LB_SDD_IOC_INIT:
    case LB_SDD_IOC_SET_MODE:
    case LB_SDD_IOC_CMD_CFG:
    case LB_SDD_IOC_SET_CLK:
    case LB_SDD_IOC_SET_PARAM12:
    case LB_SDD_IOC_SET_PARAM52:
    case LB_SDD_IOC_SET_OPT15:
        br->last_err = br->backend.attached ? LB_SDD_OK : LB_SDD_ERR_NO_CARD;
        return br->backend.attached ? 0 : -19;

    case LB_SDD_IOC_GET_STATUS6: {
        if (!arg_ptr || arg_cap < 8U) return -14;
        uint32_t requested, status;
        memcpy(&requested, arg_ptr, 4);
        status = br->backend.read_only ? requested & 5U : 0;
        memcpy((uint8_t *)arg_ptr+4, &status, 4);
        br->last_err = br->backend.attached ? LB_SDD_OK : LB_SDD_ERR_NO_CARD;
        return br->backend.attached ? 0 : -19;
    }

    case LB_SDD_IOC_SD_STATUS:
    case LB_SDD_IOC_EXT_STATUS: {
        if (!arg_ptr || arg_cap < 64U) return -14;
        memset(arg_ptr, 0, 64U);
        br->last_err = br->backend.attached ? LB_SDD_OK : LB_SDD_ERR_NO_CARD;
        return br->backend.attached ? 0 : -19;
    }

    case LB_SDD_IOC_GET_REG4:
    case LB_SDD_IOC_GET_REG8:
    case LB_SDD_IOC_GET_STAT14: {
        if (!arg_ptr || arg_cap < 4U) return -14;
        uint32_t ok = br->backend.attached ? 0U : LB_SDD_ERR_NO_CARD;
        memcpy(arg_ptr, &ok, 4U);
        br->last_err = LB_SDD_OK;
        return 0;
    }

    default:
        br->last_err = LB_SDD_ERR_UNSUP;
        return -25; /* -ENOTTY */
    }
}

#ifdef __KERNEL__
/* The endpoint is separate so it can be removed with normal module
 * lifetime rules. Never change sdd.ko or the live DFS process. */
static lb_sdd1_bridge_t slot;
static struct file *volume;
static uint8_t *bounce;
static DEFINE_MUTEX(slot_lock);
static bool writable;
module_param(writable, bool, 0400);
MODULE_PARM_DESC(writable, "Allow writes to an exclusively opened USB exFAT partition");
#define BOUNCE_BYTES (256U * 1024U)

static int copy_prefix(void *dst, const void *buf, size_t bytes)
{
    return copy_to_user((void __user *)dst, buf, bytes) ? -EFAULT : 0;
}

static int read_part(void *ctx, uint64_t lba, uint32_t count, void *dst)
{
    loff_t pos = (loff_t)lba * 512;
    uint8_t __user *p = dst;
    while (count) {
        size_t bytes = min_t(uint32_t, count, BOUNCE_BYTES/512)*512;
        if (kernel_read(ctx, bounce, bytes, &pos) != bytes) return -EIO;
        if (copy_to_user(p, bounce, bytes)) return -EFAULT;
        p += bytes;
        count -= bytes / 512;
    }
    return 0;
}

static int write_part(void *ctx, uint64_t lba, uint32_t count, const void *src)
{
    loff_t pos = (loff_t)lba * 512;
    const uint8_t __user *p = src;
    while (count) {
        size_t bytes = min_t(uint32_t, count, BOUNCE_BYTES/512)*512;
        if (copy_from_user(bounce, p, bytes)) return -EFAULT;
        if (kernel_write(ctx, bounce, bytes, &pos) != bytes) return -EIO;
        p += bytes;
        count -= bytes / 512;
    }
    return 0;
}

static int sync_part(void *ctx)
{
    return writable ? vfs_fsync(ctx, 0) : 0;
}

static long slot_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    uint8_t buf[64] = {0};
    size_t input = 0, output = 0;
    int rc;
    /* Several stock commands encode a larger buffer than they actually
     * transfer. Sector I/O copies the request in only. */
    switch (cmd) {
    case LB_SDD_IOC_READ_SECTORS:
    case LB_SDD_IOC_WRITE_SECTORS: input = sizeof(lb_sdd_rw_req_t); break;
    case LB_SDD_IOC_CARD_INFO: output = 32; break;
    case LB_SDD_IOC_SD_STATUS:
    case LB_SDD_IOC_EXT_STATUS: output = 64; break;
    case LB_SDD_IOC_GET_STATUS6: input = output = 8; break;
    default:
        if (_IOC_SIZE(cmd) > sizeof(buf)) return -ENOTTY;
        if (_IOC_DIR(cmd) & _IOC_READ) output = _IOC_SIZE(cmd);
        break;
    }
    if (input && copy_from_user(buf, (void __user *)arg, input)) return -EFAULT;
    mutex_lock(&slot_lock);
    rc = lb_sdd1_handle_ioctl(&slot, LB_SDD_MINOR_SLOT2, cmd, buf, sizeof(buf));
    if (rc == -EIO) lb_sdd1_detach(&slot);
    mutex_unlock(&slot_lock);
    if (!rc && output && copy_to_user((void __user *)arg, buf, output)) return -EFAULT;
    return rc;
}

static const struct file_operations ops = {
    .owner = THIS_MODULE, .unlocked_ioctl = slot_ioctl,
};
static struct miscdevice endpoint = {
    .minor = MISC_DYNAMIC_MINOR, .name = "lb-sdd1", .fops = &ops, .mode = 0600,
};

static int __init slot_start(void)
{
    lb_sdd1_backend_t part = {
        .read_sectors = read_part, .write_sectors = write_part,
        .sync = sync_part, .copy_sector = copy_prefix, .read_only = !writable,
    };
    loff_t pos = 0;
    int rc = -EINVAL;
    struct inode *inode;
    struct block_device *bdev;
    struct device *dev;
    /* Restrict to the camera's first SCSI partition. O_EXCL rejects
     * filesystems already owned by a mount or another block driver. */
    volume = filp_open("/dev/sda1", (writable ? O_RDWR : O_RDONLY) | O_LARGEFILE | O_EXCL | O_NOFOLLOW, 0);
    if (IS_ERR(volume)) return PTR_ERR(volume);
    inode = file_inode(volume);
    if (!S_ISBLK(inode->i_mode) || inode->i_rdev != MKDEV(8,1)) goto fail;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
    bdev = file_bdev(volume);
    part.total_sectors = bdev_nr_sectors(bdev);
#else
    /* For a block file, the mapping belongs to bd_inode. The device
     * node returned by file_inode can be a different inode. */
    bdev = I_BDEV(volume->f_mapping->host);
    if (!bdev) goto fail;
    part.total_sectors = (uint64_t)i_size_read(bdev->bd_inode)/512;
#endif
    dev = disk_to_dev(bdev->bd_disk);
    while (dev && (!dev->bus || strcmp(dev->bus->name, "usb"))) dev = dev->parent;
    if (!dev || bdev_logical_block_size(bdev) != 512) goto fail;
    part.ctx = volume;
    lb_sdd1_init(&slot);
    bounce = vmalloc(BOUNCE_BYTES);
    if (!bounce) { rc = -ENOMEM; goto fail; }
    if (kernel_read(volume, bounce, 512, &pos) != 512) { rc = -EIO; goto fail; }
    rc = lb_sdd1_partition(&slot, &part, bounce);
    if (rc) goto fail;
    rc = slot.partition_start == get_start_sect(bdev) ? misc_register(&endpoint) : -EINVAL;
    if (!rc) return 0;
    lb_sdd1_detach(&slot);
fail:
    vfree(bounce);
    filp_close(volume, NULL);
    return rc;
}

static void __exit slot_stop(void)
{
    misc_deregister(&endpoint);
    lb_sdd1_detach(&slot);
    filp_close(volume, NULL);
    vfree(bounce);
}
module_init(slot_start);
module_exit(slot_stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lightbulb USB partition endpoint for DFS Slot 2");
#endif
