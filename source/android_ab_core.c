// Android A/B slot logic, kept free of PS5 OS calls so it can be tested on a
// host. Follows the Android bootloader_control rules (as in U-Boot's
// android_ab.c): highest priority bootable slot wins, an unsuccessful slot
// spends one try per boot attempt, and a slot without tries is skipped.

#include "android_ab.h"
#include <string.h>

uint32_t ab_crc32(const void *buf, size_t len) {
  const uint8_t *p = buf;
  uint32_t c = 0xffffffffu;
  while (len--) {
    c ^= *p++;
    for (int k = 0; k < 8; k++)
      c = (c >> 1) ^ (0xedb88320u & -(c & 1));
  }
  return ~c;
}

void ab_control_update_crc(struct ab_bootloader_control *ctrl) {
  ctrl->crc32_le =
      ab_crc32(ctrl, offsetof(struct ab_bootloader_control, crc32_le));
}

bool ab_control_valid(const struct ab_bootloader_control *ctrl) {
  return ctrl->magic == AB_CONTROL_MAGIC &&
         ctrl->version == AB_CONTROL_VERSION &&
         ctrl->nb_slot >= 1 && ctrl->nb_slot <= AB_MAX_SLOTS &&
         ctrl->crc32_le ==
             ab_crc32(ctrl, offsetof(struct ab_bootloader_control, crc32_le));
}

// Same defaults as libboot_control, with slot a preferred.
void ab_control_init(struct ab_bootloader_control *ctrl) {
  memset(ctrl, 0, sizeof(*ctrl));
  memcpy(ctrl->slot_suffix, "_a", 3);
  ctrl->magic = AB_CONTROL_MAGIC;
  ctrl->version = AB_CONTROL_VERSION;
  ctrl->nb_slot = AB_NUM_SLOTS;
  for (int i = 0; i < AB_NUM_SLOTS; i++) {
    ctrl->slot_info[i].priority = i == 0 ? 15 : 14;
    ctrl->slot_info[i].tries_remaining = AB_DEFAULT_TRIES;
  }
  ab_control_update_crc(ctrl);
}

static int num_slots(const struct ab_bootloader_control *ctrl) {
  return ctrl->nb_slot < AB_NUM_SLOTS ? ctrl->nb_slot : AB_NUM_SLOTS;
}

bool ab_slot_bootable(const struct ab_bootloader_control *ctrl, int slot) {
  if (slot < 0 || slot >= num_slots(ctrl))
    return false;
  const struct ab_slot_metadata *s = &ctrl->slot_info[slot];
  return s->priority > 0 && (s->successful_boot || s->tries_remaining > 0);
}

int ab_pick_slot(const struct ab_bootloader_control *ctrl, int merging_slot) {
  if (merging_slot >= 0)
    return ab_slot_bootable(ctrl, merging_slot) ? merging_slot : -1;
  int best = -1;
  for (int i = 0; i < num_slots(ctrl); i++)
    if (ab_slot_bootable(ctrl, i) &&
        (best < 0 ||
         ctrl->slot_info[i].priority > ctrl->slot_info[best].priority))
      best = i;
  return best;
}

bool ab_consume_try(struct ab_bootloader_control *ctrl, int slot) {
  struct ab_slot_metadata *s = &ctrl->slot_info[slot];
  if (s->successful_boot || !s->tries_remaining)
    return false;
  s->tries_remaining--;
  ab_control_update_crc(ctrl);
  return true;
}

void ab_mark_unbootable(struct ab_bootloader_control *ctrl, int slot) {
  ctrl->slot_info[slot].priority = 0;
  ctrl->slot_info[slot].tries_remaining = 0;
  ctrl->slot_info[slot].successful_boot = 0;
  ab_control_update_crc(ctrl);
}

int ab_merging_slot(const struct ab_vab_message *vab) {
  if (vab->magic != AB_VAB_MAGIC || vab->merge_status != AB_MERGE_MERGING ||
      vab->source_slot >= AB_NUM_SLOTS)
    return -1;
  // MERGING is written from the updated slot, which libboot_control records
  // as source_slot; the old slot's data is gone once a merge has started.
  return vab->source_slot;
}

static uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

int ab_boot_layout(const struct ab_boot_img_hdr *hdr, uint64_t part_size,
                   uint64_t *kernel_off, uint64_t *ramdisk_off) {
  if (memcmp(hdr->magic, AB_BOOT_MAGIC, 8) || hdr->header_version > 2)
    return -1;
  uint32_t page = hdr->page_size;
  if (page < 2048 || page > 65536 || (page & (page - 1)) || !hdr->kernel_size ||
      !hdr->ramdisk_size)
    return -1;
  uint64_t k = page;
  uint64_t r = k + align_up(hdr->kernel_size, page);
  if (r + hdr->ramdisk_size > part_size)
    return -1;
  *kernel_off = k;
  *ramdisk_off = r;
  return 0;
}
