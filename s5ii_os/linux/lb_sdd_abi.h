/*
 * Lumix Lightbulb OS — Linux Slot 2 development endpoint ABI
 * (linux/lb_sdd_abi.h)
 *
 * Command layouts derived from Panasonic LUMIX DC-S5 II (MC8223-FW3.7) rootfs1
 * /lib/modules/4.19.124/extra/sdd.ko and /usr/pvc/bin/dfs, plus Linux 4.19.124
 * Image kallsyms (CONFIG_ARM64_VA_BITS=39, 4 KiB pages, non-KASLR).
 */
#ifndef LB_SDD_ABI_H
#define LB_SDD_ABI_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/ioctl.h>
#else
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#endif

/* Linux 4.19.124 (FW 3.7) verified kernel symbol offsets from Image base
 * (VA 0xffffff8008080000, PA 0x403880000, RTOS VA 0x103880000). */
#define LB_LX_VA_BASE               0xFFFFFF8008080000ULL
#define LB_LX_PA_BASE               0x0000000403880000ULL
#define LB_LX_RTOS_VA_BASE          0x0000000103880000ULL
#define LB_LX_OFF_MODULES           0x00C71E80U  /* list_head modules */
#define LB_LX_OFF_INIT_MM           0x00C85120U  /* struct mm_struct init_mm */
#define LB_LX_OFF_CDEV_MAP          0x00D6EFC0U  /* struct kobj_map *cdev_map */
#define LB_LX_OFF_SWAPPER_PG_DIR    0x00DD3000U  /* L1 page table (VA_BITS=39) */
#define LB_LX_OFF_CALL_UMH          0x00030098U  /* call_usermodehelper */
#define LB_LX_OFF_FIND_MODULE       0x0009F6ECU  /* find_module */
#define LB_LX_OFF_FILP_OPEN         0x00153C1CU  /* filp_open */
#define LB_LX_OFF_FILP_CLOSE        0x00152A28U  /* filp_close */
#define LB_LX_OFF_KERNEL_READ       0x00155F14U  /* kernel_read */
#define LB_LX_OFF_KERNEL_WRITE      0x001563A4U  /* kernel_write */
#define LB_LX_OFF_BLKDEV_GET        0x00190C3CU  /* blkdev_get_by_path */
#define LB_LX_OFF_BLKDEV_PUT        0x0018FFF4U  /* blkdev_put */

/* struct module layout verified from find_module_all (Image+0x09f654): */
#define LB_LX_MOD_OFF_STATE         0x00U        /* enum module_state */
#define LB_LX_MOD_OFF_LIST          0x08U        /* struct list_head list */
#define LB_LX_MOD_OFF_NAME          0x18U        /* char name[56] */

/* sdd.ko character device major/minors (/dev/sdd0 = Slot 1, /dev/sdd1 = Slot 2) */
#define LB_SDD_MAJOR                80U
#define LB_SDD_MINOR_SLOT1          0U
#define LB_SDD_MINOR_SLOT2          1U
#define LB_SDD_SECTOR_SIZE          512U
#define LB_SDD_MAX_SECTORS_32B      0xFFFFFFFFU  /* 2 TiB - 512 B (32-bit LBA cap) */

