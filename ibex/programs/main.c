// The three test programs. run.py computes the same results in Python.
#include <stdint.h>

#define OUTPUT (*(volatile uint32_t *)0x20000000)

static uint32_t next(uint32_t *x) { return *x = *x * 1664525u + 1013904223u; }

#if defined(CRC)
int main(void) {  // CRC-32 of 64 bytes, one bit at a time
  uint32_t x = 1, buf[16], crc = 0xffffffffu;
  for (int i = 0; i < 16; i++) buf[i] = next(&x);
  const uint8_t *p = (const uint8_t *)buf;
  for (int i = 0; i < 64; i++) {
    crc ^= p[i];
    for (int k = 0; k < 8; k++) crc = crc & 1 ? crc >> 1 ^ 0xedb88320u : crc >> 1;
    if (i % 16 == 15) OUTPUT = ~crc;
  }
  return 0;
}
#elif defined(MATRIX)
#define N 6
int main(void) {  // product of two matrices
  uint32_t x = 2, a[N][N], b[N][N];
  for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) { a[i][j] = next(&x) >> 16; b[i][j] = next(&x) >> 16; }
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++) {
      uint32_t s = 0;
      for (int k = 0; k < N; k++) s += a[i][k] * b[k][j];
      OUTPUT = s;
    }
  return 0;
}
#elif defined(SORT)
#define N 24
int main(void) {  // remainders of divisions, sorted by insertion
  uint32_t x = 3, v[N];
  for (int i = 0; i < N; i++) {
    uint32_t e = next(&x) % 1000003u;
    int k = i;
    for (; k && v[k - 1] > e; k--) v[k] = v[k - 1];
    v[k] = e;
  }
  for (int i = 0; i < N; i++) OUTPUT = v[i];
  return 0;
}
#endif
