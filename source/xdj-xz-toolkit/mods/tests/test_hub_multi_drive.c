/* SPDX-License-Identifier: MIT */
/* Host unit tests for multi-drive USB hub browsing (music_hubs=1):
 *   1. Hub parameter gating (xz_hub_depth sysfs params)
 *   2. Single-drive compatibility (with and without music_hubs=1)
 *   3. Dual hubbed drives (2x Samsung T5s removable=0, multi-partition dedup, .PIONEER + Device Library Plus)
 *   4. 3-5 hubbed drives, hot-plug/unplug pinned slot stability, stale-mount quarantine & unreadable mount table
 *   5. Path normalization, synthetic hub track/name IDs (disjoint bands), and per-slot command queue drop
 *   6. B2B browsing in MODERN shell (SOURCE hub picker via USB key / encoder / touch / BACK) + Decks 3/4 load action
 *   7. Decks 1/2 plus_rows seam & per-drive range clear, CDJMODS stem lookup on matching drive (zero cross-drive
 *      collision), and Decks 3/4 extra_cue_store allowed removable-media root check
 *   8. Safe eject (USB STOP): usb_release.c hiding & unmounting >8 partitions across 4 hubbed drives + busy refusal
 *      + shell_media_table_refresh visibility integration. */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../shell_media.h"
#include "../shell_runtime.h"
#include "../shell_analysis.h"
#include "../plus_rows.h"
#include "../extra_decks.h"
#include "../extra_cue_store.h"
#include "../usb_release.h"
#include "../audio/overcue.h"
#include "../shell/shell.h"
#include "../shell/shell_browse.h"
#include "../shell/shell_source.h"
#include "../shell/shell_internal.h"

static char work_dir[512];

static void mkdir_p(const char *path) {
 char buf[1024];
 snprintf(buf, sizeof buf, "%s", path);
 for (char *p = buf + 1; *p; p++) {
  if (*p == '/') {
   *p = 0;
   (void)mkdir(buf, 0755);
   *p = '/';
  }
 }
 (void)mkdir(buf, 0755);
}

static void write_text(const char *path, const char *text) {
 FILE *f = fopen(path, "wb");
 assert(f);
 size_t n = strlen(text);
 if (n) assert(fwrite(text, 1, n, f) == n);
 assert(!fclose(f));
}

static void write_param(const char *dir, const char *name, const char *val) {
 char p[1024];
 snprintf(p, sizeof p, "%s/%s", dir, name);
 write_text(p, val);
}

static void make_sysblock(const char *sysblock, const char *disk, const char *part, int removable) {
 char dir[1024], rem[1024];
 snprintf(dir, sizeof dir, "%s/%s", sysblock, disk);
 mkdir_p(dir);
 snprintf(rem, sizeof rem, "%s/removable", dir);
 write_text(rem, removable ? "1\n" : "0\n");
 if (part && part[0]) {
  char pdir[1024];
  snprintf(pdir, sizeof pdir, "%s/%s", dir, part);
  mkdir_p(pdir);
 }
}

static void make_drive(const char *media, int phys, const char *name, const char *pioneer_dir,
                       int has_pdb, int has_plus, const char *extra_rel) {
 char root[1024], dbdir[1024], fpath[1024];
 snprintf(root, sizeof root, "%s/usb%d/%s", media, phys, name);
 mkdir_p(root);
 if (pioneer_dir && (has_pdb || has_plus)) {
  snprintf(dbdir, sizeof dbdir, "%s/%s/rekordbox", root, pioneer_dir);
  mkdir_p(dbdir);
  if (has_pdb) {
   snprintf(fpath, sizeof fpath, "%s/export.pdb", dbdir);
   write_text(fpath, "PDB1");
  }
  if (has_plus) {
   snprintf(fpath, sizeof fpath, "%s/exportLibrary.db", dbdir);
   write_text(fpath, "PLUS");
  }
 }
 if (extra_rel && extra_rel[0]) {
  snprintf(fpath, sizeof fpath, "%s/%s", root, extra_rel);
  char parent[1024];
  snprintf(parent, sizeof parent, "%s", fpath);
  char *slash = strrchr(parent, '/');
  if (slash) { *slash = 0; mkdir_p(parent); }
  write_text(fpath, "AUDIO");
 }
}

struct mspec { unsigned long id; const char *dev; int phys; const char *name; };

static void write_mountinfo(const char *path, const char *media, const struct mspec *specs, int count) {
 FILE *f = fopen(path, "wb");
 assert(f);
 fprintf(f, "15 1 0:13 / / rw,relatime - ubifs ubi0:rootfs rw\n");
 for (int i = 0; i < count; i++) {
  fprintf(f, "%lu 15 8:%d / %s/usb%d/%s rw,relatime - vfat %s rw\n",
          specs[i].id, i + 1, media, specs[i].phys, specs[i].name, specs[i].dev);
 }
 assert(!fclose(f));
}

/* ---- 1. Hub parameter gating ---- */
static void test_hub_port_gating(void) {
 char hp[1024];
 snprintf(hp, sizeof hp, "%s/hub_params", work_dir);
 mkdir_p(hp);
 assert(xz_shmedia_hub_port(NULL) == -1);
 assert(xz_shmedia_hub_port("") == -1);
 assert(xz_shmedia_hub_port(hp) == -1);

 write_param(hp, "apply", "Y\n");
 write_param(hp, "music_hubs", "Y\n");
 write_param(hp, "loopback_port", "2\n");
 write_param(hp, "music_hub_devnum", "4\n");
 assert(xz_shmedia_hub_port(hp) == 0); /* loopback on USB2 -> music hub on USB1 */

 write_param(hp, "loopback_port", "1\n");
 assert(xz_shmedia_hub_port(hp) == 1); /* loopback on USB1 -> music hub on USB2 */

 /* Any single gate turned off disables hub expansion. */
 write_param(hp, "music_hubs", "N\n");
 assert(xz_shmedia_hub_port(hp) == -1);
 write_param(hp, "music_hubs", "Y\n");
 write_param(hp, "apply", "N\n");
 assert(xz_shmedia_hub_port(hp) == -1);
 write_param(hp, "apply", "Y\n");
 write_param(hp, "music_hub_devnum", "0\n");
 assert(xz_shmedia_hub_port(hp) == -1);
 write_param(hp, "music_hub_devnum", "4\n");
 write_param(hp, "loopback_port", "0\n");
 assert(xz_shmedia_hub_port(hp) == -1);
 puts("PASS 1 hub parameter gating (apply, music_hubs, loopback_port, music_hub_devnum)");
}

