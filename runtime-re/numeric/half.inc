/* Expand finite binary16 values exactly into the binary32 exponent range. */
float pino_f16_to_f32(uint16_t h) {
  uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
  uint32_t fraction = h & 0x3ffu;
  int exponent = (h >> 10) & 31;
  if (exponent == 31) {
    return pino_num_f32(fraction ? 0x7fc00000u : sign | 0x7f800000u);
  }
  if (exponent == 0) {
    if (!fraction) return pino_num_f32(sign);
    exponent = 1;
    while (fraction < 0x400u) {
      fraction <<= 1;
      exponent--;
    }
    fraction -= 0x400u;
  }
  return pino_num_f32(sign | ((uint32_t)(exponent + 112) << 23) | (fraction << 13));
}

double pino_f16_to_f64(uint16_t h) {
  if ((h & 0x7fffu) > 0x7c00u) return pino_num_f64(0x7ff8000000000000ULL);
  return (double)pino_f16_to_f32(h);
}

/* Source subnormals and zeros lie below the binary16 rounding threshold. */
uint16_t pino_f32_to_f16(float x) {
  uint32_t bits = pino_num_f32_bits(x);
  uint16_t sign = (uint16_t)((bits >> 16) & 0x8000u);
  uint32_t fraction = bits & 0x7fffffu;
  int exponent = (int)((bits >> 23) & 0xffu);
  if (exponent == 255) return fraction ? 0x7e00u : (uint16_t)(sign | 0x7c00u);
  if (!exponent) return sign;
  return (uint16_t)(sign | pino_num_pack(fraction | (1u << 23), 23, exponent - 127, 10, 15));
}

uint16_t pino_f64_to_f16(double x) {
  uint64_t bits = pino_num_f64_bits(x);
  uint16_t sign = (uint16_t)((bits >> 48) & 0x8000u);
  uint64_t fraction = bits & 0xfffffffffffffULL;
  int exponent = (int)((bits >> 52) & 0x7ffu);
  if (exponent == 2047) return fraction ? 0x7e00u : (uint16_t)(sign | 0x7c00u);
  if (!exponent) return sign;
  return (uint16_t)(sign | pino_num_pack(fraction | (1ULL << 52), 52, exponent - 1023, 10, 15));
}

uint64_t pino_f16_hash_bits(uint16_t h) {
  uint16_t magnitude = h & 0x7fffu;
  if (magnitude == 0) return 0;
  return magnitude > 0x7c00u ? 0x7e00u : h;
}

bool pino_f16_key_eq(uint16_t a, uint16_t b) {
  return pino_f16_hash_bits(a) == pino_f16_hash_bits(b);
}
