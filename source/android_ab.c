// Android A/B boot: raw disk access on PS5 OS. See android_ab.h.

#include "android_ab.h"
#include "utils.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/disk.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <unistd.h>

#define AB_BLK 4096u
#define AB_MAP_ALIGN 0x4000u

struct gpt_header {
  char signature[8];
  uint32_t revision, header_size, header_crc, reserved;
  uint64_t current_lba, backup_lba, first_lba, last_lba;
  uint8_t disk_guid[16];
  uint64_t entries_lba;
  uint32_t num_entries, entry_size, entries_crc;
} __attribute__((packed));

struct gpt_entry {
  uint8_t type_guid[16], part_guid[16];
  uint64_t first_lba, last_lba, attrs;
  uint16_t name[36];
} __attribute__((packed));

struct ab_part {
  int index; /* GPT entry number, the N in daXpN */
  uint64_t offset, size;
};

static size_t align_blk(size_t v) { return (v + AB_BLK - 1) / AB_BLK * AB_BLK; }

static int read_exact(int fd, void *buf, size_t len, uint64_t off) {
  return pread(fd, buf, len, (off_t)off) == (ssize_t)len ? 0 : -1;
}

/* The disk behind the FAT mount that holds cfg_path, e.g. /dev/da1. */
static int find_disk(const char *cfg_path, char *disk, size_t len) {
  struct statfs fs;
  if (statfs(cfg_path, &fs) || strncmp(fs.f_mntfromname, "/dev/", 5))
    return -1;
  snprintf(disk, len, "%s", fs.f_mntfromname);
  char *p = strrchr(disk, 'p');
  if (!p || p == disk + 5 || p[1] < '1' || p[1] > '9')
    return -1;
  *p = 0;
  return 0;
}

static bool name_is(const uint16_t name[36], const char *want) {
  for (int i = 0; i < 36; i++) {
    if (name[i] != (uint8_t)want[i])
      return false;
    if (!want[i])
      return true;
  }
  return false;
}

static int read_gpt(int fd, uint32_t secsz, struct ab_part *misc,
                    struct ab_part boot[AB_NUM_SLOTS]) {
  static const char *const boot_names[AB_NUM_SLOTS] = {"boot_a", "boot_b"};
  uint8_t *blk = aligned_alloc(AB_BLK, AB_BLK);
  uint8_t *ents = NULL;
  int ret = -1;
  if (!blk || read_exact(fd, blk, AB_BLK, secsz))
    goto out;

  struct gpt_header h;
  memcpy(&h, blk, sizeof(h));
  if (memcmp(h.signature, "EFI PART", 8) || h.header_size < sizeof(h) ||
      h.header_size > secsz || h.entry_size < sizeof(struct gpt_entry) ||
      h.num_entries > 1024) {
    notify("[A/B] No valid GPT on the boot disk\n");
    goto out;
  }
  uint32_t crc = h.header_crc;
  memset(blk + offsetof(struct gpt_header, header_crc), 0, 4);
  if (ab_crc32(blk, h.header_size) != crc) {
    notify("[A/B] GPT header CRC mismatch\n");
    goto out;
  }

  size_t esz = (size_t)h.num_entries * h.entry_size;
  ents = aligned_alloc(AB_BLK, align_blk(esz));
  if (!ents || read_exact(fd, ents, align_blk(esz), h.entries_lba * secsz) ||
      ab_crc32(ents, esz) != h.entries_crc) {
    notify("[A/B] GPT partition entries are unreadable or corrupt\n");
    goto out;
  }

  misc->index = 0;
  for (int s = 0; s < AB_NUM_SLOTS; s++)
    boot[s].index = 0;
  for (uint32_t i = 0; i < h.num_entries; i++) {
    struct gpt_entry *e = (struct gpt_entry *)(ents + (size_t)i * h.entry_size);
    if (!e->first_lba || e->last_lba < e->first_lba)
      continue;
    struct ab_part p = {(int)i + 1, e->first_lba * secsz,
                        (e->last_lba - e->first_lba + 1) * secsz};
    if (name_is(e->name, "misc"))
      *misc = p;
    for (int s = 0; s < AB_NUM_SLOTS; s++)
      if (name_is(e->name, boot_names[s]))
        boot[s] = p;
  }
  if (!misc->index || misc->size < AB_VAB_OFFSET + AB_BLK || !boot[0].index ||
      !boot[1].index) {
    notify("[A/B] misc, boot_a or boot_b partition missing\n");
    goto out;
  }
  ret = 0;
out:
  free(ents);
  free(blk);
  return ret;
}