/* ---- 2 & 3. Single-drive compat + dual hubbed drives (2x Samsung T5s + multi-partition dedup) ---- */
static void test_single_and_dual_hub_drives(void) {
 char base[1024], media[1024], sysb[1024], mi[1024], mo[1024], hp[1024];
 snprintf(base, sizeof base, "%s/dual", work_dir);
 snprintf(media, sizeof media, "%s/media", base);
 snprintf(sysb, sizeof sysb, "%s/sysblock", base);
 snprintf(mi, sizeof mi, "%s/mountinfo", base);
 snprintf(mo, sizeof mo, "%s/mounts", base);
 snprintf(hp, sizeof hp, "%s/hub_params", base);
 mkdir_p(media); mkdir_p(sysb); mkdir_p(hp);
 write_text(mo, "");

 /* Two Samsung T5 portable SSDs (removable=0): sda has loader sda1 + library sda2 + extra library sda3;
  * sdb has .PIONEER export + Device Library Plus. Also a single stick sdc1 on USB 2. */
 make_sysblock(sysb, "sda", "sda1", 0);
 make_sysblock(sysb, "sda", "sda2", 0);
 make_sysblock(sysb, "sda", "sda3", 0);
 make_sysblock(sysb, "sdb", "sdb1", 0);
 make_sysblock(sysb, "sdc", "sdc1", 1);

 make_drive(media, 1, "sda1", NULL, 0, 0, "autoexec.bin");
 make_drive(media, 1, "sda2", "PIONEER", 1, 0, NULL);
 make_drive(media, 1, "sda3", "PIONEER", 1, 0, NULL);
 make_drive(media, 1, "sdb1", ".PIONEER", 1, 1, NULL);
 make_drive(media, 2, "sdc1", "PIONEER", 1, 0, NULL);

 struct xz_shmedia_paths paths = { mi, media, sysb, mo };
 struct xz_shmedia_table tbl;
 memset(&tbl, 0, sizeof tbl);

 /* 2a. Without music_hubs=1: stock USB1/USB2 only, no hub slots even with sdb1 mounted. */
 struct mspec both_ports[] = {
  { 40, "/dev/sda1", 1, "sda1" },
  { 41, "/dev/sda2", 1, "sda2" },
  { 42, "/dev/sda3", 1, "sda3" },
  { 43, "/dev/sdb1", 1, "sdb1" },
  { 44, "/dev/sdc1", 2, "sdc1" },
 };
 write_mountinfo(mi, media, both_ports, 5);
 write_param(hp, "apply", "Y\n");
 write_param(hp, "music_hubs", "N\n");
 write_param(hp, "loopback_port", "2\n");
 write_param(hp, "music_hub_devnum", "4\n");

 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.hub_port == -1);
 assert(tbl.slot[0].active && strstr(tbl.slot[0].media.root, "/usb1/sda2"));
 assert(tbl.slot[1].active && strstr(tbl.slot[1].media.root, "/usb2/sdc1"));
 for (int s = 2; s < XZ_SHMEDIA_SLOTS; s++) assert(!tbl.slot[s].active);

 /* 2b. With music_hubs=1 and only ONE drive on USB1: primary slot 0 only, hub slots stay empty. */
 write_param(hp, "music_hubs", "Y\n");
 struct mspec single_hub[] = {
  { 40, "/dev/sda1", 1, "sda1" },
  { 41, "/dev/sda2", 1, "sda2" },
 };
 write_mountinfo(mi, media, single_hub, 2);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.hub_port == 0);
 assert(tbl.slot[0].active && strstr(tbl.slot[0].media.root, "/usb1/sda2"));
 assert(!tbl.slot[1].active);
 for (int s = 2; s < XZ_SHMEDIA_SLOTS; s++) assert(!tbl.slot[s].active);

 /* 3. Dual hubbed Samsung T5s on USB1: sda1/sda2/sda3 deduplicate to sda2 in slot 0;
  * sdb1 (.PIONEER + Device Library Plus) appears in slot 2. */
 struct mspec dual_hub[] = {
  { 40, "/dev/sda1", 1, "sda1" },
  { 41, "/dev/sda2", 1, "sda2" },
  { 42, "/dev/sda3", 1, "sda3" },
  { 43, "/dev/sdb1", 1, "sdb1" },
 };
 write_mountinfo(mi, media, dual_hub, 4);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.hub_port == 0);
 assert(tbl.slot[0].active && tbl.slot[0].physical_slot == 0 && strstr(tbl.slot[0].media.root, "/usb1/sda2"));
 assert(tbl.slot[2].active && tbl.slot[2].physical_slot == 0 && strstr(tbl.slot[2].media.root, "/usb1/sdb1"));
 assert(strstr(tbl.slot[2].media.database, "/.PIONEER/rekordbox/export.pdb"));
 assert(strstr(tbl.slot[2].media.plus, "/.PIONEER/rekordbox/exportLibrary.db"));
 assert(!tbl.slot[3].active && !tbl.slot[4].active && !tbl.slot[5].active);

 /* Turning music_hubs off clears hub slots cleanly while keeping primary slot 0. */
 write_param(hp, "music_hubs", "N\n");
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.hub_port == -1);
 assert(tbl.slot[0].active && strstr(tbl.slot[0].media.root, "/usb1/sda2"));
 for (int s = 2; s < XZ_SHMEDIA_SLOTS; s++) assert(!tbl.slot[s].active);

 puts("PASS 2-3 single-drive compat, dual Samsung T5s (removable=0), multi-partition dedup, .PIONEER + Plus");
}

