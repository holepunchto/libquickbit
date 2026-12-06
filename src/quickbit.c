#include <simdle.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../include/quickbit.h"

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

static inline bool
quickbit__get_unchecked(const quickbit_t field, uint64_t bit) {
  uint64_t offset = bit & 7;
  uint64_t i = bit / 8;

  return (field[i] & (1 << offset)) != 0;
}

// Index of the lowest set bit. `x` must be non-zero.
static inline int
quickbit__ctz64(uint64_t x) {
#if defined(_MSC_VER) && !defined(__clang__)
  unsigned long r;
#if defined(_M_X64) || defined(_M_ARM64)
  _BitScanForward64(&r, x);
#else
  if (_BitScanForward(&r, (unsigned long) x)) return (int) r;
  _BitScanForward(&r, (unsigned long) (x >> 32));
  r += 32;
#endif
  return (int) r;
#else
  return __builtin_ctzll(x);
#endif
}

// Index of the highest set bit. `x` must be non-zero.
static inline int
quickbit__msb64(uint64_t x) {
#if defined(_MSC_VER) && !defined(__clang__)
  unsigned long r;
#if defined(_M_X64) || defined(_M_ARM64)
  _BitScanReverse64(&r, x);
#else
  if (_BitScanReverse(&r, (unsigned long) (x >> 32))) return (int) r + 32;
  _BitScanReverse(&r, (unsigned long) x);
#endif
  return (int) r;
#else
  return 63 - __builtin_clzll(x);
#endif
}

// Load the 64 bits starting at byte `byte` as a word where bit k is field bit
// `byte * 8 + k`, regardless of host byte order. Bytes past `len` read as zero.
static inline uint64_t
quickbit__load_u64(const quickbit_t field, size_t len, size_t byte) {
  uint64_t word = 0;

  if (byte + 8 <= len) {
    memcpy(&word, &field[byte], 8);

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    word = __builtin_bswap64(word);
#endif
  } else {
    for (size_t k = 0; byte + k < len; k++) {
      word |= (uint64_t) field[byte + k] << (k * 8);
    }
  }

  return word;
}

// Find the first bit equal to `value` in [start, end), scanning a word at a
// time. Requires 0 <= start and end <= len * 8.
static inline int64_t
quickbit__find_first_in(const quickbit_t field, size_t len, bool value, int64_t start, int64_t end) {
  int64_t i = start;

  while (i < end) {
    int64_t base = i & ~(int64_t) 63;

    uint64_t word = quickbit__load_u64(field, len, (size_t) base / 8);

    if (!value) word = ~word;

    word &= ~(uint64_t) 0 << (i - base);

    if (end - base < 64) word &= ((uint64_t) 1 << (end - base)) - 1;

    if (word) return base + quickbit__ctz64(word);

    i = base + 64;
  }

  return -1;
}

// Find the last bit equal to `value` in [start, end], scanning a word at a
// time. Requires 0 <= start and end < len * 8.
static inline int64_t
quickbit__find_last_in(const quickbit_t field, size_t len, bool value, int64_t start, int64_t end) {
  int64_t i = end;

  while (i >= start) {
    int64_t base = i & ~(int64_t) 63;

    uint64_t word = quickbit__load_u64(field, len, (size_t) base / 8);

    if (!value) word = ~word;

    if (i - base < 63) word &= ((uint64_t) 1 << (i - base + 1)) - 1;

    if (start > base) word &= ~(uint64_t) 0 << (start - base);

    if (word) return base + quickbit__msb64(word);

    i = base - 1;
  }

  return -1;
}

bool
quickbit_get(const quickbit_t field, size_t len, int64_t bit) {
  int64_t n = len * 8;

  if (bit < 0) bit += n;
  if (bit < 0 || bit >= n) return false;

  return quickbit__get_unchecked(field, (uint64_t) bit);
}

static inline bool
quickbit__set_unchecked(quickbit_t field, uint64_t bit, bool value) {
  uint64_t offset = bit & 7;
  uint64_t i = bit / 8;
  uint64_t mask = 1 << offset;

  if (value) {
    if ((field[i] & mask) != 0) {
      return false;
    }
  } else {
    if ((field[i] & mask) == 0) {
      return false;
    }
  }

  field[i] ^= mask;

  return true;
}