/* Writes block 0 of misc through its partition node, flushes and verifies. */
static int write_control(int misc_fd, uint8_t *blk0) {
  uint8_t *chk = aligned_alloc(AB_BLK, AB_BLK);
  int ret = -1;
  if (chk && pwrite(misc_fd, blk0, AB_BLK, 0) == AB_BLK && !fsync(misc_fd) &&
      !ioctl(misc_fd, DIOCGFLUSH) && !read_exact(misc_fd, chk, AB_BLK, 0) &&
      !memcmp(chk, blk0, AB_BLK))
    ret = 0;
  free(chk);
  return ret;
}

static void *map_read(int fd, uint64_t off, size_t len, size_t reserve,
                      size_t *map_len) {
  /* Raw reads need block-aligned offsets and lengths. */
  uint64_t start = off / AB_BLK * AB_BLK;
  size_t skip = (size_t)(off - start);
  size_t rd = align_blk(skip + len);
  size_t map = ALIGN_UP(rd + reserve, AB_MAP_ALIGN);
  uint8_t *p = mmap(NULL, map, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS,
                    -1, 0);
  if (p == MAP_FAILED)
    return NULL;
  if (read_exact(fd, p, rd, start)) {
    munmap(p, map);
    return NULL;
  }
  if (skip)
    memmove(p, p + skip, len);
  memset(p + len, 0, map - len);
  *map_len = map;
  return p;
}

/* Loads the kernel and ramdisk of a slot; -1 if its boot image is invalid. */
static int load_slot(int disk_fd, const struct ab_part *part, size_t reserve,
                     struct ab_boot *out) {
  struct ab_boot_img_hdr *hdr = aligned_alloc(AB_BLK, align_blk(sizeof(*hdr)));
  uint64_t koff, roff;
  int ret = -1;
  if (!hdr || read_exact(disk_fd, hdr, align_blk(sizeof(*hdr)), part->offset) ||
      ab_boot_layout(hdr, part->size, &koff, &roff))
    goto out;

  out->kernel_size = hdr->kernel_size;
  out->ramdisk_size = hdr->ramdisk_size;
  out->kernel = map_read(disk_fd, part->offset + koff, out->kernel_size, 0,
                         &out->kernel_map);
  out->ramdisk = map_read(disk_fd, part->offset + roff, out->ramdisk_size,
                          reserve, &out->ramdisk_map);
  if (!out->kernel || !out->ramdisk) {
    if (out->kernel)
      munmap(out->kernel, out->kernel_map);
    if (out->ramdisk)
      munmap(out->ramdisk, out->ramdisk_map);
    goto out;
  }

  /* mkbootimg splits long command lines across cmdline and extra_cmdline. */
  char img_cmdline[sizeof(hdr->cmdline) + sizeof(hdr->extra_cmdline) + 1] = {};
  memcpy(img_cmdline, hdr->cmdline, sizeof(hdr->cmdline));
  img_cmdline[sizeof(hdr->cmdline)] = 0;
  size_t n = strlen(img_cmdline);
  memcpy(img_cmdline + n, hdr->extra_cmdline, sizeof(hdr->extra_cmdline));
  img_cmdline[n + sizeof(hdr->extra_cmdline)] = 0;
  snprintf(out->cmdline, sizeof(out->cmdline), "%s%s", img_cmdline[0] ? " " : "",
           img_cmdline);
  ret = 0;
out:
  free(hdr);
  return ret;
}