/* ---- 4. Hot-plug, hot-unplug, pinned slot stability, and stale-mount quarantine ---- */
static void test_hotplug_unplug_and_quarantine(void) {
 char base[1024], media[1024], sysb[1024], mi[1024], mo[1024], hp[1024];
 snprintf(base, sizeof base, "%s/hotplug", work_dir);
 snprintf(media, sizeof media, "%s/media", base);
 snprintf(sysb, sizeof sysb, "%s/sysblock", base);
 snprintf(mi, sizeof mi, "%s/mountinfo", base);
 snprintf(mo, sizeof mo, "%s/mounts", base);
 snprintf(hp, sizeof hp, "%s/hub_params", base);
 mkdir_p(media); mkdir_p(sysb); mkdir_p(hp);
 write_text(mo, "");
 write_param(hp, "apply", "Y\n");
 write_param(hp, "music_hubs", "Y\n");
 write_param(hp, "loopback_port", "2\n");
 write_param(hp, "music_hub_devnum", "5\n");

 const char *disks[] = { "sda", "sdb", "sdc", "sdd", "sde", "sdf", "sdg" };
 const char *parts[] = { "sda1", "sdb1", "sdc1", "sdd1", "sde1", "sdf1", "sdg1" };
 for (int i = 0; i < 7; i++) {
  make_sysblock(sysb, disks[i], parts[i], 0);
  make_drive(media, 1, parts[i], "PIONEER", 1, 0, NULL);
 }

 struct xz_shmedia_paths paths = { mi, media, sysb, mo };
 struct xz_shmedia_table tbl;
 memset(&tbl, 0, sizeof tbl);

 /* Plug 3 drives: sda1 -> slot 0, sdb1 -> slot 2, sdc1 -> slot 3. */
 struct mspec m3[] = {
  { 101, "/dev/sda1", 1, "sda1" },
  { 102, "/dev/sdb1", 1, "sdb1" },
  { 103, "/dev/sdc1", 1, "sdc1" },
 };
 write_mountinfo(mi, media, m3, 3);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.slot[0].active && tbl.slot[0].media.mount_id == 101);
 assert(tbl.slot[2].active && tbl.slot[2].media.mount_id == 102);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);

 /* Unplug middle drive sdb1: sdc1 stays PINNED in slot 3! */
 struct mspec m2[] = {
  { 101, "/dev/sda1", 1, "sda1" },
  { 103, "/dev/sdc1", 1, "sdc1" },
 };
 write_mountinfo(mi, media, m2, 2);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.slot[0].active && tbl.slot[0].media.mount_id == 101);
 assert(!tbl.slot[2].active);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);

 /* Plug Drive D (sdd1): fills free slot 2 while slot 0 & slot 3 stay pinned. */
 struct mspec m3b[] = {
  { 101, "/dev/sda1", 1, "sda1" },
  { 103, "/dev/sdc1", 1, "sdc1" },
  { 104, "/dev/sdd1", 1, "sdd1" },
 };
 write_mountinfo(mi, media, m3b, 3);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.slot[0].active && tbl.slot[0].media.mount_id == 101);
 assert(tbl.slot[2].active && tbl.slot[2].media.mount_id == 104);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);

 /* Unplug primary Drive A (sda1): slot 2 & slot 3 stay pinned (zero slot steal!). */
 struct mspec m2b[] = {
  { 103, "/dev/sdc1", 1, "sdc1" },
  { 104, "/dev/sdd1", 1, "sdd1" },
 };
 write_mountinfo(mi, media, m2b, 2);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(!tbl.slot[0].active);
 assert(tbl.slot[2].active && tbl.slot[2].media.mount_id == 104);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);

 /* Plug Drive E (sde1) + F (sdf1) + G (sdg1): sde1 fills free slot 0, sdf1 -> slot 4, sdg1 -> slot 5. */
 struct mspec m5[] = {
  { 103, "/dev/sdc1", 1, "sdc1" },
  { 104, "/dev/sdd1", 1, "sdd1" },
  { 105, "/dev/sde1", 1, "sde1" },
  { 106, "/dev/sdf1", 1, "sdf1" },
  { 107, "/dev/sdg1", 1, "sdg1" },
 };
 write_mountinfo(mi, media, m5, 5);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.slot[0].active && tbl.slot[0].media.mount_id == 105);
 assert(tbl.slot[2].active && tbl.slot[2].media.mount_id == 104);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);
 assert(tbl.slot[4].active && tbl.slot[4].media.mount_id == 106);
 assert(tbl.slot[5].active && tbl.slot[5].media.mount_id == 107);

 /* Stale FUSE mount quarantine on hub slot 2 (/dev/sdd1): recycle sysfs partition dir (new inode)
  * while mount_id/root stay identical -> slot 2 quarantined (probe_error=2), siblings stay active! */
 char pdir[1024], pdir_old[1024];
 snprintf(pdir, sizeof pdir, "%s/sdd/sdd1", sysb);
 snprintf(pdir_old, sizeof pdir_old, "%s/sdd/sdd1_old", sysb);
 assert(!rename(pdir, pdir_old));
 assert(!mkdir(pdir, 0755));
 struct stat st_old, st_new;
 assert(!stat(pdir_old, &st_old) && !stat(pdir, &st_new));
 assert(st_old.st_ino != st_new.st_ino);

 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(!tbl.slot[2].active && tbl.slot[2].media.probe_error == 2);
 assert(tbl.slot[0].active && tbl.slot[3].active && tbl.slot[4].active && tbl.slot[5].active);

 /* Unreadable mount table fails closed (probe_error=1) and MUST NOT clear slot 2 quarantine. */
 struct xz_shmedia_paths bad_paths = { "/nonexistent/mi", media, sysb, "/nonexistent/mo" };
 xz_shmedia_table_refresh(&bad_paths, hp, &tbl, NULL, NULL);
 assert(!tbl.slot[0].active && tbl.slot[0].media.probe_error == 1);
 assert(!tbl.slot[2].active && tbl.slot[2].media.probe_error == 1);

 /* Mount table returns with the same recycled sdd1 -> slot 2 is STILL quarantined! */
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(!tbl.slot[2].active && tbl.slot[2].media.probe_error == 2);
 assert(tbl.slot[0].active && tbl.slot[3].active);

 /* Quarantine MUST also hold across hub->non-hub transition (music_hubs=N) AND export->folders fallback
  * when only the quarantined stale mount sdd1 remains on the port! Run on a copy so tbl's pinned slots
  * 0, 3, 4, 5 remain intact for the absence-and-reinsert check below. */
 struct xz_shmedia_table qtbl = tbl;
 struct mspec only_stale_sdd[] = {
  { 104, "/dev/sdd1", 1, "sdd1" },
 };
 write_mountinfo(mi, media, only_stale_sdd, 1);
 char sdd_pdb[1024], sdd_pdb_bak[1024];
 snprintf(sdd_pdb, sizeof sdd_pdb, "%s/usb1/sdd1/PIONEER/rekordbox/export.pdb", media);
 snprintf(sdd_pdb_bak, sizeof sdd_pdb_bak, "%s/usb1/sdd1/PIONEER/rekordbox/export.pdb.bak", media);
 assert(!rename(sdd_pdb, sdd_pdb_bak)); /* make recycled sdd1 folders-only (!n fallback on hub_port) */
 xz_shmedia_table_refresh(&paths, hp, &qtbl, NULL, NULL);
 assert(!qtbl.slot[0].active && qtbl.slot[0].media.probe_error == 2);
 assert(!qtbl.slot[2].active);
 /* Turning music_hubs=N while quarantined must STILL refuse recycled sdd1 on primary slot 0! */
 write_param(hp, "music_hubs", "N\n");
 xz_shmedia_table_refresh(&paths, hp, &qtbl, NULL, NULL);
 assert(!qtbl.slot[0].active && qtbl.slot[0].media.probe_error == 2);
 write_param(hp, "music_hubs", "Y\n");
 assert(!rename(sdd_pdb_bak, sdd_pdb));

 /* Observed absence of sdd1 clears quarantine, then re-insert succeeds cleanly. */
 struct mspec m4[] = {
  { 103, "/dev/sdc1", 1, "sdc1" },
  { 105, "/dev/sde1", 1, "sde1" },
  { 106, "/dev/sdf1", 1, "sdf1" },
  { 107, "/dev/sdg1", 1, "sdg1" },
 };
 write_mountinfo(mi, media, m4, 4);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(!tbl.slot[2].active && tbl.slot[2].media.probe_error == 0);
 write_mountinfo(mi, media, m5, 5);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL);
 assert(tbl.slot[0].active && tbl.slot[2].active && tbl.slot[3].active);

 puts("PASS 4 hot-plug/unplug pinned slot stability, 5-drive capacity, stale-mount quarantine");
}