bool
quickbit_set(quickbit_t field, size_t len, int64_t bit, bool value) {
  int64_t n = len * 8;

  if (bit < 0) bit += n;
  if (bit < 0 || bit >= n) return false;

  return quickbit__set_unchecked(field, (uint64_t) bit, value);
}

void
quickbit_fill(const quickbit_t field, size_t len, bool value, int64_t start, int64_t end) {
  int64_t n = len * 8;

  if (start < 0) start += n;
  if (end < 0) end += n;
  if (start < 0 || start >= n || start >= end) return;

  int64_t i = start / 8;
  int64_t j = end / 8;
  int64_t offset;

  offset = start & 7;

  if (offset != 0) {
    uint8_t shift = 8 - offset;
    if (end - start < shift) shift = end - start;

    uint8_t mask = ((1 << shift) - 1) << offset;

    if (value) field[i] |= mask;
    else field[i] &= ~mask;

    i++;
  }

  offset = end & 7;

  if (offset != 0 && j >= i) {
    uint8_t mask = (1 << offset) - 1;

    if (value) field[j] |= mask;
    else field[j] &= ~mask;
  }

  if (i < j) memset(&field[i], value ? 0xff : 0, j - i);
}

void
quickbit_clear(const quickbit_t field, size_t len, const quickbit_chunk_t *chunk) {
  if (chunk->offset >= len) return;

  int64_t n = len;
  int64_t m = chunk->len;

  int64_t i = chunk->offset;
  int64_t j = 0;

  while (((i & 15) != 0 || (j & 15) != 0) && i < n && j < m) {
    field[i] = field[i] & ~chunk->field[j];
    i++;
    j++;
  }

  while (i + 15 < n && j + 15 < m) {
    simdle_v128_t a = simdle_load_v128_u8(&field[i]);
    simdle_v128_t b = simdle_load_v128_u8(&chunk->field[j]);

    simdle_store_v128_u8(&field[i], simdle_clear_v128_u8(a, b));

    i += 16;
    j += 16;
  }

  while (i < n && j < m) {
    field[i] = field[i] & ~chunk->field[j];
    i++;
    j++;
  }
}

int64_t
quickbit_find_first(const quickbit_t field, size_t len, bool value, int64_t position) {
  int64_t n = len * 8;

  if (position < 0) position += n;
  if (position < 0) position = 0;
  if (position >= n) return -1;

  int64_t i = position;

  if ((i & 127) != 0) {
    // Fast path for the common case of the very first bit matching, such as
    // when iterating from a previous result.
    if (quickbit__get_unchecked(field, i) == value) return i;

    int64_t end = (i | 127) + 1;
    if (end > n) end = n;

    int64_t result = quickbit__find_first_in(field, len, value, i + 1, end);
    if (result != -1) return result;

    i = end;
  }

  while (i + 127 < n) {
    simdle_v128_t v = simdle_load_v128_u8(&field[i / 8]);
    simdle_v128_t t = value ? simdle_ctz_v128_u32(v) : simdle_cto_v128_u32(v);

    int16_t offset = 0;

    for (int j = 0; j < 4; j++) {
      int16_t v = t.u32[j];
      offset += v;
      if (v != 32) return i + offset;
    }

    i += 128;
  }

  if (i < n) return quickbit__find_first_in(field, len, value, i, n);

  return -1;
}

