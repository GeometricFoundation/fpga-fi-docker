// The test programs with a twin path. Two paths take turns on one processor,
// stage by stage. They share no data and never look at each other: each has its
// own inputs, results and stage counter, and the twin uses other algorithms and
// keeps its data inverted. Both report every value they produce to the system
// outside, the twin inverted and through ports of its own. The system compares
// them; only if they agree do results leave and is the memory backed up.
#include <stdint.h>

#define FIRST ((volatile uint32_t *)0x20000100)  // 0 to 63 are outputs, from STATE on only compared
#define TWIN ((volatile uint32_t *)0x20000800)
#define STATE 64
#define FIRST_STAGE (*(volatile uint32_t *)0x20000010)  // end of a stage
#define TWIN_STAGE (*(volatile uint32_t *)0x20000014)
#define ALONE __attribute__((noinline, noclone)) static

// Both generate the same input numbers, the twin without the multiplier.
static uint32_t next(uint32_t *x) { return *x = *x * 1664525u + 1013904223u; }
static uint32_t twin_next(uint32_t *x) {
  uint32_t v = *x, s = v;
  for (uint32_t m = 1664525u >> 1; m; m >>= 1) { v += v; if (m & 1) s += v; }
  return *x = s - ~1013904223u - 1;
}
static volatile uint32_t done, twin_done;  // stages completed; the twin counts down from ~0

#if defined(CRC)
#define STAGES 5
static volatile uint32_t buf[16], crc;
ALONE void first(void) {
  uint32_t step = done;
  if (step == 0) {
    uint32_t x = 1;
    for (int i = 0; i < 16; i++) { uint32_t v = next(&x); buf[i] = v; FIRST[STATE + i] = v; }
    crc = 0xffffffffu;
  } else {  // bit by bit
    uint32_t c = crc;
    const volatile uint8_t *p = (const volatile uint8_t *)buf + 16 * (step - 1);
    for (int i = 0; i < 16; i++) {
      c ^= p[i];
      for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1;
    }
    crc = c;
    FIRST[step - 1] = ~c;
  }
  done = step + 1;
  FIRST_STAGE = step + 1;
}
static volatile uint32_t twin_buf[16], twin_crc;
static const uint32_t table[16] = {
  0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
  0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
ALONE void twin(void) {
  uint32_t left = ~twin_done;  // 0xffffffff at first, one less after each stage
  if (left == 0xffffffffu) {
    uint32_t x = 1;
    for (int i = 0; i < 16; i++) { uint32_t v = ~twin_next(&x); twin_buf[i] = v; TWIN[STATE + i] = v; }
    twin_crc = 0;
  } else {  // four bits at a time, from a table
    uint32_t d = ~twin_crc, at = 4 * (0xfffffffeu - left);
    for (int i = 0; i < 4; i++) {
      uint32_t w = ~twin_buf[at + i];
      for (int k = 0; k < 8; k++, w >>= 4) d = d >> 4 ^ table[(d ^ w) & 15];
    }
    twin_crc = ~d;
    TWIN[at / 4] = d;
  }
  twin_done = ~(left - 1);
  TWIN_STAGE = left - 1;
}
#elif defined(MATRIX)
#define STAGES 7
#define N 6
static volatile uint32_t a[N][N], b[N][N];
ALONE void first(void) {
  uint32_t step = done;
  if (step == 0) {
    uint32_t x = 2;
    for (int i = 0; i < N; i++)
      for (int j = 0; j < N; j++) {
        uint32_t v = next(&x) >> 16; a[i][j] = v; FIRST[STATE + i * N + j] = v;
        v = next(&x) >> 16; b[i][j] = v; FIRST[STATE + N * N + i * N + j] = v;
      }
  } else {
    for (int j = 0; j < N; j++) {
      uint32_t s = 0;
      for (int k = 0; k < N; k++) s += a[step - 1][k] * b[k][j];
      FIRST[(step - 1) * N + j] = s;
    }
  }
  done = step + 1;
  FIRST_STAGE = step + 1;
}
static volatile uint32_t twin_a[N * N], twin_b[N * N];
ALONE void twin(void) {
  uint32_t left = ~twin_done;
  if (left == 0xffffffffu) {
    uint32_t x = 2;
    for (int i = 0; i < N * N; i++) {
      uint32_t v = ~(twin_next(&x) >> 16); twin_a[i] = v; TWIN[STATE + i] = v;
      v = ~(twin_next(&x) >> 16); twin_b[i] = v; TWIN[STATE + N * N + i] = v;
    }
  } else {  // backwards, one byte of the factor at a time
    uint32_t row = N * (0xfffffffeu - left);
    for (int j = N; j--;) {
      uint32_t t = 0;
      for (int k = N; k--;) {
        uint32_t f = ~twin_a[row + k], g = ~twin_b[N * k + j];
        t += (f & 255) * g + ((f >> 8) * g << 8);
      }
      TWIN[row + j] = ~t;
    }
  }
  twin_done = ~(left - 1);
  TWIN_STAGE = left - 1;
}
#elif defined(SORT)
#define STAGES 3
#define N 24
static volatile uint32_t in[N], v[N];
ALONE void first(void) {
  uint32_t step = done;
  if (step == 0) {
    uint32_t x = 3;
    for (int i = 0; i < N; i++) { uint32_t e = next(&x) % 1000003u; in[i] = e; FIRST[STATE + i] = e; }
  } else if (step == 1) {  // insertion
    for (int i = 0; i < N; i++) {
      uint32_t e = in[i];
      int k = i;
      for (; k && v[k - 1] > e; k--) v[k] = v[k - 1];
      v[k] = e;
    }
    for (int i = 0; i < N; i++) FIRST[STATE + i] = v[i];
  } else {
    for (int i = 0; i < N; i++) FIRST[i] = v[i];
  }
  done = step + 1;
  FIRST_STAGE = step + 1;
}
static volatile uint32_t twin_in[N], twin_v[N];
ALONE void twin(void) {
  uint32_t left = ~twin_done;
  if (left == 0xffffffffu) {
    uint32_t x = 3;
    for (int i = 0; i < N; i++) {
      uint32_t r = twin_next(&x);
      for (uint32_t m = 1000003u << 12; m >= 1000003u; m >>= 1) if (r >= m) r -= m;
      twin_in[i] = ~r; TWIN[STATE + i] = ~r;
    }
  } else if (left == 0xfffffffeu) {  // the place of each number is the count of those before it
    for (int i = 0; i < N; i++) {
      uint32_t e = twin_in[i], place = 0;
      for (int k = 0; k < N; k++) place += twin_in[k] > e || (twin_in[k] == e && k < i);
      twin_v[place] = e;
    }
    for (int i = N; i--;) TWIN[STATE + i] = twin_v[i];
  } else {
    for (int i = N; i--;) TWIN[i] = twin_v[i];
  }
  twin_done = ~(left - 1);
  TWIN_STAGE = left - 1;
}
#endif

int main(void) {
  while (done < STAGES || twin_done < STAGES)  // whose turn it is, also after a reset
    if (done == twin_done) first(); else twin();
  return 0;
}
