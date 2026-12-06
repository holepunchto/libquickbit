#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/quickbit.h"

// Differential test of quickbit_find_first/quickbit_find_last against a plain
// bit-by-bit reference, over random fields of many lengths, densities and
// alignments, from every position (including negative and out-of-range ones).
// Each field ends exactly at the end of its heap allocation, so that reads past
// the field are caught when built with -fsanitize=address.

#define max_len 300

static uint64_t rng_state = 0x2545f4914f6cdd1dULL;

static uint64_t
rng_next(void) {
  uint64_t x = rng_state;
  x ^= x << 13;
  x ^= x >> 7;
  x ^= x << 17;
  return rng_state = x;
}

static bool
get(const uint8_t *field, int64_t bit) {
  return (field[bit / 8] & (1 << (bit & 7))) != 0;
}

static int64_t
reference_find_first(const uint8_t *field, size_t len, bool value, int64_t position) {
  int64_t n = len * 8;

  if (position < 0) position += n;
  if (position < 0) position = 0;

  for (int64_t i = position; i < n; i++) {
    if (get(field, i) == value) return i;
  }

  return -1;
}

static int64_t
reference_find_last(const uint8_t *field, size_t len, bool value, int64_t position) {
  int64_t n = len * 8;

  if (position < 0) position += n;
  if (position < 0) return -1;
  if (position >= n) position = n - 1;

  for (int64_t i = position; i >= 0; i--) {
    if (get(field, i) == value) return i;
  }

  return -1;
}

static void
fill_random(uint8_t *field, size_t len, int density) {
  for (size_t i = 0; i < len; i++) {
    uint8_t byte = 0;

    for (int k = 0; k < 8; k++) {
      if ((int) (rng_next() % 64) < density) byte |= 1 << k;
    }

    field[i] = byte;
  }

  // Runs of all-zero and all-one bytes, so that 128-bit blocks are skipped.
  if (len > 0 && rng_next() % 2) {
    size_t start = rng_next() % len;
    size_t run = rng_next() % (len - start + 1);
    memset(&field[start], rng_next() % 2 ? 0xff : 0, run);
  }
}

int
main() {
  const int densities[] = {0, 1, 4, 32, 60, 63, 64};

  uint64_t checks = 0;

  for (int round = 0; round < 2000; round++) {
    size_t len = rng_next() % (max_len + 1);
    size_t align = rng_next() % 16;
    int density = densities[rng_next() % (sizeof(densities) / sizeof(densities[0]))];

    uint8_t *buffer = malloc(align + len + 1);
    assert(buffer != NULL);

    // Place the field at the very end of the allocation.
    uint8_t *field = &buffer[1 + align];

    fill_random(field, len, density);

    int64_t n = len * 8;

    for (int64_t position = -n - 2; position <= n + 2; position++) {
      for (int value = 0; value <= 1; value++) {
        int64_t expected = reference_find_first(field, len, value, position);
        int64_t actual = quickbit_find_first(field, len, value, position);

        if (actual != expected) {
          fprintf(stderr, "find_first(len=%zu, align=%zu, value=%d, position=%lld) = %lld, expected %lld\n", len, align, value, (long long) position, (long long) actual, (long long) expected);
          return 1;
        }

        expected = reference_find_last(field, len, value, position);
        actual = quickbit_find_last(field, len, value, position);

        if (actual != expected) {
          fprintf(stderr, "find_last(len=%zu, align=%zu, value=%d, position=%lld) = %lld, expected %lld\n", len, align, value, (long long) position, (long long) actual, (long long) expected);
          return 1;
        }

        checks += 2;
      }
    }

    free(buffer);
  }

  printf("%llu checks passed\n", (unsigned long long) checks);

  return 0;
}