int64_t
quickbit_find_last(const quickbit_t field, size_t len, bool value, int64_t position) {
  int64_t n = len * 8;

  if (position < 0) position += n;
  if (position < 0) return -1;
  if (position >= n) position = n - 1;

  int64_t i = position;

  if ((i & 127) != 127) {
    // Fast path for the common case of the very first bit matching, such as
    // when iterating from a previous result.
    if (quickbit__get_unchecked(field, i) == value) return i;

    int64_t start = i & ~(int64_t) 127;

    int64_t result = quickbit__find_last_in(field, len, value, start, i - 1);
    if (result != -1) return result;

    i = start - 1;
  }

  while (i - 127 >= 0) {
    simdle_v128_t v = simdle_load_v128_u8(&field[(i - 127) / 8]);
    simdle_v128_t t = value ? simdle_clz_v128_u32(v) : simdle_clo_v128_u32(v);

    int16_t offset = 0;

    for (int j = 3; j >= 0; j--) {
      int16_t v = t.u32[j];
      offset += v;
      if (v != 32) return i - offset;
    }

    i -= 128;
  }

  if (i >= 0) return quickbit__find_last_in(field, len, value, 0, i);

  return -1;
}

static inline const quickbit_chunk_t *
quickbit__select_chunk(const quickbit_chunk_t chunks[], size_t len, int64_t offset) {
  for (size_t i = 0; i < len; i++) {
    const quickbit_chunk_t *next = &chunks[i];

    int64_t start = next->offset;
    int64_t end = next->offset + next->len;

    if (offset >= start && offset + 16 <= end) {
      return next;
    }
  }

  return NULL;
}

static inline int64_t
quickbit_index__bit_offset(bool bit, int64_t offset) {
  return bit == 0 ? offset : (QUICKBIT_INDEX_LEN * 8 / 2) + offset;
}

static inline int64_t
quickbit_index__byte_offset(bool bit, int64_t offset) {
  return bit == 0 ? offset : (QUICKBIT_INDEX_LEN / 2) + offset;
}

void
quickbit_index_init(quickbit_index_t index, const quickbit_t field, size_t len) {
  for (int64_t i = 0; i < 128; i++) {
    for (int64_t j = 0; j < 128; j++) {
      int64_t offset = (i * 128 + j) * 16;
      bool allz = true;
      bool allo = false;

      if (offset + 16 <= (int64_t) len) {
        simdle_v128_t vec = simdle_load_v128_u8(&field[offset]);

        allz = simdle_allz_v128(vec);
        allo = simdle_allo_v128(vec);
      }

      int64_t k = i * 128 + 128 + j;

      quickbit__set_unchecked(index, quickbit_index__bit_offset(0, k), allz);

      quickbit__set_unchecked(index, quickbit_index__bit_offset(1, k), allo);
    }

    bool allo;

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(0, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, i), allo);

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(1, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, i), allo);
  }
}

void
quickbit_index_init_sparse(quickbit_index_t index, const quickbit_chunk_t chunks[], size_t len) {
  for (int64_t i = 0; i < 128; i++) {
    for (int64_t j = 0; j < 128; j++) {
      int64_t offset = (i * 128 + j) * 16;
      bool allz = true;
      bool allo = false;

      const quickbit_chunk_t *chunk = quickbit__select_chunk(chunks, len, offset);

      if (chunk != NULL) {
        simdle_v128_t vec = simdle_load_v128_u8(&chunk->field[offset - chunk->offset]);

        allz = simdle_allz_v128(vec);
        allo = simdle_allo_v128(vec);
      }

      int64_t k = i * 128 + 128 + j;

      quickbit__set_unchecked(index, quickbit_index__bit_offset(0, k), allz);

      quickbit__set_unchecked(index, quickbit_index__bit_offset(1, k), allo);
    }

    bool allo;

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(0, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, i), allo);

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(1, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, i), allo);
  }
}

bool
quickbit_index_is(quickbit_index_t index, int64_t bit, bool value) {
  return quickbit__get_unchecked(index, quickbit_index__bit_offset(value, 128 + bit / 128));
}

static inline bool
quickbit_index__update_propagate(quickbit_index_t index, int64_t bit, simdle_v128_t vec) {
  int64_t i = bit / 16384;
  int64_t j = bit / 128;

  bool changed = false;

  if (quickbit__set_unchecked(index, quickbit_index__bit_offset(0, 128 + j), simdle_allz_v128(vec))) {
    changed = true;

    bool allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(0, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, i), allo);
  }

  if (quickbit__set_unchecked(index, quickbit_index__bit_offset(1, 128 + j), simdle_allo_v128(vec))) {
    changed = true;

    bool allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(1, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, i), allo);
  }

  return changed;
}