int android_ab_fetch(const char *cfg_path, size_t ramdisk_reserve,
                     struct ab_boot *out) {
  char disk[64], misc_node[80];
  struct ab_part misc, boot[AB_NUM_SLOTS];
  uint8_t *blk0 = aligned_alloc(AB_BLK, AB_BLK);
  uint8_t *vab_blk = aligned_alloc(AB_BLK, AB_BLK);
  int disk_fd = -1, misc_fd = -1, ret = -1;
  u_int secsz = 0;

  memset(out, 0, sizeof(*out));
  if (!blk0 || !vab_blk || find_disk(cfg_path, disk, sizeof(disk))) {
    notify("[A/B] Cannot find the disk holding %s\n", cfg_path);
    goto out;
  }
  disk_fd = open(disk, O_RDONLY);
  if (disk_fd < 0 || ioctl(disk_fd, DIOCGSECTORSIZE, &secsz) ||
      (secsz != 512 && secsz != 4096)) {
    notify("[A/B] Cannot open %s: %s\n", disk, strerror(errno));
    goto out;
  }
  if (read_gpt(disk_fd, secsz, &misc, boot))
    goto out;

  /* Writes go through the unmounted misc partition node. */
  snprintf(misc_node, sizeof(misc_node), "%sp%d", disk, misc.index);
  misc_fd = open(misc_node, O_RDWR);
  if (misc_fd < 0 || read_exact(misc_fd, blk0, AB_BLK, 0) ||
      read_exact(misc_fd, vab_blk, AB_BLK, AB_VAB_OFFSET)) {
    notify("[A/B] Cannot access %s: %s\n", misc_node, strerror(errno));
    goto out;
  }

  struct ab_bootloader_control ctrl;
  memcpy(&ctrl, blk0 + AB_CONTROL_OFFSET, sizeof(ctrl));
  bool dirty = false;
  if (!ab_control_valid(&ctrl)) {
    notify("[A/B] No valid slot metadata in misc, starting from slot a\n");
    ab_control_init(&ctrl);
    dirty = true;
  }
  struct ab_vab_message vab;
  memcpy(&vab, vab_blk, sizeof(vab));
  int merging = ab_merging_slot(&vab);

  for (int attempt = 0; attempt < AB_NUM_SLOTS; attempt++) {
    int slot = ab_pick_slot(&ctrl, merging);
    if (slot < 0) {
      if (merging >= 0)
        notify("[A/B] Slot %c is merging an update but cannot boot\n",
               'a' + merging);
      else
        notify("[A/B] No bootable slot left\n");
      break;
    }
    if (load_slot(disk_fd, &boot[slot], ramdisk_reserve, out)) {
      notify("[A/B] Boot image in boot_%c is invalid, marking it unbootable\n",
             'a' + slot);
      ab_mark_unbootable(&ctrl, slot);
      dirty = true;
      continue;
    }
    /* Record the attempt before the kernel runs, so a kernel that never
     * reaches Android still uses up the slot's tries. */
    dirty |= ab_consume_try(&ctrl, slot);
    if (dirty) {
      memcpy(blk0 + AB_CONTROL_OFFSET, &ctrl, sizeof(ctrl));
      if (write_control(misc_fd, blk0)) {
        notify("[A/B] Could not save slot metadata to %s\n", misc_node);
        munmap(out->kernel, out->kernel_map);
        munmap(out->ramdisk, out->ramdisk_map);
        goto out;
      }
      dirty = false;
    }
    /* The boot image holds recovery too; normal boots must say so. */
    bool recovery = !strncmp((const char *)blk0, "boot-recovery", 13);
    size_t n = strlen(out->cmdline);
    snprintf(out->cmdline + n, sizeof(out->cmdline) - n,
             " androidboot.slot_suffix=_%c%s", 'a' + slot,
             recovery ? "" : " androidboot.force_normal_boot=1");
    notify("[A/B] Booting %s on slot %c (%s, %u tries left)\n",
           recovery ? "recovery" : "Android", 'a' + slot,
           ctrl.slot_info[slot].successful_boot ? "successful" : "unverified",
           ctrl.slot_info[slot].tries_remaining);
    ret = 0;
    break;
  }
  /* Keep an unbootable mark even when no slot is left. */
  if (ret && dirty) {
    memcpy(blk0 + AB_CONTROL_OFFSET, &ctrl, sizeof(ctrl));
    write_control(misc_fd, blk0);
  }
out:
  if (misc_fd >= 0)
    close(misc_fd);
  if (disk_fd >= 0)
    close(disk_fd);
  free(vab_blk);
  free(blk0);
  return ret;
}
