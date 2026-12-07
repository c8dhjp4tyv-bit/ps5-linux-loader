#ifndef __ANDROID_AB_H__
#define __ANDROID_AB_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Android A/B boot support.
 *
 * Opt-in: only used when "android-ab.cfg" sits next to the boot files. The
 * kernel and ramdisk then come from the raw boot_a/boot_b partitions of the
 * same disk, selected with the standard Android bootloader_control metadata
 * in misc, so the stock BootControl HAL and update_engine drive updates and
 * a slot that never boots falls back to the other one. The boot image
 * carries recovery as well (recovery as boot): normal boots get
 * androidboot.force_normal_boot=1 unless misc asks for boot-recovery.
 */

#define AB_CFG_NAME "android-ab.cfg"
#define AB_MAX_SLOTS 4
#define AB_NUM_SLOTS 2

/* bootable/recovery/bootloader_message: bootloader_control in misc. */
#define AB_CONTROL_OFFSET 2048
#define AB_CONTROL_MAGIC 0x42414342u /* "BCAB" */
#define AB_CONTROL_VERSION 1
#define AB_DEFAULT_TRIES 7

/* misc_virtual_ab_message at the start of the misc system space. */
#define AB_VAB_OFFSET (32 * 1024)
#define AB_VAB_MAGIC 0x56740AB0u
#define AB_MERGE_MERGING 3

struct ab_slot_metadata {
  uint8_t priority : 4;
  uint8_t tries_remaining : 3;
  uint8_t successful_boot : 1;
  uint8_t verity_corrupted : 1;
  uint8_t reserved : 7;
} __attribute__((packed));

struct ab_bootloader_control {
  char slot_suffix[4];
  uint32_t magic;
  uint8_t version;
  uint8_t nb_slot : 3;
  uint8_t recovery_tries_remaining : 3;
  uint8_t merge_status : 3;
  uint8_t reserved0[1];
  struct ab_slot_metadata slot_info[AB_MAX_SLOTS];
  uint8_t reserved1[8];
  uint32_t crc32_le;
} __attribute__((packed));

_Static_assert(sizeof(struct ab_bootloader_control) == 32,
               "bootloader_control must be 32 bytes");

struct ab_vab_message {
  uint8_t version;
  uint32_t magic;
  uint8_t merge_status;
  uint8_t source_slot;
  uint8_t reserved[57];
} __attribute__((packed));

/* Android boot image header, versions 0 to 2 (kernel, ramdisk, cmdline). */
#define AB_BOOT_MAGIC "ANDROID!"
struct ab_boot_img_hdr {
  uint8_t magic[8];
  uint32_t kernel_size;
  uint32_t kernel_addr;
  uint32_t ramdisk_size;
  uint32_t ramdisk_addr;
  uint32_t second_size;
  uint32_t second_addr;
  uint32_t tags_addr;
  uint32_t page_size;
  uint32_t header_version;
  uint32_t os_version;
  uint8_t name[16];
  uint8_t cmdline[512];
  uint32_t id[8];
  uint8_t extra_cmdline[1024];
} __attribute__((packed));

/* Pure helpers, shared with the host tests. */
uint32_t ab_crc32(const void *buf, size_t len);
bool ab_control_valid(const struct ab_bootloader_control *ctrl);
void ab_control_init(struct ab_bootloader_control *ctrl);
void ab_control_update_crc(struct ab_bootloader_control *ctrl);
bool ab_slot_bootable(const struct ab_bootloader_control *ctrl, int slot);
/* Picks the slot to boot; -1 if none. merging_slot >= 0 forbids others. */
int ab_pick_slot(const struct ab_bootloader_control *ctrl, int merging_slot);
/* Uses one boot attempt of an unsuccessful slot; true if ctrl changed. */
bool ab_consume_try(struct ab_bootloader_control *ctrl, int slot);
void ab_mark_unbootable(struct ab_bootloader_control *ctrl, int slot);
/* Merging slot from the Virtual A/B message, or -1. */
int ab_merging_slot(const struct ab_vab_message *vab);
/*
 * Validates a boot image header against the partition size and returns the
 * kernel and ramdisk offsets; 0 on success.
 */
int ab_boot_layout(const struct ab_boot_img_hdr *hdr, uint64_t part_size,
                   uint64_t *kernel_off, uint64_t *ramdisk_off);

/* Loader glue. */
struct ab_boot {
  void *kernel;
  size_t kernel_size;
  size_t kernel_map;
  void *ramdisk;
  size_t ramdisk_size;
  size_t ramdisk_map;
  char cmdline[1600];
};

/*
 * Selects a slot, records the boot attempt in misc and loads its kernel and
 * ramdisk. ramdisk_reserve extra bytes are mapped after the ramdisk.
 */
int android_ab_fetch(const char *cfg_path, size_t ramdisk_reserve,
                     struct ab_boot *out);

#endif
