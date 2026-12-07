/* math.h - Kucuk matematik kutuphanesi (double).
 * Cekirdek gorev degisiminde FPU/SSE yazmaclarini sakladigi icin programlar
 * kayan noktali sayilari guvenle kullanabilir. */
#pragma once

#define M_PI 3.14159265358979323846

static inline double fabs(double x)  { return __builtin_fabs(x); }
static inline double sqrt(double x)  { return __builtin_sqrt(x); }      /* tek komut: sqrtsd */
static inline double floor(double x) {
    if (x >= 9.2e18 || x <= -9.2e18) return x;
    double t = (double)(long long)x;
    return t > x ? t - 1 : t;
}
static inline double ceil(double x)  { return -floor(-x); }
static inline double fmod(double x, double y) { return x - y * (double)(long long)(x / y); }

/* sin: [-pi, pi] araligina indir, sonra Taylor serisi (12 terim yeterli). */
static inline double sin(double x) {
    x = fmod(x, 2 * M_PI);
    if (x > M_PI) x -= 2 * M_PI; else if (x < -M_PI) x += 2 * M_PI;
    double term = x, sum = x, x2 = x * x;
    for (int i = 1; i < 12; i++) { term *= -x2 / ((2 * i) * (2 * i + 1)); sum += term; }
    return sum;
}
static inline double cos(double x) { return sin(x + M_PI / 2); }