/* ---- 5. Path normalization, synthetic hub IDs, and per-slot queue drop ---- */
static void test_paths_ids_and_queue(void) {
 char out[256];
 assert(xz_shmedia_normalize_usb_path("/media/usb1/sda1/../sdb1/Contents/Bob/Track.wav", out, sizeof out) == 0);
 assert(!strcmp(out, "/media/usb1/sdb1/Contents/Bob/Track.wav"));
 assert(xz_shmedia_normalize_usb_path("/media/usb2/sdc2/../sdd1/Contents/Mix.flac", out, sizeof out) == 0);
 assert(!strcmp(out, "/media/usb2/sdd1/Contents/Mix.flac"));
 assert(xz_shmedia_normalize_usb_path("/media/usb1/sda1/Contents/Plain.mp3", out, sizeof out) == 0);
 assert(!strcmp(out, "/media/usb1/sda1/Contents/Plain.mp3"));
 /* Reject every unsafe traversal. */
 assert(xz_shmedia_normalize_usb_path("/media/usb1/sda1/../../etc/passwd", out, sizeof out) < 0);
 assert(xz_shmedia_normalize_usb_path("/media/usb1/sda1/../sdb1/../../etc/passwd", out, sizeof out) < 0);
 assert(xz_shmedia_normalize_usb_path("/media/usb1/sda1/../..", out, sizeof out) < 0);
 assert(xz_shmedia_normalize_usb_path("/media/usb1/sda1/../sdb1/..", out, sizeof out) < 0);
 assert(xz_shmedia_normalize_usb_path("/etc/../etc/passwd", out, sizeof out) < 0);
 assert(xz_shmedia_normalize_usb_path("../etc/passwd", out, sizeof out) < 0);
 assert(xz_shmedia_normalize_usb_path("..", out, sizeof out) < 0);
 assert(xz_shmedia_normalize_usb_path("/media/usb1/sda1\\..\\sdb1/Contents/x.wav", out, sizeof out) < 0);

 /* Synthetic hub track & name IDs: disjoint across all 4 hub slots and never colliding with export/Plus/FAKE. */
 assert(xz_shrt_hub_id_encode(0, 1) == 0);
 assert(xz_shrt_hub_id_encode(1, 1) == 0);
 assert(xz_shrt_hub_id_encode(6, 1) == 0);
 assert(xz_shrt_hub_id_encode(2, 0) == 0);
 for (int s = 2; s < XZ_SHMEDIA_SLOTS; s++) {
  uint32_t samples[4] = { 1u, 42u, 0x01ffffffu, 0x4000007bu };
  for (int k = 0; k < 4; k++) {
   uint32_t enc = xz_shrt_hub_id_encode(s, samples[k]);
   assert(enc >= XZ_SHRT_HUB_ID_BASE && enc <= XZ_SHRT_HUB_ID_END);
   assert(enc >= 0x50000000u && enc < 0x60000000u);
   int dec_slot = -1; uint32_t dec_raw = 0;
   assert(xz_shrt_hub_id_decode(enc, &dec_slot, &dec_raw));
   assert(dec_slot == s && dec_raw == samples[k]);
  }
  uint32_t nid = xz_shrt_hub_name_id(s, 99u);
  assert(nid >= XZ_SHRT_HUB_NAME_BASE && nid < 0x70000000u);
  /* Out-of-bounds name IDs fail closed (0) instead of wrapping into low name IDs. */
  assert(xz_shrt_hub_name_id(s, 0x02000001u) == 0);
  assert(xz_shrt_hub_name_id(s, 0x42000001u) == 0);
 }
 /* Non-hub IDs must not decode as hub IDs. */
 {
  int ds = -1; uint32_t dr = 0;
  assert(!xz_shrt_hub_id_decode(42u, &ds, &dr));
  assert(!xz_shrt_hub_id_decode(0x40000001u, &ds, &dr));
  assert(!xz_shrt_hub_id_decode(0x7ff00001u, &ds, &dr));
 }

 /* Queue drop by hub slot drops only unplugged hub slot commands. */
 struct xz_shrt_queue q;
 memset(&q, 0, sizeof q);
 struct xz_shrt_command c0 = { .kind = XZ_SHRT_CMD_LOAD, .deck = 0, .device_kind = 2, .track_id = 10u, .media_generation = 1u }; /* slot 0 */
 struct xz_shrt_command c2 = { .kind = XZ_SHRT_CMD_LOAD, .deck = 1, .device_kind = 2, .track_id = xz_shrt_hub_id_encode(2, 11u), .media_generation = 2u }; /* slot 2 */
 struct xz_shrt_command c3 = { .kind = XZ_SHRT_CMD_LOAD, .deck = 0, .device_kind = 2, .track_id = xz_shrt_hub_id_encode(3, 12u), .media_generation = 3u }; /* slot 3 */
 struct xz_shrt_command c2b = { .kind = XZ_SHRT_CMD_TIME_MODE, .deck = -1, .value = 1 }; /* non-LOAD preserved */
 assert(xz_shrt_cmd_slot(&c0) == 0);
 assert(xz_shrt_cmd_slot(&c2) == 2);
 assert(xz_shrt_cmd_slot(&c3) == 3);
 assert(xz_shrt_cmd_slot(&c2b) == -1);
 assert(xz_shrt_queue_push(&q, &c0) && xz_shrt_queue_push(&q, &c2) &&
        xz_shrt_queue_push(&q, &c3) && xz_shrt_queue_push(&q, &c2b));
 assert(xz_shrt_queue_drop_slot(&q, 2) == 1);
 struct xz_shrt_command popped;
 assert(xz_shrt_queue_pop(&q, &popped) && popped.kind == XZ_SHRT_CMD_LOAD && xz_shrt_cmd_slot(&popped) == 0);
 assert(xz_shrt_queue_pop(&q, &popped) && popped.kind == XZ_SHRT_CMD_LOAD && xz_shrt_cmd_slot(&popped) == 3);
 assert(xz_shrt_queue_pop(&q, &popped) && popped.kind == XZ_SHRT_CMD_TIME_MODE);
 assert(!xz_shrt_queue_pop(&q, &popped));

 puts("PASS 5 path normalization, synthetic hub ID bands, per-slot command queue drop");
}

