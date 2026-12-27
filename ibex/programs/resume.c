// The test programs with checkpoints, for the recovery campaigns. After a
// restart with the memory kept, each goes on from the last completed step.
// A step never changes its own inputs, so it can safely run twice. "done" is 0
// at power-up because the simulated memory starts cleared.
#include <stdint.h>

#define OUTPUT ((volatile uint32_t *)0x20000100)

static volatile uint32_t done;
static uint32_t next(uint32_t *x) { return *x = *x * 1664525u + 1013904223u; }

#if defined(CRC)
static volatile uint32_t buf[16], crc[5];
int main(void) {
  uint32_t step = done;
  if (step == 0) {
    uint32_t x = 1;
    for (int i = 0; i < 16; i++) buf[i] = next(&x);
    crc[0] = 0xffffffffu;
    done = step = 1;
  }
  for (; step <= 4; done = ++step) {
    uint32_t c = crc[step - 1];
    const volatile uint8_t *p = (const volatile uint8_t *)buf + 16 * (step - 1);
    for (int i = 0; i < 16; i++) {
      c ^= p[i];
      for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1;
    }
    crc[step] = c;
    OUTPUT[step - 1] = ~c;
  }
  return 0;
}
#elif defined(MATRIX)
#define N 6
static volatile uint32_t a[N][N], b[N][N];
int main(void) {
  uint32_t step = done;
  if (step == 0) {
    uint32_t x = 2;
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) { a[i][j] = next(&x) >> 16; b[i][j] = next(&x) >> 16; }
    done = step = 1;
  }
  for (; step <= N; done = ++step)
    for (int j = 0; j < N; j++) {
      uint32_t s = 0;
      for (int k = 0; k < N; k++) s += a[step - 1][k] * b[k][j];
      OUTPUT[(step - 1) * N + j] = s;
    }
  return 0;
}
#elif defined(SORT)
#define N 24
static volatile uint32_t in[N], v[N];
int main(void) {
  uint32_t step = done;
  if (step == 0) {
    uint32_t x = 3;
    for (int i = 0; i < N; i++) in[i] = next(&x) % 1000003u;
    done = step = 1;
  }
  if (step == 1) {
    for (int i = 0; i < N; i++) {
      uint32_t e = in[i];
      int k = i;
      for (; k && v[k - 1] > e; k--) v[k] = v[k - 1];
      v[k] = e;
    }
    done = step = 2;
  }
  for (int i = 0; i < N; i++) OUTPUT[i] = v[i];
  return 0;
}
#endif
