// The test programs with a twin path. Two paths take turns on one processor or two,
// stage by stage. They share no data and never look at each other: each has its
// own inputs, results and stage counter, and the twin uses other algorithms and
// keeps its data inverted. Both report every value they produce to the system
// outside, the twin inverted and through ports of its own. The system compares
// them; only if they agree do results leave and is the memory backed up. The
// first stage stores the inputs and sends back what the memory then holds.
#include <stdint.h>

#define FIRST ((volatile uint32_t *)0x20000100)  // 0 to 63 are outputs, from STATE on only compared
#define TWIN ((volatile uint32_t *)0x20000800)
#define STATE 64
#define INPUT ((const volatile uint32_t *)0x20001000)  // each path has its own; the twin's are inverted
#define TWIN_INPUT ((const volatile uint32_t *)0x20001400)
#define FIRST_STAGE (*(volatile uint32_t *)0x20000010)  // end of a stage
#define TWIN_STAGE (*(volatile uint32_t *)0x20000014)
#define TURN (*(const volatile uint32_t *)0x20000018)
// Both paths go round the same values. The twin goes round them like a point on a circle that
// starts half a turn ahead, so that the two are never at work on the same value: a flip of
// the same bit in both processors would give both the same wrong value.
#define ROUND(i, n, start) for (int i = (start), left_ = (n); left_--; i = i == (n) - 1 ? 0 : i + 1)
// Compiled twice, once for each path, with separate sets of registers (see programs.py): the same bit of the
// same register then never means the same thing to both.
#define ALONE __attribute__((noinline, noclone, unused))
#ifdef TWIN_PART
#define FIRST_ONLY static
#define TWIN_ONLY
#else
#define FIRST_ONLY
#define TWIN_ONLY static
#define twin twin_of_the_other_part
#endif

#ifdef TWIN_PART
extern
#endif
volatile uint32_t done, twin_done;  // stages completed; the twin counts down from ~0

#if defined(CRC)
#define STAGES 5
static volatile uint32_t buf[16], crc;
ALONE FIRST_ONLY void first(void) {
  uint32_t step = done;
  if (step == 0) {
    for (int i = 0; i < 16; i++) buf[i] = INPUT[i];
    for (int i = 0; i < 16; i++) FIRST[STATE + i] = buf[i];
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
ALONE TWIN_ONLY void twin(void) {
  uint32_t left = ~twin_done;  // 0xffffffff at first, one less after each stage
  if (left == 0xffffffffu) {
    ROUND(i, 16, 8) twin_buf[i] = TWIN_INPUT[i];
    ROUND(i, 16, 8) TWIN[STATE + i] = twin_buf[i];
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
ALONE FIRST_ONLY void first(void) {
  uint32_t step = done;
  if (step == 0) {
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) a[i][j] = INPUT[i * N + j];
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) b[i][j] = INPUT[N * N + i * N + j];
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) FIRST[STATE + i * N + j] = a[i][j];
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) FIRST[STATE + N * N + i * N + j] = b[i][j];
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
ALONE TWIN_ONLY void twin(void) {
  uint32_t left = ~twin_done;
  if (left == 0xffffffffu) {
    ROUND(i, N * N, N * N / 2) twin_a[i] = TWIN_INPUT[i];
    ROUND(i, N * N, N * N / 2) twin_b[i] = TWIN_INPUT[N * N + i];
    ROUND(i, N * N, N * N / 2) TWIN[STATE + i] = twin_a[i];
    ROUND(i, N * N, N * N / 2) TWIN[STATE + N * N + i] = twin_b[i];
  } else {  // one byte of the factor at a time
    uint32_t row = N * (0xfffffffeu - left);
    ROUND(j, N, N / 2) {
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
ALONE FIRST_ONLY void first(void) {
  uint32_t step = done;
  if (step == 0) {
    for (int i = 0; i < N; i++) in[i] = INPUT[i];
    for (int i = 0; i < N; i++) FIRST[STATE + i] = in[i];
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
ALONE TWIN_ONLY void twin(void) {
  uint32_t left = ~twin_done;
  if (left == 0xffffffffu) {
    ROUND(i, N, N / 2) twin_in[i] = TWIN_INPUT[i];
    ROUND(i, N, N / 2) TWIN[STATE + i] = twin_in[i];
  } else if (left == 0xfffffffeu) {  // the place of each number is the count of those before it
    ROUND(i, N, N - 1) {  // slower than the first path: one step ahead of its start, then always behind it
      uint32_t e = twin_in[i], place = 0;
      for (int k = 0; k < N; k++) place += twin_in[k] > e || (twin_in[k] == e && k < i);
      twin_v[place] = e;
    }
    ROUND(i, N, N / 2) TWIN[STATE + i] = twin_v[i];
  } else {
    ROUND(i, N, N / 2) TWIN[i] = twin_v[i];
  }
  twin_done = ~(left - 1);
  TWIN_STAGE = left - 1;
}
#endif

#ifndef TWIN_PART
#undef twin
void twin(void);
int main(void) {
  uint32_t turn = TURN;  // with two processors, each with a memory of its own, the system says who runs what
  if (turn == 1 && done < STAGES) first();
  if (turn == 2) twin();
  if (turn == 0)
    while (done < STAGES || twin_done < STAGES)  // whose turn it is, also after a reset
      if (done == twin_done) first(); else twin();
  return 0;
}
#endif
