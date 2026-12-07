// Host tests for the Android A/B slot logic.
// cc -std=c2x -Wall -Iinclude tests/android_ab_test.c source/android_ab_core.c

#include "android_ab.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c)                                                               \
  do {                                                                         \
    if (!(c)) {                                                                \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                      \
      failures++;                                                              \
    }                                                                          \
  } while (0)

// Simulates loader runs: pick, consume a try; the slot "boots" if ok[slot].
static int boot_once(struct ab_bootloader_control *c, int merging) {
  int s = ab_pick_slot(c, merging);
  if (s >= 0)
    ab_consume_try(c, s);
  return s;
}

int main(void) {
  struct ab_bootloader_control c;

  // CRC matches the standard (zlib) CRC-32.
  CHECK(ab_crc32("123456789", 9) == 0xcbf43926u);

  // Layout matches AOSP: slot_info at 12, crc at 28.
  CHECK(offsetof(struct ab_bootloader_control, slot_info) == 12);
  CHECK(offsetof(struct ab_bootloader_control, crc32_le) == 28);

  // A known libboot_control encoding: suffix _a, 2 slots, a=15/7, b=14/7.
  ab_control_init(&c);
  const uint8_t *raw = (const uint8_t *)&c;
  CHECK(!memcmp(raw, "_a\0\0", 4) && raw[4] == 0x42 && raw[7] == 0x42);
  CHECK(raw[8] == 1 && (raw[9] & 7) == 2);
  CHECK(raw[12] == (15 | 7 << 4) && raw[14] == (14 | 7 << 4));
  CHECK(ab_control_valid(&c));
  c.reserved1[0] ^= 1;
  CHECK(!ab_control_valid(&c));

  // Fresh metadata boots a and spends its tries; then falls back to b.
  ab_control_init(&c);
  for (int i = 0; i < AB_DEFAULT_TRIES; i++)
    CHECK(boot_once(&c, -1) == 0);
  CHECK(c.slot_info[0].tries_remaining == 0);
  CHECK(boot_once(&c, -1) == 1);
  CHECK(ab_control_valid(&c));

  // A successful slot never spends tries.
  ab_control_init(&c);
  c.slot_info[0].successful_boot = 1;
  ab_control_update_crc(&c);
  CHECK(!ab_consume_try(&c, 0));
  CHECK(boot_once(&c, -1) == 0 && c.slot_info[0].tries_remaining == 7);

  // Update flow: HAL makes b active (priority 15, tries 7, unverified),
  // a stays successful at a lower priority. b gets 7 tries, then a again.
  ab_control_init(&c);
  c.slot_info[0] = (struct ab_slot_metadata){.priority = 14, .successful_boot = 1};
  c.slot_info[1] = (struct ab_slot_metadata){.priority = 15, .tries_remaining = 7};
  ab_control_update_crc(&c);
  for (int i = 0; i < 7; i++)
    CHECK(boot_once(&c, -1) == 1);
  CHECK(boot_once(&c, -1) == 0);
  CHECK(boot_once(&c, -1) == 0);

  // A merge in progress pins the merging slot, even when it is out of tries.
  ab_control_init(&c);
  c.slot_info[1] = (struct ab_slot_metadata){.priority = 15, .successful_boot = 1};
  c.slot_info[0] = (struct ab_slot_metadata){.priority = 15, .tries_remaining = 7};
  ab_control_update_crc(&c);
  struct ab_vab_message v = {.magic = AB_VAB_MAGIC, .merge_status = AB_MERGE_MERGING,
                             .source_slot = 1};
  CHECK(ab_merging_slot(&v) == 1);
  CHECK(ab_pick_slot(&c, 1) == 1);
  c.slot_info[1] = (struct ab_slot_metadata){.priority = 15};
  ab_control_update_crc(&c);
  CHECK(ab_pick_slot(&c, 1) == -1);
  v.merge_status = 2; // SNAPSHOTTED does not pin a slot
  CHECK(ab_merging_slot(&v) == -1);

  // An invalid boot image marks the slot unbootable.
  ab_control_init(&c);
  ab_mark_unbootable(&c, 0);
  CHECK(ab_pick_slot(&c, -1) == 1);
  ab_mark_unbootable(&c, 1);
  CHECK(ab_pick_slot(&c, -1) == -1);

  // Boot image layout checks.
  struct ab_boot_img_hdr h = {};
  memcpy(h.magic, AB_BOOT_MAGIC, 8);
  h.header_version = 1;
  h.page_size = 4096;
  h.kernel_size = 5000;
  h.ramdisk_size = 3000;
  uint64_t k, r;
  CHECK(!ab_boot_layout(&h, 64 << 20, &k, &r) && k == 4096 && r == 4096 + 8192);
  CHECK(ab_boot_layout(&h, 4096 + 8192 + 2999, &k, &r)); // ramdisk overruns
  h.header_version = 3;
  CHECK(ab_boot_layout(&h, 64 << 20, &k, &r));
  h.header_version = 1;
  h.page_size = 3000;
  CHECK(ab_boot_layout(&h, 64 << 20, &k, &r));
  h.page_size = 4096;
  h.magic[0] = 'X';
  CHECK(ab_boot_layout(&h, 64 << 20, &k, &r));

  printf("%s (%d failures)\n", failures ? "FAILED" : "all passed", failures);
  return failures != 0;
}