bool
quickbit_index_update(quickbit_index_t index, const quickbit_t field, size_t len, int64_t bit) {
  int64_t n = len * 8;

  if (bit < 0) bit += n;
  if (bit < 0 || bit >= n) return false;

  return quickbit_index__update_propagate(index, bit, simdle_load_v128_u8(&field[bit / 128 * 16]));
}

bool
quickbit_index_update_sparse(quickbit_index_t index, const quickbit_chunk_t chunks[], size_t len, int64_t bit) {
  if (len == 0) return false;

  const quickbit_chunk_t *last = &chunks[len - 1];

  int64_t n = (last->offset + last->len) * 8;

  if (bit < 0) bit += n;
  if (bit < 0 || bit >= n) return false;

  int64_t offset = bit / 128 * 16;

  const quickbit_chunk_t *chunk = quickbit__select_chunk(chunks, len, offset);

  if (chunk == NULL) return false;

  return quickbit_index__update_propagate(index, bit, simdle_load_v128_u8(&chunk->field[offset - chunk->offset]));
}

int
quickbit_index_fill(quickbit_index_t index, const quickbit_t field, size_t len, bool value, int64_t start, int64_t end) {
  if (start < 0 || start >= end) return 0;

  int64_t i = start / 16384;
  int64_t n = 1 + ((end - 1) / 16384);

  int64_t j = start / 128;
  int64_t m = 1 + ((end - 1) / 128);

  if ((start & 127) != 0) {
    simdle_v128_t vec = simdle_load_v128_u8(&field[j * 16]);

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, 128 + j), simdle_allz_v128(vec));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, 128 + j), simdle_allo_v128(vec));

    j++;
  }

  if ((end & 127) != 0 && j < m) {
    simdle_v128_t vec = simdle_load_v128_u8(&field[(m - 1) * 16]);

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, 128 + m - 1), simdle_allz_v128(vec));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, 128 + m - 1), simdle_allo_v128(vec));

    m--;
  }

  if (j < m) {
    quickbit_fill(
      index,
      QUICKBIT_INDEX_LEN,
      value == 0,
      quickbit_index__bit_offset(0, 128 + j),
      quickbit_index__bit_offset(0, 128 + m)
    );

    quickbit_fill(
      index,
      QUICKBIT_INDEX_LEN,
      value == 1,
      quickbit_index__bit_offset(1, 128 + j),
      quickbit_index__bit_offset(1, 128 + m)
    );
  }

  if ((start & 16383) != 0) {
    bool allo;

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(0, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, i), allo);

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(1, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, i), allo);

    i++;
  }

  if ((end & 16383) != 0 && i < n) {
    bool allo;

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(0, (n - 1) * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, n - 1), allo);

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(1, (n - 1) * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, n - 1), allo);

    n--;
  }

  if (i < n) {
    quickbit_fill(
      index,
      QUICKBIT_INDEX_LEN,
      value == 0,
      quickbit_index__bit_offset(0, i),
      quickbit_index__bit_offset(0, n)
    );

    quickbit_fill(
      index,
      QUICKBIT_INDEX_LEN,
      value == 1,
      quickbit_index__bit_offset(1, i),
      quickbit_index__bit_offset(1, n)
    );
  }

  return 0;
}