/* ---- 6. B2B shell browsing (hub picker) + Decks 3/4 load actions ---- */
static void test_b2b_shell_and_extra_actions(void) {
 static uint16_t fb[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];
 struct xz_shell sh;
 struct xz_shell_model m;
 struct xz_shell_source_model sm;
 struct xz_shell_browse_model bm;
 memset(&m, 0, sizeof m);
 memset(&sm, 0, sizeof sm);
 memset(&bm, 0, sizeof bm);

 m.capabilities = XZ_SHELL_CAP_SOURCE | XZ_SHELL_CAP_BROWSE | XZ_SHELL_CAP_LOAD;
 m.deck_count = 4;
 m.clock_ms = 1000;
 m.source = &sm;
 m.browse = &bm;
 sm.current_known = 1;
 sm.current = XZ_SHELL_SRC_USB1;
 sm.device[0].known = (1u << XZ_SHELL_D_STATUS) | (1u << XZ_SHELL_D_NAME) | (1u << XZ_SHELL_D_TRACKS);
 sm.device[0].status = XZ_SHELL_DEVICE_READY;
 sm.device[0].name = "DJ ALICE";
 sm.device[0].tracks = 420;
 sm.device[1].known = (1u << XZ_SHELL_D_STATUS);
 sm.device[1].status = XZ_SHELL_DEVICE_LOOPBACK;

 /* 6a. Single-drive mode: USB1 key jumps directly to BROWSE (no hub picker). */
 xz_shell_init(&sh);
 struct xz_shell_action act[XZ_SHELL_ACTIONS];
 struct xz_shell_event ev = { .kind = XZ_SHELL_KEY, .key = XZ_SHELL_KEY_SOURCE_USB1, .deck = -1 };
 size_t na = xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_BROWSE);
 int saw_set = 0;
 for (size_t i = 0; i < na; i++) if (act[i].kind == XZ_SHELL_ACT_SET_SOURCE) { saw_set = 1; assert(act[i].id == XZ_SHELL_SRC_USB1 && act[i].value == 0); }
 assert(saw_set);

 /* 6b. Multi-drive hub mode: 3 drives behind USB1 hub (2 ready, 1 loading). */
 struct xz_shell_hub_drive drives[3] = {
  { .slot = 0, .ready = 1, .label = "USB 1A", .name = "DJ ALICE", .color = 0x3b82f6u, .tracks = 420, .decks = 0x1u },
  { .slot = 2, .ready = 1, .label = "USB 1B", .name = "DJ BOB",   .color = 0xf59e0bu, .tracks = 310, .decks = 0x4u },
  { .slot = 3, .ready = 0, .loading = 1, .label = "USB 1C", .name = "USB 1C", .tracks = -1, .decks = 0 },
 };
 sm.hub_port = XZ_SHELL_SRC_USB1;
 sm.hub_drives = drives;
 sm.hub_drive_count = 3;
 sm.hub_current = 0;

 xz_shell_init(&sh);
 /* Pressing USB 1 from PLAY opens SOURCE with the hub picker open! */
 na = xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE);
 assert(sh.stack[sh.depth - 1].scroll == 1); /* picker open on Drive 0 */
 xz_shell_render(&sh, &m, fb, XZ_SHELL_WIDTH); /* render with hub picker open */

 /* Pressing USB 1 again cycles the highlighted drive (0 -> 1 -> 2 -> 0). */
 na = xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 2); /* Drive 1 (DJ BOB) */
 na = xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 3); /* Drive 2 (loading) */

 /* Pushing encoder on loading Drive 2 refuses cleanly (stays in picker, no SET_SOURCE). */
 struct xz_shell_event push = { .kind = XZ_SHELL_ENCODER_PUSH, .deck = -1 };
 na = xz_shell_input(&sh, &m, &push, act);
 assert(na == 0 && xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 3);

 /* Turn encoder back -1 to DJ BOB (slot 2), push -> emits SET_SOURCE {id=USB1, value=3} + opens BROWSE! */
 struct xz_shell_event turn = { .kind = XZ_SHELL_ENCODER_TURN, .delta = -1, .deck = -1 };
 xz_shell_input(&sh, &m, &turn, act);
 assert(sh.stack[sh.depth - 1].scroll == 2);
 na = xz_shell_input(&sh, &m, &push, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_BROWSE);
 saw_set = 0;
 for (size_t i = 0; i < na; i++) {
  if (act[i].kind == XZ_SHELL_ACT_SET_SOURCE) {
   saw_set = 1;
   assert(act[i].id == XZ_SHELL_SRC_USB1 && act[i].value == 3); /* slot 2 + 1 */
  }
 }
 assert(saw_set);

 /* Touch flow: open picker, tap row 0 once to highlight, tap again to select DJ ALICE (slot 0 -> value=1). */
 sm.hub_current = 1; /* currently on DJ BOB */
 xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 2);
 struct xz_shell_rect r0 = xz_shell_source_link_rect(0);
 struct xz_shell_event tap = { .kind = XZ_SHELL_TOUCH_DOWN, .x = r0.x + r0.w / 2, .y = r0.y + r0.h / 2, .deck = -1 };
 na = xz_shell_input(&sh, &m, &tap, act);
 assert(sh.stack[sh.depth - 1].scroll == 1 && xz_shell_screen(&sh) == XZ_SHELL_SOURCE);
 na = xz_shell_input(&sh, &m, &tap, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_BROWSE);
 saw_set = 0;
 for (size_t i = 0; i < na; i++) {
  if (act[i].kind == XZ_SHELL_ACT_SET_SOURCE) { saw_set = 1; assert(act[i].value == 1); }
 }
 assert(saw_set);

 /* BACK closes the hub picker cleanly without leaving SOURCE. */
 xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll > 0);
 struct xz_shell_event back = { .kind = XZ_SHELL_KEY, .key = XZ_SHELL_KEY_BACK, .deck = -1 };
 xz_shell_input(&sh, &m, &back, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 0);

 /* 6c. Decks 3/4 load action from hub drive slot 2 (source = 3) and slot 5 (source = 6). */
 struct xz_shell_action load3 = { .kind = XZ_SHELL_ACT_LOAD, .deck = 2, .id = 777u, .value = 5 };
 struct xz_extra_deck_event xa;
 assert(xz_shrt_extra_action(&m, &load3, 2, &xa) == XZ_SHRT_EXTRA_INPUT);
 assert(xa.kind == XZ_EXTRA_IN_LOAD && xa.deck == 0 && xa.load.source == 3 && xa.load.track_id == 777u);
 struct xz_shell_action load4 = { .kind = XZ_SHELL_ACT_LOAD, .deck = 3, .id = 888u, .value = 2 };
 assert(xz_shrt_extra_action(&m, &load4, 5, &xa) == XZ_SHRT_EXTRA_INPUT);
 assert(xa.kind == XZ_EXTRA_IN_LOAD && xa.deck == 1 && xa.load.source == 6 && xa.load.track_id == 888u);
 assert(xz_shrt_extra_action(&m, &load4, 6, &xa) == XZ_SHRT_EXTRA_REFUSE); /* out of bounds */

 /* Deck source mapping preserves physical_source for hub drives. */
 struct xz_extra_decks xv;
 memset(&xv, 0, sizeof xv);
 xv.route_up = 1;
 xv.deck[0].known = XZ_EXTRA_KNOWN(XZ_EXTRA_F_SOURCE);
 xv.deck[0].loaded = 1; xv.deck[0].source = 3; xv.deck[0].physical_source = 1;
 xv.deck[1].known = XZ_EXTRA_KNOWN(XZ_EXTRA_F_SOURCE);
 xv.deck[1].loaded = 1; xv.deck[1].source = 4; xv.deck[1].physical_source = 2;
 struct xz_shell_model pm;
 memset(&pm, 0, sizeof pm);
 struct xz_shrt_extra_parts parts[XZ_EXTRA_DECKS];
 memset(parts, 0, sizeof parts);
 xz_shrt_extra_map(&pm, &xv, parts, 2000u, 2000u);
 assert(pm.deck[2].source == XZ_SHELL_SRC_USB1);
 assert(pm.deck[3].source == XZ_SHELL_SRC_USB2);

 puts("PASS 6 B2B shell hub picker (key/encoder/touch/BACK), render, and Decks 3/4 extra actions");
}

