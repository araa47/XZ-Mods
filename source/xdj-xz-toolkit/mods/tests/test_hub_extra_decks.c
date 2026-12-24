/* SPDX-License-Identifier: MIT */
/* Real extra_player.c + ram/extra.c test for hubbed drives (source = 3..6, physical_source = 1..2):
 *   - Deck 3 loads & plays a real WAV from hub drive 2 on USB 1 (source = 3, physical_source = 1,
 *     path = ".../usb1/sdb1/hub_b.wav") while Deck 4 plays from primary drive on USB 1 (source = 1).
 *   - Verifies view.deck[0].source == 3 and view.deck[0].physical_source == 1.
 *   - Verifies USB STOP on physical port 1 (xz_ram_extra_source_gone(svc, 1) + xz_xp_release_source(p, 1, stop)):
 *     Deck 3 (RAM-cached hub drive track) plays on from RAM with 0 open FDs on usb1/sdb1;
 *     Deck 4 (uncached track) is unloaded with 0 open FDs on usb1/sda1.
 *   - Verifies without RAM: Deck 3 (hub drive on USB 1) is unloaded on USB STOP(1) while Deck 4 on USB 2 stays playing. */
#define main retained_player_acceptance
#include "../test_extra_player.c"
#undef main
#include "../ram/budget.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static char hub_base[512];
static char track_path[3][640]; /* 0: usb1/sda1/a.wav (src 1), 1: usb1/sdb1/b.wav (src 3), 2: usb2/sdc1/c.wav (src 2) */
static atomic_uint hub_gen[XZ_EXTRA_MAX_SOURCES];

static uint64_t hub_generation(void *unused, unsigned source) {
 (void)unused;
 assert(source >= 1 && source <= XZ_EXTRA_MAX_SOURCES);
 return atomic_load(&hub_gen[source - 1]);
}
static uint64_t hub_cue_generation(unsigned source) { return hub_generation(NULL, source); }

static int hub_resolve(int source, uint32_t id, uint64_t generation, struct xz_extra_track *out) {
 if (id < 1 || id > 3) return -1;
 int want_src = id == 1 ? 1 : id == 2 ? 3 : 2;
 int phys = id == 3 ? 2 : 1;
 if (source != want_src || generation != hub_generation(NULL, (unsigned)source)) return -1;
 int rc = resolve(phys, 1, out);
 out->source = source;
 out->physical_source = phys;
 out->track_id = id;
 snprintf(out->path, sizeof out->path, "%s", track_path[id - 1]);
 return rc;
}
static int no_cue_write(int deck, const struct xz_extra_track *t, uint64_t gen, int32_t length,
                        const struct xz_saved_cues *s, const struct xz_cue_edit *edit) {
 (void)deck; (void)t; (void)gen; (void)length; (void)s; (void)edit; return 1;
}

static struct { int deck, slot; uint32_t stop; enum xz_xp_release what; } said[16];
static int says;
static void answer(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 assert(ctx == &says && says < 16);
 said[says].deck = deck; said[says].slot = slot; said[says].stop = stop; said[says].what = what; says++;
}
static int answered(int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 for (int i = 0; i < says; i++)
  if (said[i].deck == deck && said[i].slot == slot && said[i].stop == stop && said[i].what == what) return 1;
 return 0;
}

