#pragma once
#include <stdlib.h>
// Hosted proof of concept with a fixed test PRNG seed.
#define LWIP_RAND() ((unsigned)rand())
