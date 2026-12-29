/* Optional IEEE binary16, binary32 and binary64 helpers (-DPINO_NUMERIC). */
#ifndef PINO_NUMERIC_H
#define PINO_NUMERIC_H

#ifdef PINO_NUMERIC
#include "pino_rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Binary16 values travel as raw bits. Conversions round to nearest, ties to
 * even, preserve zero and infinity signs and produce positive quiet NaNs. */
float pino_f16_to_f32(uint16_t h);
double pino_f16_to_f64(uint16_t h);
uint16_t pino_f32_to_f16(float x);
uint16_t pino_f64_to_f16(double x);
uint16_t pino_i64_to_f16(int64_t v);
uint16_t pino_u64_to_f16(uint64_t v);
float pino_u64_to_f32(uint64_t v);
double pino_u64_to_f64(uint64_t v);

/* Decimal buffers are NUL-terminated. Lengths exclude the terminator.
 * Floats use TYPE-20 at source precision. All strings fit inline. */
size_t pino_format_u64_buf(uint64_t v, char buf[32]);
size_t pino_format_f32_buf(float x, char buf[32]);
size_t pino_format_f16_buf(uint16_t h, char buf[32]);
PinoString pino_u64_to_str(uint64_t v);
PinoString pino_f32_to_str(float x);
PinoString pino_f16_to_str(uint16_t h);

/* Truncate toward zero. Nonfinite or out-of-range results leave *out intact. */
bool pino_f64_to_i32_checked(double x, int32_t* out);
bool pino_f64_to_u32_checked(double x, uint32_t* out);
bool pino_f64_to_i64_checked(double x, int64_t* out);
bool pino_f64_to_u64_checked(double x, uint64_t* out);
bool pino_f32_to_i32_checked(float x, int32_t* out);
bool pino_f32_to_u32_checked(float x, uint32_t* out);
bool pino_f32_to_i64_checked(float x, int64_t* out);
bool pino_f32_to_u64_checked(float x, uint64_t* out);
bool pino_f16_to_i32_checked(uint16_t h, int32_t* out);
bool pino_f16_to_u32_checked(uint16_t h, uint32_t* out);
bool pino_f16_to_i64_checked(uint16_t h, int64_t* out);
bool pino_f16_to_u64_checked(uint16_t h, uint64_t* out);

/* The caller checks for a zero divisor. Remainders take the divisor's sign. */
float pino_f32_floordiv(float a, float b);
float pino_f32_rem(float a, float b);

/* Map keys collapse both zero signs and all NaN encodings. */
uint64_t pino_f32_hash_bits(float x);
uint64_t pino_f16_hash_bits(uint16_t h);
bool pino_f32_key_eq(float a, float b);
bool pino_f16_key_eq(uint16_t a, uint16_t b);

#ifdef __cplusplus
}
#endif
#endif /* PINO_NUMERIC */
#endif /* PINO_NUMERIC_H */