static int fds_under(const char *prefix) {
 DIR *dir = opendir("/proc/self/fd");
 assert(dir);
 int n = 0; size_t len = strlen(prefix);
 struct dirent *e;
 while ((e = readdir(dir))) {
  char link[300], target[1024];
  if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
  snprintf(link, sizeof link, "/proc/self/fd/%s", e->d_name);
  ssize_t got = readlink(link, target, sizeof target - 1);
  if (got <= 0) continue;
  target[got] = 0;
  if (!strncmp(target, prefix, len) && target[len] == '/') n++;
 }
 closedir(dir);
 return n;
}
static uint64_t wall_ms(void) {
 struct timespec t; assert(!clock_gettime(CLOCK_MONOTONIC, &t));
 return (uint64_t)t.tv_sec * 1000u + (unsigned long)t.tv_nsec / 1000000u;
}
static void real_nap(void) { struct timespec t = {0, 2000000}; nanosleep(&t, NULL); }
static void wait_fds(const char *prefix, int want, int stepping) {
 uint64_t deadline = wall_ms() + 10000;
 while (fds_under(prefix) != want) {
  assert(wall_ms() < deadline);
  if (stepping) advance(10);
  real_nap();
 }
}
static struct xz_ram_status ram_of(struct xz_ram_extra *s, unsigned d) { struct xz_ram_status r; xz_ram_extra_status(s, d, &r); return r; }
static void copy_file(const char *from, const char *to) {
 FILE *in = fopen(from, "rb"), *out = fopen(to, "wb"); assert(in && out);
 unsigned char b[32768]; size_t n;
 while ((n = fread(b, 1, sizeof b, in))) assert(fwrite(b, 1, n, out) == n);
 assert(!ferror(in)); fclose(in); assert(!fclose(out));
}
static void load_hub(int deck, int source, uint32_t id) {
 struct xz_extra_deck_event e = event(deck, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = source; e.load.track_id = id;
 e.load.media_generation = hub_generation(NULL, (unsigned)source);
 assert(input(e)); step();
 assert(view.deck[deck].loaded && view.deck[deck].source == source);
}

static void test_hub_decks34_without_ram(const char *usb1_dir, const char *usb2_dir) {
 clock_ms = 1000; master = 12000; says = 0;
 atomic_store(&hub_gen[0], 11); atomic_store(&hub_gen[1], 22); atomic_store(&hub_gen[2], 33);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                         now_ms, resolve, master_bpm, NULL, hub_resolve, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(12345); step();
 xz_xp_set_source_generation(p, hub_cue_generation);
 xz_xp_set_cue_store(p, NULL, no_cue_write);
 xz_xp_set_release_answer(p, answer, &says);

 /* Deck 3 loads hub drive B (source=3, physical_source=1); Deck 4 loads USB 2 (source=2, physical_source=2). */
 load_hub(0, 3, 2);
 load_hub(1, 2, 3);
 assert(view.deck[0].physical_source == 1 && view.deck[1].physical_source == 2);
 press(0, XZ_EXTRA_IN_PLAY); press(1, XZ_EXTRA_IN_PLAY);
 advance(400);
 assert(view.deck[0].playing && view.deck[1].playing);
 assert(fds_under(usb1_dir) == 1 && fds_under(usb2_dir) == 1);

 /* USB STOP on physical port 1 unloads Deck 3 (hub drive source=3!) and closes its FD; Deck 4 on USB 2 stays playing! */
 assert(xz_xp_release_source(p, 1, 71) == 2);
 atomic_store(&hub_gen[0], 0); atomic_store(&hub_gen[2], 0);
 for (unsigned i = 0; i < 4 && says < 2; i++) step();
 assert(answered(0, 1, 71, XZ_XP_RELEASE_UNLOADED) && answered(1, 1, 71, XZ_XP_RELEASE_NOTHING));
 assert(!view.deck[0].loaded && view.deck[1].loaded && view.deck[1].playing);
 assert(fds_under(usb1_dir) == 0 && fds_under(usb2_dir) == 1);

 xz_xp_stop(p); xz_xp_destroy(p); p = NULL;
 assert(fds_under(usb1_dir) == 0 && fds_under(usb2_dir) == 0);
 puts("PASS hub Deck 3/4 playback & USB STOP (no RAM): hub source=3 on USB1 unloaded, USB2 deck untouched");
}

static void test_hub_decks34_with_ram(const char *usb1_dir) {
 clock_ms = 1000; master = 12000; says = 0;
 atomic_store(&hub_gen[0], 11); atomic_store(&hub_gen[2], 33);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                         now_ms, resolve, master_bpm, NULL, hub_resolve, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(12345); step();
 struct xz_ram_extra *svc = xz_ram_extra_create(NULL, fake_link, hub_generation); assert(svc);
 struct xz_ram_player_service ops = xz_ram_extra_player_service(svc);
 xz_xp_set_ram_service(p, &ops);
 xz_xp_set_source_generation(p, hub_cue_generation);
 xz_xp_set_cue_store(p, NULL, no_cue_write);
 xz_xp_set_release_answer(p, answer, &says);

 /* Deck 3 plays hub drive B (source=3, physical=1) -> RAM cached; Deck 4 plays primary drive A (source=1) -> cancelled. */
 load_hub(0, 3, 2);
 load_hub(1, 1, 1);
 struct xz_ram_status s1 = ram_of(svc, 1);
 assert(xz_ram_extra_command(svc, 1, XZ_RAM_CANCEL, &s1.key) == XZ_RAM_ACCEPTED);
 press(0, XZ_EXTRA_IN_PLAY); press(1, XZ_EXTRA_IN_PLAY);
 uint64_t deadline = wall_ms() + 10000;
 while (ram_of(svc, 0).state != XZ_RAM_READY) {
  assert(wall_ms() < deadline && ram_of(svc, 0).state != XZ_RAM_ERROR);
  advance(10); real_nap();
 }
 wait_fds(usb1_dir, 1, 1); /* only Deck 4 still holds an FD on USB 1 */

 /* USB STOP on physical port 1: Deck 3 keeps playing from RAM, Deck 4 unloaded, 0 FDs remain on USB 1! */
 xz_ram_extra_source_gone(svc, 1);
 assert(xz_xp_release_source(p, 1, 72) == 2);
 advance(10);
 atomic_store(&hub_gen[0], 0); atomic_store(&hub_gen[2], 0);
 assert(answered(0, 1, 72, XZ_XP_RELEASE_KEPT) && answered(1, 1, 72, XZ_XP_RELEASE_UNLOADED));
 assert(view.deck[0].playing && view.deck[0].loaded && !view.deck[1].loaded);
 wait_fds(usb1_dir, 0, 1);
 advance(500);
 assert(view.deck[0].playing && fds_under(usb1_dir) == 0);

 xz_xp_stop(p);
 xz_ram_extra_destroy(svc);
 xz_xp_destroy(p); p = NULL;
 assert(fds_under(usb1_dir) == 0);
 puts("PASS hub Deck 3/4 playback & USB STOP (RAM): hub source=3 plays on from RAM with 0 stick FDs");
}

int main(int argc, char **argv) {
 assert(argc == 3); assert(!pthread_mutex_init(&f.lock, NULL));
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]);
 snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 build_analysis();
 snprintf(hub_base, sizeof hub_base, "%s", argv[1]);

 char usb1_dir[560], usb2_dir[560], d[600];
 snprintf(usb1_dir, sizeof usb1_dir, "%s/usb1", argv[1]);
 snprintf(usb2_dir, sizeof usb2_dir, "%s/usb2", argv[1]);
 mkdir(usb1_dir, 0755); mkdir(usb2_dir, 0755);
 snprintf(d, sizeof d, "%s/sda1", usb1_dir); mkdir(d, 0755);
 snprintf(d, sizeof d, "%s/sdb1", usb1_dir); mkdir(d, 0755);
 snprintf(d, sizeof d, "%s/sdc1", usb2_dir); mkdir(d, 0755);

 snprintf(track_path[0], sizeof track_path[0], "%s/sda1/a.wav", usb1_dir);
 snprintf(track_path[1], sizeof track_path[1], "%s/sdb1/b.wav", usb1_dir);
 snprintf(track_path[2], sizeof track_path[2], "%s/sdc1/c.wav", usb2_dir);
 for (int i = 0; i < 3; i++) copy_file(argv[2], track_path[i]);

 test_hub_decks34_without_ram(usb1_dir, usb2_dir);
 test_hub_decks34_with_ram(usb1_dir);
 pthread_mutex_destroy(&f.lock);
 return 0;
}