/* ---- 7. Decks 1/2 plus_rows seam, CDJMODS stem lookup on matching drive, extra_cue_store ---- */
static char cue_usb1_root[512], cue_usb2_root[512], cue_track_path[1024];
static int cue_resolve_cb(int source, uint32_t id, uint64_t gen, struct xz_extra_track *out) {
 (void)gen;
 memset(out, 0, sizeof *out);
 out->source = source;
 out->physical_source = 1;
 out->track_id = id;
 snprintf(out->path, sizeof out->path, "%s", cue_track_path);
 snprintf(out->anlz_dir, sizeof out->anlz_dir, "%s/sdb1/PIONEER/USBANLZ/P001/00000001", cue_usb1_root);
 return 0;
}

static void test_plus_rows_stems_and_cues(void) {
 /* 7a. Decks 1/2 plus_rows seam with per-hub-drive range clear. */
 xz_plus_rows_clear_slot(0);
 uint32_t id_b = xz_shrt_hub_id_encode(2, 101u);
 uint32_t id_c = xz_shrt_hub_id_encode(3, 101u); /* same raw track id on sibling drive! */
 uint32_t id_plus = 0x40000001u;
 assert(id_b && id_c && id_b != id_c);

 struct xz_plus_row rb, rc, rp;
 struct xz_plus_source sb = { .slot = 0, .id = id_b, .path = "/../sdb1/Contents/Bob/Track.wav", .title = "Bob Track", .file_type = 11 };
 struct xz_plus_source sc = { .slot = 0, .id = id_c, .path = "/../sdc1/Contents/Carol/Track.wav", .title = "Carol Track", .file_type = 11 };
 struct xz_plus_source sp = { .slot = 0, .id = id_plus, .path = "/Contents/Alice/Plus.wav", .title = "Alice Plus", .file_type = 11 };
 assert(xz_plus_row_build(&rb, &sb) == 0);
 assert(xz_plus_row_build(&rc, &sc) == 0);
 assert(xz_plus_row_build(&rp, &sp) == 0);
 assert(xz_plus_rows_put(&rb, NULL, 0) == 0);
 assert(xz_plus_rows_put(&rc, NULL, 0) == 0);
 assert(xz_plus_rows_put(&rp, NULL, 0) == 0);

 struct xz_plus_answer ans;
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT, 0, id_b, &ans) == 0);
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT, 0, id_c, &ans) == 0);
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT, 0, id_plus, &ans) == 0);

 /* Unplugging Drive B (slot 2) clears ONLY slot 2's band; Drive C & regular Plus stay intact! */
 uint32_t b_min = XZ_SHRT_HUB_ID_BASE;
 uint32_t b_max = b_min + XZ_SHRT_HUB_SLOT_STRIDE - 1u;
 xz_plus_rows_clear_range(0, b_min, b_max);
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT, 0, id_b, &ans) < 0);
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT, 0, id_c, &ans) == 0);
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT, 0, id_plus, &ans) == 0);
 /* Unplugging primary Drive A clears ONLY primary Plus/folder band [0x40000000..0x4fffffff], preserving Drive C! */
 xz_plus_rows_clear_range(0, 0x40000000u, XZ_SHRT_HUB_ID_BASE - 1u);
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT, 0, id_plus, &ans) < 0);
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT, 0, id_c, &ans) == 0);
 xz_plus_rows_clear_slot(0);

 /* 7b. CDJMODS stem lookup on matching drive: two hubbed drives with identical track path
  * "/Contents/Shared/SameTrack.wav" MUST resolve their own CDJMODS/stems/<bundle> with zero collision! */
 char da[1024], db[1024], p[1024];
 snprintf(da, sizeof da, "%s/stems/usb1/sda1", work_dir);
 snprintf(db, sizeof db, "%s/stems/usb1/sdb1", work_dir);
 snprintf(p, sizeof p, "%s/Contents/Shared", da); mkdir_p(p);
 snprintf(p, sizeof p, "%s/Contents/Shared/SameTrack.wav", da); write_text(p, "AUDIO_A");
 snprintf(p, sizeof p, "%s/CDJMODS/stems/aaaa1111bbbb2222", da); mkdir_p(p);
 snprintf(p, sizeof p, "%s/CDJMODS/index.json", da);
 write_text(p, "{\"schema\":\"overcue-index/1\",\"tracks\":{\"1\":{\"file_path\":\"/Contents/Shared/SameTrack.wav\",\"bundle\":\"aaaa1111bbbb2222\"}}}\n");

 snprintf(p, sizeof p, "%s/Contents/Shared", db); mkdir_p(p);
 snprintf(p, sizeof p, "%s/Contents/Shared/SameTrack.wav", db); write_text(p, "AUDIO_B");
 snprintf(p, sizeof p, "%s/CDJMODS/stems/cccc3333dddd4444", db); mkdir_p(p);
 snprintf(p, sizeof p, "%s/CDJMODS/index.json", db);
 write_text(p, "{\"schema\":\"overcue-index/1\",\"tracks\":{\"1\":{\"file_path\":\"/Contents/Shared/SameTrack.wav\",\"bundle\":\"cccc3333dddd4444\"}}}\n");

 struct xz_shana_stems *sa = NULL, *sb_stems = NULL;
 assert(xz_shana_stems_build(da, &sa) == 0 && sa);
 assert(xz_shana_stems_build(db, &sb_stems) == 0 && sb_stems);
 char folder_a[1024], folder_b[1024];
 assert(xz_shana_stems_find(sa, "/Contents/Shared/SameTrack.wav", folder_a, sizeof folder_a) == 0);
 assert(xz_shana_stems_find(sb_stems, "/Contents/Shared/SameTrack.wav", folder_b, sizeof folder_b) == 0);
 assert(strstr(folder_a, "/usb1/sda1/CDJMODS/stems/aaaa1111bbbb2222"));
 assert(strstr(folder_b, "/usb1/sdb1/CDJMODS/stems/cccc3333dddd4444"));
 xz_shana_stems_free(sa);
 xz_shana_stems_free(sb_stems);

 /* Direct xz_oc_bundle lookup resolves each drive independently. */
 char src_a[1024], src_b[1024];
 snprintf(src_a, sizeof src_a, "%s/Contents/Shared/SameTrack.wav", da);
 snprintf(src_b, sizeof src_b, "%s/Contents/Shared/SameTrack.wav", db);
 assert(xz_oc_bundle(src_a, folder_a, sizeof folder_a) == 0 && strstr(folder_a, "aaaa1111bbbb2222"));
 assert(xz_oc_bundle(src_b, folder_b, sizeof folder_b) == 0 && strstr(folder_b, "cccc3333dddd4444"));

 /* 7c. extra_cue_store allowed removable-media root check for hub drive (source=3, physical_source=1). */
 snprintf(cue_usb1_root, sizeof cue_usb1_root, "%s/cues/usb1", work_dir);
 snprintf(cue_usb2_root, sizeof cue_usb2_root, "%s/cues/usb2", work_dir);
 snprintf(p, sizeof p, "%s/sdb1/Contents", cue_usb1_root); mkdir_p(p);
 snprintf(p, sizeof p, "%s/sdb1/PIONEER/USBANLZ/P001/00000001", cue_usb1_root); mkdir_p(p);
 snprintf(p, sizeof p, "%s/sdb1/PIONEER/USBANLZ/P001/00000001/ANLZ0000.DAT", cue_usb1_root); write_text(p, "PMAI");
 snprintf(cue_track_path, sizeof cue_track_path, "%s/sdb1/Contents/Bob.wav", cue_usb1_root); write_text(cue_track_path, "WAV");
 mkdir_p(cue_usb2_root);

 assert(xz_cues_worker_start(cue_resolve_cb, NULL, cue_usb1_root, cue_usb2_root) == 0);
 struct xz_extra_track ht;
 assert(cue_resolve_cb(3, 55u, 1u, &ht) == 0);
 struct xz_saved_cues saved, loaded;
 memset(&saved, 0, sizeof saved);
 saved.hot[0].set = 1; saved.hot[0].ms = 12345;
 struct xz_cue_edit ed = { .kind = XZ_CUE_EDIT_HOT, .pad = 0, .point = saved.hot[0] };
 assert(xz_cues_enqueue(0, &ht, 1u, 180000, &saved, &ed) == 1);
 /* Wait briefly for cue worker to flush, then stop and restore. */
 usleep(50000);
 xz_cues_worker_stop();

 assert(xz_cues_worker_start(cue_resolve_cb, NULL, cue_usb1_root, cue_usb2_root) == 0);
 memset(&loaded, 0, sizeof loaded);
 assert(xz_cues_restore(&ht, 1u, 180000, &loaded) == 1);
 assert(loaded.hot[0].set && loaded.hot[0].ms == 12345);

 /* Inferred physical_source (0 -> matched against configured allowed root) also works cleanly. */
 struct xz_extra_track inferred = ht;
 inferred.physical_source = 0;
 memset(&loaded, 0, sizeof loaded);
 assert(xz_cues_restore(&inferred, 1u, 180000, &loaded) == 1 && loaded.hot[0].set && loaded.hot[0].ms == 12345);

 /* Escaped track path outside allowed USB1 root must be refused (0 = nothing read, no escape). */
 struct xz_extra_track bad = ht;
 snprintf(p, sizeof p, "%s/outside/PIONEER/USBANLZ/P001/00000001", work_dir); mkdir_p(p);
 snprintf(bad.path, sizeof bad.path, "%s/outside/Contents/Evil.wav", work_dir);
 memset(&loaded, 0, sizeof loaded);
 assert(xz_cues_restore(&bad, 1u, 180000, &loaded) <= 0 && !loaded.hot[0].set);
 xz_cues_worker_stop();

 puts("PASS 7 Decks 1/2 plus_rows clear_range, CDJMODS matching-drive stem lookup, Decks 3/4 extra_cue_store root check");
}

