// Single-threaded bitfield benchmark shaped like hypercore's use of quickbit
// (hypercore/lib/bitfield.js): one 256 KiB segment bitfield split into 4 KiB
// pages, with a dense quickbit index over the whole segment.
//
// Each operation is one of:
//   - download: find the first missing block from a random position (index
//     skip_first, then page find_first, as BitfieldSegment.findFirst), then
//     mark it present (page set + index_update on change, as
//     BitfieldPage.set);
//   - range:    mark a run of blocks within a page present (page fill + one
//     index_update per 128 bits, as BitfieldPage.setRange);
//   - count:    count present blocks over a page range (alternating
//     find_first calls, as BitfieldPage.count).
//
// When `blocks` blocks are present the segment is cleared and the index
// rebuilt, so the run cycles through empty, sparse and nearly full states.
//
// Usage: segment [seconds=10] [blocks=262144] [seed=1]
//
// When built with coz.h available (HAVE_COZ), every operation is a coz
// throughput progress point ("op").
//
// BENCH_RANGES (percent of ops, default 10) sets the share of range ops; count
// ops stay at 5% and downloads take the rest.
// BENCH_SEQUENTIAL=1 makes downloads search from the previous hit + 1 (the
// iteration pattern of hypercore's audit/count/mark-bitfield callers) instead
// of from a random position.
//
// BENCH_CALIBRATE_SPIN (iterations) adds a busy-loop of known cost to every
// download operation, for checking coz's predictions against reality.

#include <assert.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <quickbit.h>

#ifdef HAVE_COZ
#include <coz.h>
#else
#define COZ_PROGRESS_NAMED(name)
#endif

#define BITS_PER_PAGE     32768
#define BYTES_PER_PAGE    (BITS_PER_PAGE / 8)
#define BITS_PER_SEGMENT  2097152
#define BYTES_PER_SEGMENT (BITS_PER_SEGMENT / 8)
#define PAGES_PER_SEGMENT (BITS_PER_SEGMENT / BITS_PER_PAGE)

static _Alignas(16) uint8_t segment[BYTES_PER_SEGMENT];
static _Alignas(16) quickbit_index_t tree;

static int64_t blocks = 262144;
static int64_t present = 0;

static uint64_t calibrate_spin = 0;
static uint64_t ranges_pct = 10;
static bool sequential = false;
static int64_t cursor = 0;

static struct {
  uint64_t ops;
  uint64_t downloads;
  uint64_t ranges;
  uint64_t counts;
  uint64_t resets;
  uint64_t checksum;
} stats;

static uint64_t rng_state;

static inline uint64_t
rng_next(void) {
  uint64_t x = rng_state;
  x ^= x << 13;
  x ^= x >> 7;
  x ^= x << 17;
  return rng_state = x;
}

static inline uint8_t *
page(int64_t i) {
  return &segment[i * BYTES_PER_PAGE];
}