int
quickbit_index_fill_sparse(quickbit_index_t index, const quickbit_chunk_t chunks[], size_t len, bool value, int64_t start, int64_t end) {
  if (start < 0 || start >= end) return 0;

  int64_t i = start / 16384;
  int64_t n = 1 + ((end - 1) / 16384);

  int64_t j = start / 128;
  int64_t m = 1 + ((end - 1) / 128);

  if ((start & 127) != 0) {
    int64_t offset = j * 16;
    bool allz = true;
    bool allo = false;

    const quickbit_chunk_t *chunk = quickbit__select_chunk(chunks, len, offset);

    if (chunk != NULL) {
      simdle_v128_t vec = simdle_load_v128_u8(&chunk->field[offset - chunk->offset]);

      allz = simdle_allz_v128(vec);
      allo = simdle_allo_v128(vec);
    }

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, 128 + j), allz);

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, 128 + j), allo);

    j++;
  }

  if ((end & 127) != 0 && j < m) {
    int64_t offset = (m - 1) * 16;
    bool allz = true;
    bool allo = false;

    const quickbit_chunk_t *chunk = quickbit__select_chunk(chunks, len, offset);

    if (chunk != NULL) {
      simdle_v128_t vec = simdle_load_v128_u8(&chunk->field[offset - chunk->offset]);

      allz = simdle_allz_v128(vec);
      allo = simdle_allo_v128(vec);
    }

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, 128 + m - 1), allz);

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, 128 + m - 1), allo);

    m--;
  }

  if (j < m) {
    quickbit_fill(
      index,
      QUICKBIT_INDEX_LEN,
      value == 0,
      quickbit_index__bit_offset(0, 128 + j),
      quickbit_index__bit_offset(0, 128 + m)
    );

    quickbit_fill(
      index,
      QUICKBIT_INDEX_LEN,
      value == 1,
      quickbit_index__bit_offset(1, 128 + j),
      quickbit_index__bit_offset(1, 128 + m)
    );
  }

  if ((start & 16383) != 0) {
    bool allo;

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(0, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, i), allo);

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(1, i * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, i), allo);

    i++;
  }

  if ((end & 16383) != 0 && i < n) {
    bool allo;

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(0, (n - 1) * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(0, n - 1), allo);

    allo = simdle_allo_v128(simdle_load_v128_u8(&index[quickbit_index__byte_offset(1, (n - 1) * 16 + 16)]));

    quickbit__set_unchecked(index, quickbit_index__bit_offset(1, n - 1), allo);

    n--;
  }

  if (i < n) {
    quickbit_fill(
      index,
      QUICKBIT_INDEX_LEN,
      value == 0,
      quickbit_index__bit_offset(0, i),
      quickbit_index__bit_offset(0, n)
    );

    quickbit_fill(
      index,
      QUICKBIT_INDEX_LEN,
      value == 1,
      quickbit_index__bit_offset(1, i),
      quickbit_index__bit_offset(1, n)
    );
  }

  return 0;
}

int64_t
quickbit_skip_first(quickbit_index_t index, size_t len, bool value, int64_t position) {
  int64_t n = len * 8;

  if (position < 0) position += n;
  if (position < 0) position = 0;
  if (position >= n) return n - 1;

  int64_t i = position / 16384;

  if (i > 127) return position;

  while (i <= 127 && quickbit__get_unchecked(index, quickbit_index__bit_offset(value, i))) {
    i++;
  }

  if (i == 128) return n - 1;

  int64_t k = i * 16384;
  int64_t j = 0;

  if (position > k) j = (position - k) / 128;

  while (j <= 127 && quickbit__get_unchecked(index, quickbit_index__bit_offset(value, i * 128 + j + 128))) {
    j++;
    k += 128;
  }

  if (j == 128 && i != 127) return quickbit_skip_first(index, len, value, (i + 1) * 16384);

  if (k > position) position = k;

  return position < n ? position : n - 1;
}

int64_t
quickbit_skip_last(quickbit_index_t index, size_t len, bool value, int64_t position) {
  int64_t n = len * 8;

  if (position < 0) position += n;
  if (position < 0) return 0;
  if (position >= n) position = n - 1;

  int64_t i = position / 16384;

  if (i > 127) return position;

  while (i >= 0 && quickbit__get_unchecked(index, quickbit_index__bit_offset(value, i))) {
    i--;
  }

  if (i == -1) return 0;

  int64_t k = ((i + 1) * 16384) - 1;
  int64_t j = 127;

  if (position < k) j = 128 - ((k - position) + 127) / 128;

  while (j >= 0 && quickbit__get_unchecked(index, quickbit_index__bit_offset(value, i * 128 + j + 128))) {
    j--;
    k -= 128;
  }

  if (j == -1 && i != 0) return quickbit_skip_last(index, len, value, i * 16384 - 1);

  if (k < position) position = k;

  return position;
}