/* ---- 8. Safe eject (USB STOP) across multi-partition hubbed drives ---- */
struct fake_ur_part { char point[96]; unsigned long id; unsigned major, minor; int mounted; int busy; };
static struct {
 struct fake_ur_part p[16];
 int n;
 uint32_t clock;
 int umount_calls;
} urf;

static int ur_k_umount2(void *c, const char *target, int flags) {
 (void)c;
 urf.umount_calls++;
 for (int i = 0; i < urf.n; i++) {
  if (!strcmp(urf.p[i].point, target)) {
   if (!urf.p[i].mounted) return -EINVAL;
   if (flags & MNT_DETACH) { urf.p[i].mounted = 0; return 0; }
   if (urf.p[i].busy) return -EBUSY;
   urf.p[i].mounted = 0;
   return 0;
  }
 }
 return -EINVAL;
}
static int ur_k_mounts(void *c, int slot, struct xz_ur_mount *out, int cap) {
 (void)c;
 int k = 0;
 for (int i = 0; i < urf.n && k < cap; i++) {
  if (!urf.p[i].mounted || xz_ur_slot_of(urf.p[i].point) != slot) continue;
  memset(&out[k], 0, sizeof out[k]);
  out[k].id = urf.p[i].id; out[k].major = urf.p[i].major; out[k].minor = urf.p[i].minor;
  snprintf(out[k].point, sizeof out[k].point, "%s", urf.p[i].point);
  k++;
 }
 return k;
}
static uint32_t ur_k_now(void *c) { (void)c; return urf.clock; }
static void ur_k_sleep(void *c, unsigned ms) { (void)c; urf.clock += ms; }
static void ur_k_sync(void *c) { (void)c; }
static int ur_k_loops(void *c, const char *p) { (void)c; (void)p; return 0; }
static void ur_k_holders(void *c, const char *p) { (void)c; (void)p; }
static void ur_k_log(void *c, const char *line) { (void)c; (void)line; }
static void ur_k_begin(void *c, int slot) { (void)c; (void)slot; }
static void ur_k_gone(void *c, const char *p) { (void)c; (void)p; }
static void ur_k_settle(void *c, int slot) { (void)c; (void)slot; }

static struct xz_ur_hidden_set test_hset;
static int test_hidden_bridge(const char *point, unsigned long id, unsigned long long dev, void *ctx) {
 (void)ctx; (void)dev;
 /* Translate fake media root prefix to /media/usb1/... for xz_ur_hidden check. */
 const char *u = strstr(point, "/usb1/");
 if (!u) return 0;
 char mapped[128];
 snprintf(mapped, sizeof mapped, "/media%s", u);
 return xz_ur_hidden(&test_hset, 1000u, mapped, id, 0, 0);
}

