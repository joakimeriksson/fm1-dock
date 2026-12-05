/* SPDX-License-Identifier: GPL-3.0-only */
/* The engine's transcendental functions, single precision, no libm: the FM-1 has an FPU for float + - * /
 * (with -mcpu=r3 -mfprev1) but no math library, and the host must compute the same bits. Every function
 * here is plain float arithmetic (build with -ffp-contract=off on both sides: no fused multiply-add).
 * Accuracy, relative: exp2 ~2e-7, log2 ~2e-7, sin ~1e-7 absolute, tanh ~3e-7. */
#ifndef VA_MATH_H
#define VA_MATH_H
#include <stdint.h>

#define VA_PI 3.14159265358979f
#define VA_TAU 6.28318530717959f
#define VA_LOG2E 1.44269504088896f
#define VA_LN2 0.693147180559945f

typedef union { float f; uint32_t u; int32_t i; } va_fu;

static inline float va_floor(float x)
{
    if (x >= 8388608.0f || x <= -8388608.0f) return x;
    int32_t i = (int32_t)x;
    float fi = (float)i;
    return fi > x ? fi - 1.0f : fi;
}
static inline float va_round(float x) { return va_floor(x + 0.5f); }     /* Math.round: half up */
static inline float va_abs(float x) { return x < 0.0f ? -x : x; }
static inline float va_min(float a, float b) { return a < b ? a : b; }
static inline float va_max(float a, float b) { return a > b ? a : b; }
static inline float va_clamp(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float va_sign(float x) { return x > 0.0f ? 1.0f : x < 0.0f ? -1.0f : 0.0f; }

/* 2^x: x = n + f, |f| <= 1/2, 2^f by its Taylor series to f^7 (error < 1e-8) */
static inline float va_exp2(float x)
{
    if (x < -126.0f) return 0.0f;
    if (x > 127.0f) x = 127.0f;
    float n = va_floor(x + 0.5f), f = (x - n) * VA_LN2;
    float p = 1.0f + f * (1.0f + f * (0.5f + f * (0.166666667f + f * (0.0416666667f + f * (0.00833333333f
                    + f * (0.00138888889f + f * 0.000198412698f))))));
    va_fu s;
    s.i = ((int32_t)n + 127) << 23;
    return p * s.f;
}
static inline float va_exp(float x) { return va_exp2(x * VA_LOG2E); }

/* log2(x), x > 0: x = m 2^e with m in [sqrt 1/2, sqrt 2); log2 m = 2/ln2 atanh((m-1)/(m+1)) */
static inline float va_log2(float x)
{
    va_fu v;
    if (x <= 0.0f) return -126.0f;
    v.f = x;
    int32_t e = (int32_t)((v.u >> 23) & 255u) - 127;
    v.u = (v.u & 0x007FFFFFu) | 0x3F800000u;          /* m in [1, 2) */
    if (v.f > 1.41421356f) { v.f *= 0.5f; e++; }
    float s = (v.f - 1.0f) / (v.f + 1.0f), s2 = s * s;
    float t = s * (2.0f + s2 * (0.666666667f + s2 * (0.4f + s2 * (0.285714286f + s2 * 0.222222222f))));
    return (float)e + t * VA_LOG2E;
}
static inline float va_pow(float a, float b) { return a <= 0.0f ? 0.0f : va_exp2(b * va_log2(a)); }

/* sin: reduce to [-pi, pi], fold to [-pi/2, pi/2], Taylor to x^11 */
static inline float va_sin(float x)
{
    x -= VA_TAU * va_floor(x * (1.0f / VA_TAU) + 0.5f);
    if (x > 1.57079633f) x = VA_PI - x;
    else if (x < -1.57079633f) x = -VA_PI - x;
    float x2 = x * x;
    return x * (1.0f + x2 * (-0.166666667f + x2 * (0.00833333333f + x2 * (-0.000198412698f
              + x2 * (2.75573192e-6f + x2 * -2.50521084e-8f)))));
}
static inline float va_cos(float x) { return va_sin(x + 1.57079633f); }
static inline float va_tan(float x) { return va_sin(x) / va_cos(x); }

/* tanh: Lambert's continued fraction to 8 terms as one rational in x^2 (one division), clamped at 6.25: |error| <
 * 7e-6; below |x| 0.5 (the common case in the ladder) its odd series to x^11, < 5e-7. The rational is a call of its
 * own so the compiler cannot if-convert it into the common path (pi32v2 would compute both). */
__attribute__((noinline)) static float va_tanh_big(float x)
{
    if (x > 6.25f) x = 6.25f;
    else if (x < -6.25f) x = -6.25f;
    float y = x * x;
    float n = 1.0f + y * (1.372549020e-01f + y * (3.921568627e-03f + y * (2.872944049e-05f + y * 2.901963686e-08f)));
    float d = 1.0f + y * (4.705882353e-01f + y * (2.745098039e-02f + y * (4.022121669e-04f + y * 1.305883659e-06f)));
    float r = x * n / d;
    return r > 1.0f ? 1.0f : r < -1.0f ? -1.0f : r;
}
static inline float va_tanh(float x)
{
    if (__builtin_expect(x < 0.5f && x > -0.5f, 1)) {
        float y = x * x;
        return x * (1.0f + y * (-0.333333333f + y * (0.133333333f + y * (-0.0539682540f + y * (0.0218694885f
                    + y * -0.00886323552f)))));
    }
    return va_tanh_big(x);
}
#endif