static double
now(void) {
  struct timespec ts;
  timespec_get(&ts, TIME_UTC);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

__attribute__((noinline)) static void
calibrate(void) {
  for (uint64_t i = 0; i < calibrate_spin; i++)
    __asm__ volatile("" ::: "memory"); // CALIBRATE_LINE
}

static void
reset(void) {
  memset(segment, 0, sizeof(segment));
  quickbit_index_init(tree, segment, BYTES_PER_SEGMENT);
  present = 0;
  stats.resets++;
}

// BitfieldPage.set
static void
page_set(int64_t bit) {
  int64_t i = bit / BITS_PER_PAGE;
  int64_t j = bit & (BITS_PER_PAGE - 1);

  if (quickbit_set(page(i), BYTES_PER_PAGE, j, true)) {
    quickbit_index_update(tree, segment, BYTES_PER_SEGMENT, bit);
    present++;
  }
}

// BitfieldPage.setRange, within page i
static void
page_set_range(int64_t i, int64_t start, int64_t end) {
  quickbit_fill(page(i), BYTES_PER_PAGE, true, start, end);

  int64_t k = start / 128;
  int64_t n = k + (end - start + 127) / 128;

  while (k <= n) {
    int64_t bit = i * BITS_PER_PAGE + k++ * 128;
    if (bit < BITS_PER_SEGMENT) quickbit_index_update(tree, segment, BYTES_PER_SEGMENT, bit);
  }
}

// BitfieldSegment.findFirst
static int64_t
segment_find_first(bool value, int64_t position) {
  position = quickbit_skip_first(tree, BYTES_PER_SEGMENT, !value, position);

  int64_t j = position & (BITS_PER_PAGE - 1);
  int64_t i = position / BITS_PER_PAGE;

  while (i < PAGES_PER_SEGMENT) {
    int64_t index = quickbit_find_first(page(i), BYTES_PER_PAGE, value, j);

    if (index != -1) return i * BITS_PER_PAGE + index;

    j = 0;
    i++;
  }

  return -1;
}

// BitfieldPage.count
static int64_t
page_count(int64_t i, int64_t start, int64_t length, bool value) {
  int64_t end = start + length;
  int64_t c = 0;
  int64_t k = start;

  while (length > 0) {
    int64_t l = quickbit_find_first(page(i), BYTES_PER_PAGE, value, k);
    if (l == -1 || l >= end) return c;

    int64_t h = quickbit_find_first(page(i), BYTES_PER_PAGE, !value, l + 1);
    if (h == -1 || h >= end) return c + end - l;

    c += h - l;
    length -= h - k;
    k = h;
  }

  return c;
}

static void
op_download(void) {
  calibrate();

  int64_t from = sequential ? cursor : (int64_t) (rng_next() % blocks);
  int64_t bit = segment_find_first(false, from);

  if (bit == -1 || bit >= blocks) bit = segment_find_first(false, 0);

  if (bit == -1 || bit >= blocks) {
    reset();
    return;
  }

  page_set(bit);
  cursor = bit + 1 < blocks ? bit + 1 : 0;

  stats.downloads++;
}

static void
op_range(void) {
  int64_t start = (int64_t) (rng_next() % blocks);
  int64_t i = start / BITS_PER_PAGE;
  int64_t j = start & (BITS_PER_PAGE - 1);
  int64_t len = 1 + (int64_t) (rng_next() % 256);

  if (j + len > BITS_PER_PAGE) len = BITS_PER_PAGE - j;

  page_set_range(i, j, j + len);

  stats.ranges++;
}

static void
op_count(void) {
  int64_t start = (int64_t) (rng_next() % blocks);
  int64_t i = start / BITS_PER_PAGE;
  int64_t j = start & (BITS_PER_PAGE - 1);
  int64_t len = 1 + (int64_t) (rng_next() % 4096);

  if (j + len > BITS_PER_PAGE) len = BITS_PER_PAGE - j;

  stats.checksum += page_count(i, j, len, true);
  stats.counts++;
}

int
main(int argc, char **argv) {
  double seconds = argc > 1 ? atof(argv[1]) : 10;
  if (argc > 2) blocks = strtoll(argv[2], NULL, 10);
  rng_state = argc > 3 ? strtoull(argv[3], NULL, 10) : 1;
  if (rng_state == 0) rng_state = 1;

  const char *spin = getenv("BENCH_CALIBRATE_SPIN");
  if (spin) calibrate_spin = strtoull(spin, NULL, 10);

  const char *ranges = getenv("BENCH_RANGES");
  if (ranges) ranges_pct = strtoull(ranges, NULL, 10);
  sequential = getenv("BENCH_SEQUENTIAL") && strcmp(getenv("BENCH_SEQUENTIAL"), "1") == 0;

  assert(ranges_pct <= 95);

  assert(blocks > 0 && blocks <= BITS_PER_SEGMENT);

  reset();
  stats.resets = 0;

  double start = now();
  double deadline = start + seconds;

  while (true) {
    uint64_t r = rng_next() % 100;

    if (r < 95 - ranges_pct) op_download();
    else if (r < 95) op_range();
    else op_count();

    COZ_PROGRESS_NAMED("op");

    // Ranges can complete the segment without a download noticing.
    if (present >= blocks) reset();

    if ((++stats.ops & 1023) == 0 && now() >= deadline) break;
  }

  double elapsed = now() - start;

  printf("%.0f ops/s over %.2fs (blocks=%" PRId64 " spin=%" PRIu64 " ranges=%" PRIu64 "%% sequential=%d)\n", stats.ops / elapsed, elapsed, blocks, calibrate_spin, ranges_pct, sequential);
  printf("downloads=%" PRIu64 " ranges=%" PRIu64 " counts=%" PRIu64 " resets=%" PRIu64 " checksum=%" PRIu64 "\n", stats.downloads, stats.ranges, stats.counts, stats.resets, stats.checksum);

  return 0;
}
