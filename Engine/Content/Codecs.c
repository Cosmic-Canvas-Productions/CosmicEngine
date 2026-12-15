// The engine supplies all buffers. Use the same bounds-checked number
// conversions even when a game has changed its own C locale.
extern int cosmic_gltf_int(const char*);
extern long long cosmic_gltf_size(const char*);
extern float cosmic_gltf_float(const char*);
#define CGLTF_ATOI(s) cosmic_gltf_int(s)
#define CGLTF_ATOLL(s) cosmic_gltf_size(s)
#define CGLTF_ATOF(s) cosmic_gltf_float(s)
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
