#include "BlockEncoder.hpp"
#include <Assets/BlockLayout.hpp>
#include <Assets/TextureMips.hpp>

#include <bc7enc.h>
#include <bc7decomp.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <mutex>
#include <stdexcept>

namespace cosmic::bake {
namespace {
using Tile = std::array<uint8_t,64>;
// Measure error after the decoder restores the original channel order.
uint32_t distortion(const Tile& tile, const uint8_t* bytes) {
    bc7decomp::color_rgba pixels[16];
    if (!bc7decomp::unpack_bc7(bytes,pixels))
        throw std::runtime_error("Internal BC7 encoder produced an invalid block");
    uint32_t error = 0;
    for (unsigned i = 0; i < 16; ++i) {
        for (unsigned c = 0; c < 4; ++c) {
            const int d = int(tile[4*i+c])-pixels[i].m_comps[c];
            error += d*d;
        }
    }
    return error;
}

// Mode 5 can encode any channel on a separate line using two scalar
// selector bits. Try all three rotations on difficult tiles. This helps
// independent X and Y normals and blocks spanning two color gradients.
void tryRotations(const Tile& tile, uint8_t* bytes,
                  const bc7enc_compress_block_params& rotated) {
    auto best = distortion(tile,bytes);
    if (best <= 16*4) return; // RMS at most one code per component.
    for (unsigned component = 0; component < 3; ++component) {
        alignas(16) Tile input = tile;
        for (unsigned i = 0; i < 16; ++i)
            std::swap(input[4*i+component],input[4*i+3]);
        alignas(16) uint8_t candidate[16];
        bc7enc_compress_block(candidate,input.data(),&rotated);
        // Mode 5 has six prefix bits. Bits 6..7 swap the scalar back
        // into its original channel after interpolation on the GPU.
        if (candidate[0] != 0x20)
            throw std::runtime_error("Unexpected BC7 mode or rotation");
        candidate[0] |= uint8_t((component+1)<<6);
        const auto error = distortion(tile,candidate);
        if (error < best) {
            best = error;
            std::memcpy(bytes,candidate,16);
        }
    }
}
} // namespace

BlockEncoder::BlockEncoder(unsigned concurrency) : workers(concurrency) {
    static std::once_flag initialized;
    std::call_once(initialized,bc7enc_compress_block_init);
}

std::vector<uint8_t> BlockEncoder::encode(std::span<const uint8_t> rgba, uint32_t side, bool srgb) {
    if (!std::has_single_bit(side) || rgba.size() != mips::rgbaBytes(side))
        throw std::invalid_argument("BC7 cooker expects a power-of-two square RGBA8 image");
    std::vector<uint8_t> encoded(size_t(bc7::chainBytes(side)));
    bc7enc_compress_block_params options{};
    bc7enc_compress_block_params_init(&options);
    // Normals, roughness and material masks are data, not display colors.
    if (!srgb) bc7enc_compress_block_params_init_linear_weights(&options);
    auto rotated = options;
    bc7enc_compress_block_params_init_linear_weights(&rotated);
    rotated.m_mode_mask = 1u << 5;
    rotated.m_force_alpha = true;
    rotated.m_uber_level = 1;

    size_t cursor = 0;
    std::vector<uint8_t> reduced;
    for (;;) {
        // Spend extra search time on coarse levels shared by large footprints.
        options.m_uber_level = side <= 128 ? BC7ENC_MAX_UBER_LEVEL : 1;
        options.m_mode17_partition_estimation_filterbank = side > 128;
        const uint32_t across = bc7::blocks(side);
        workers.run(across,[&](size_t blockY) {
            alignas(16) Tile tile;
            for (uint32_t blockX = 0; blockX < across; ++blockX) {
                for (uint32_t j = 0; j < 4; ++j) {
                    const auto y = std::min(size_t(side-1),4*blockY+j);
                    const auto* row = rgba.data()+4*(y*side+4*blockX);
                    if (side >= 4) std::memcpy(tile.data()+16*j,row,16);
                    else for (uint32_t i = 0; i < 4; ++i)
                        std::memcpy(tile.data()+16*j+4*i,row+4*std::min(i,side-1),4);
                }
                const auto offset = cursor+16*(blockY*across+blockX);
                bc7enc_compress_block(encoded.data()+offset,tile.data(),&options);
                if (!srgb || side <= 256) tryRotations(tile,encoded.data()+offset,rotated);
            }
        });
        cursor += size_t(bc7::levelBytes(side));
        if (side == 1) break;
        // Reduce uncompressed data. Never resample a lossy encoded level.
        std::vector<uint8_t> next(size_t(mips::rgbaBytes(side/2)));
        mips::reduce(rgba,side,next,side/2,srgb);
        reduced.swap(next);
        rgba = reduced;
        side >>= 1;
    }
    return encoded;
}
} // namespace cosmic::bake