/* Exact ioctl command numbers decoded from sdd.ko (0x1e60..0x2670) & dfs: */
#define LB_SDD_IOC_MAGIC            0x5DU
#define LB_SDD_IOC_INIT             0x00005D01U  /* no-arg init */
#define LB_SDD_IOC_SET_MODE         0x40045D02U  /* _IOW(0x5D, 0x02, u32) */
#define LB_SDD_IOC_CMD_CFG          0x40185D03U  /* _IOW(0x5D, 0x03, u8[24]) */
#define LB_SDD_IOC_GET_REG4         0x80045D04U  /* _IOR(0x5D, 0x04, u32) */
#define LB_SDD_IOC_SECTOR_COUNT      0x80045D05U  /* _IOR(0x5D, 0x05, u32) -> sub[10] (+0x18C) */
#define LB_SDD_IOC_GET_STATUS6      0xC0085D06U  /* _IOWR(0x5D, 0x06, u8[8]) */
#define LB_SDD_IOC_CARD_INFO        0x80805D07U  /* _IOR(0x5D, 0x07, u8[32], encoded size 128) -> sub[14] (+0x120..0x13F) */
#define LB_SDD_IOC_GET_REG8         0x80045D08U
#define LB_SDD_IOC_SD_STATUS        0x81005D09U  /* actual copy length 64 */
#define LB_SDD_IOC_EXT_STATUS       0x81005D0AU  /* actual copy length 64 */
#define LB_SDD_IOC_CARD_TYPE        0x80045D0BU  /* _IOR(0x5D, 0x0B, u32) -> sub[49] (0=none, 1=SDSC, 2=SDHC/SDXC) */
#define LB_SDD_IOC_SET_CLK          0x40045D0CU  /* _IOW(0x5D, 0x0C, u32) */
#define LB_SDD_IOC_SET_PARAM12      0x400C5D0DU  /* _IOW(0x5D, 0x0D, u8[12]) */
#define LB_SDD_IOC_READ_SECTORS     0xC0105D0EU  /* _IOWR(0x5D, 0x0E, lb_sdd_rw_req_t) -> SDD_Read */
#define LB_SDD_IOC_WRITE_SECTORS    0xC0105D0FU  /* _IOWR(0x5D, 0x0F, lb_sdd_rw_req_t) -> SDD_Write */
#define LB_SDD_IOC_GET_LAST_ERR     0x80045D10U  /* _IOR(0x5D, 0x10, u32) -> [file_priv+0x08] */
#define LB_SDD_IOC_SYNC_11          0x00005D11U  /* no-arg sync/flush */
#define LB_SDD_IOC_SYNC_12          0x00005D12U  /* no-arg cache/bus reset */
#define LB_SDD_IOC_SET_PARAM52      0x40345D13U  /* _IOW(0x5D, 0x13, u8[52]) */
#define LB_SDD_IOC_GET_STAT14       0x80045D14U  /* _IOR(0x5D, 0x14, u32) */
#define LB_SDD_IOC_SET_OPT15        0x40045D15U  /* _IOW(0x5D, 0x15, u32) */

/* Exact 16-byte user payload for 0xC0105D0E (SDD_Read) and 0xC0105D0F (SDD_Write).
 * Verified at sdd.ko 0x2120..0x212c and 0x245c..0x2468:
 *   x1 = *(void **)(req + 0x00)   (buffer pointer)
 *   w2 = *(u32   *)(req + 0x08)   (starting 512-byte sector LBA)
 *   w3 = *(u32   *)(req + 0x0C)   (number of 512-byte sectors) */
typedef struct {
    uint64_t buf_ptr;
    uint32_t lba;
    uint32_t sector_count;
} lb_sdd_rw_req_t;

/* MD_SD1_Get_Card_Registers puts CID at +4 and CSD at +20.
 * Sdd copies those two registers in wire byte order to +0x120/0x130.
 * The ioctl at 0x2600 copies exactly 32 bytes despite _IOC_SIZE=128. */
typedef struct {
    uint8_t cid[16];
    uint8_t csd[16];
} lb_sdd_card_info_t;

/* SDD internal error codes observed in sdd.ko (0 = success) */
#define LB_SDD_OK                   0U
#define LB_SDD_ERR_NO_CARD          3U
#define LB_SDD_ERR_NOT_INIT         4U
#define LB_SDD_ERR_BUSY             5U
#define LB_SDD_ERR_NOT_OPEN         6U
#define LB_SDD_ERR_BAD_HANDLE       9U
#define LB_SDD_ERR_INVAL            10U
#define LB_SDD_ERR_IO               11U
#define LB_SDD_ERR_UNSUP            22U

#endif /* LB_SDD_ABI_H */