static void test_safe_eject_usb_stop(void) {
 /* 8a. Verify XZ_UR_MOUNTS handles 10 partitions across 4 multi-partition hubbed drives (> old cap of 8). */
 static const char many[] =
  "40 15 8:1 / /media/usb1/sda1 rw - vfat /dev/sda1 rw\n"
  "41 15 8:2 / /media/usb1/sda2 rw - vfat /dev/sda2 rw\n"
  "42 15 8:17 / /media/usb1/sdb1 rw - vfat /dev/sdb1 rw\n"
  "43 15 8:18 / /media/usb1/sdb2 rw - vfat /dev/sdb2 rw\n"
  "44 15 8:33 / /media/usb1/sdc1 rw - vfat /dev/sdc1 rw\n"
  "45 15 8:34 / /media/usb1/sdc2 rw - vfat /dev/sdc2 rw\n"
  "46 15 8:49 / /media/usb1/sdd1 rw - vfat /dev/sdd1 rw\n"
  "47 15 8:50 / /media/usb1/sdd2 rw - vfat /dev/sdd2 rw\n"
  "48 15 8:65 / /media/usb1/sde1 rw - vfat /dev/sde1 rw\n"
  "49 15 8:66 / /media/usb1/sde2 rw - vfat /dev/sde2 rw\n";
 struct xz_ur_mount parsed[XZ_UR_MOUNTS];
 assert(xz_ur_parse_mounts(many, strlen(many), 1, parsed, XZ_UR_MOUNTS) == 10);

 /* 8b. Hiding ALL 4 hubbed drives during USB STOP immediately hides slots 0, 2, 3, 4 from shell_media_table_refresh. */
 char base[1024], media[1024], sysb[1024], mi[1024], mo[1024], hp[1024];
 snprintf(base, sizeof base, "%s/eject", work_dir);
 snprintf(media, sizeof media, "%s/media", base);
 snprintf(sysb, sizeof sysb, "%s/sysblock", base);
 snprintf(mi, sizeof mi, "%s/mountinfo", base);
 snprintf(mo, sizeof mo, "%s/mounts", base);
 snprintf(hp, sizeof hp, "%s/hub_params", base);
 mkdir_p(media); mkdir_p(sysb); mkdir_p(hp);
 write_text(mo, "");
 write_param(hp, "apply", "Y\n");
 write_param(hp, "music_hubs", "Y\n");
 write_param(hp, "loopback_port", "2\n");
 write_param(hp, "music_hub_devnum", "4\n");

 const char *d[] = { "sda", "sdb", "sdc", "sdd" };
 const char *pt[] = { "sda1", "sdb1", "sdc1", "sdd1" };
 struct mspec ms[4];
 struct xz_ur_mount hide_list[4];
 memset(hide_list, 0, sizeof hide_list);
 memset(&test_hset, 0, sizeof test_hset);
 static char devs[4][32];
 for (int i = 0; i < 4; i++) {
  make_sysblock(sysb, d[i], pt[i], 0);
  make_drive(media, 1, pt[i], "PIONEER", 1, 0, NULL);
  ms[i].id = (unsigned long)(200 + i);
  snprintf(devs[i], sizeof devs[i], "/dev/%s", pt[i]);
  ms[i].dev = devs[i]; ms[i].phys = 1; ms[i].name = pt[i];
  hide_list[i].id = ms[i].id;
  snprintf(hide_list[i].point, sizeof hide_list[i].point, "/media/usb1/%s", pt[i]);
 }
 write_mountinfo(mi, media, ms, 4);

 struct xz_shmedia_paths paths = { mi, media, sysb, mo };
 struct xz_shmedia_table tbl;
 memset(&tbl, 0, sizeof tbl);
 xz_shmedia_table_refresh(&paths, hp, &tbl, test_hidden_bridge, NULL);
 assert(tbl.slot[0].active && tbl.slot[2].active && tbl.slot[3].active && tbl.slot[4].active);

 /* Simulate USB STOP hiding all 4 hub mounts -> every slot immediately disappears! */
 xz_ur_hide_add(&test_hset, hide_list, 4, 1000u);
 xz_shmedia_table_refresh(&paths, hp, &tbl, test_hidden_bridge, NULL);
 assert(!tbl.slot[0].active && !tbl.slot[2].active && !tbl.slot[3].active && !tbl.slot[4].active);
 for (int i = 0; i < 4; i++) xz_ur_hide_clear(&test_hset, hide_list[i].point);

 /* 8c. Full xz_ur_unmount across 5 partitions on 4 hubbed drives unmounts every partition cleanly. */
 memset(&urf, 0, sizeof urf);
 const char *pts[5] = { "/media/usb1/sda1", "/media/usb1/sdb1", "/media/usb1/sdc1", "/media/usb1/sdd1", "/media/usb1/sdd2" };
 urf.n = 5;
 for (int i = 0; i < 5; i++) {
  snprintf(urf.p[i].point, sizeof urf.p[i].point, "%s", pts[i]);
  urf.p[i].id = (unsigned long)(300 + i);
  urf.p[i].mounted = 1;
 }
 const struct xz_ur_env env = { NULL, ur_k_umount2, ur_k_mounts, ur_k_now, ur_k_sleep, ur_k_sync,
                                ur_k_loops, ur_k_holders, ur_k_log, ur_k_begin, ur_k_gone, ur_k_settle };
 struct xz_ur_wrapper wrap;
 memset(&wrap, 0, sizeof wrap);
 assert(xz_ur_unmount(&wrap, &env, "/media/usb1/sda1", 0) == 0);
 for (int i = 0; i < 5; i++) assert(!urf.p[i].mounted);

 /* 8d. Busy hub partition (sdb1 returns EBUSY) -> xz_ur_unmount refuses clean normal unmount (returns -EBUSY)
  * while unmounting all non-busy sibling partitions, and succeeds once stock sends MNT_DETACH. */
 memset(&urf, 0, sizeof urf);
 memset(&wrap, 0, sizeof wrap);
 urf.n = 3;
 for (int i = 0; i < 3; i++) {
  snprintf(urf.p[i].point, sizeof urf.p[i].point, "%s", pts[i]);
  urf.p[i].id = (unsigned long)(400 + i);
  urf.p[i].mounted = 1;
 }
 urf.p[1].busy = 1; /* sdb1 busy */
 assert(xz_ur_unmount(&wrap, &env, "/media/usb1/sda1", 0) == -EBUSY);
 assert(!urf.p[0].mounted && urf.p[1].mounted && !urf.p[2].mounted);
 assert(urf.clock >= XZ_UR_RETRY_MS); /* waited through retry window before refusing */
 assert(xz_ur_unmount(&wrap, &env, "/media/usb1/sdb1", MNT_DETACH) == 0);
 assert(!urf.p[1].mounted);

 puts("PASS 8 safe eject (USB STOP): >8 partitions, hub hide-set visibility, multi-drive unmount & busy retry");
}

int main(int argc, char **argv) {
 assert(argc == 2);
 snprintf(work_dir, sizeof work_dir, "%s", argv[1]);
 mkdir_p(work_dir);

 test_hub_port_gating();
 test_single_and_dual_hub_drives();
 test_hotplug_unplug_and_quarantine();
 test_paths_ids_and_queue();
 test_b2b_shell_and_extra_actions();
 test_plus_rows_stems_and_cues();
 test_safe_eject_usb_stop();

 puts("PASS test_hub_multi_drive: all 8 multi-drive USB hub suites passed");
 return 0;
}
