/*
WebUSB and WebAssembly RTL-SDR Example

Copyright 2019 Ahmet Inan <inan@aicodix.de>
*/

#pragma once

static inline float sqrt(float a) { return __builtin_sqrtf(a); }
static inline double sqrt(double a) { return __builtin_sqrt(a); }
namespace DSP { using ::sqrt; }

static constexpr int abs(int a) { return a < 0 ? -a : a; }
static inline float abs(float a) { return __builtin_fabsf(a); }
static inline double abs(double a) { return __builtin_fabs(a); }
namespace DSP { using ::abs; }

static constexpr int min(int a, int b) { return a < b ? a : b; }
static inline float min(float a, float b) { return __builtin_fminf(a, b); }
static inline double min(double a, double b) { return __builtin_fmin(a, b); }
namespace DSP { using ::min; }

static constexpr int max(int a, int b) { return a > b ? a : b; }
static inline float max(float a, float b) { return __builtin_fmaxf(a, b); }
static inline double max(double a, double b) { return __builtin_fmax(a, b); }
namespace DSP { using ::max; }

static inline float nearbyint(float a) { return __builtin_nearbyintf(a); }
static inline double nearbyint(double a) { return __builtin_nearbyint(a); }
namespace DSP { using ::nearbyint; }

static inline float copysign(float a, float b) { return __builtin_copysignf(a, b); }
static inline double copysign(double a, double b) { return __builtin_copysign(a, b); }
namespace DSP { using ::copysign; }

#define assert(expr) do {} while (0)

#include <stdint.h>
#include <stddef.h>

namespace std {

// only declared, for movext.hh, so a use in the module fails at compile time
template <typename T>
struct numeric_limits;

template <typename T>
struct equal_to { constexpr bool operator () (const T &a, const T &b) const { return a == b; } };

template <typename T>
struct less { constexpr bool operator () (const T &a, const T &b) const { return a < b; } };

template <typename T>
struct greater { constexpr bool operator () (const T &a, const T &b) const { return a > b; } };

// for osd.hh of the code library
using ::abs;

template <typename T>
constexpr const T &max(const T &a, const T &b) { return a < b ? b : a; }

template <typename T>
void swap(T &a, T &b) { T t = a; a = b; b = t; }

// only declared, for the debugging output in osd.hh, which never runs
struct ostream {
	template <typename T>
	ostream &operator << (const T &) { return *this; }
};
extern ostream cerr;
ostream &endl(ostream &);

}

