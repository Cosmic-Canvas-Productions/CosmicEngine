// The upstream decoder uses ordinary C allocation internally. Include
// its allocator implementation here to keep its overflow checks intact.
#include <stdlib.h>
#include "ImageMemory.h"

#define malloc cosmic_image_allocate
#define calloc cosmic_image_zeros
#define free cosmic_image_free
#include <src/utils/utils.c>
