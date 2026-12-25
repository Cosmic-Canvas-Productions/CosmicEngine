#include "TextureJpeg.h"

#include <limits.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

#define JPEG_INTERNALS
#include <jpeglib.h>
#include <jmemsys.h>

// Use the same allocation accounting and failure path for the decoder
// and its coefficient buffers as for the final texture. No backing files.
void* jpeg_get_small(j_common_ptr c, size_t bytes) { return cosmic_jpeg_allocate(bytes); }
void* jpeg_get_large(j_common_ptr c, size_t bytes) { return cosmic_jpeg_allocate(bytes); }
void jpeg_free_small(j_common_ptr c, void* p, size_t bytes) { cosmic_jpeg_release(p); }
void jpeg_free_large(j_common_ptr c, void* p, size_t bytes) { cosmic_jpeg_release(p); }
long jpeg_mem_init(j_common_ptr c) { return 0; }
void jpeg_mem_term(j_common_ptr c) {}
size_t jpeg_mem_available(j_common_ptr c, size_t minBytes, size_t maxBytes, size_t used) {
    return maxBytes;
}
void jpeg_open_backing_store(j_common_ptr c, backing_store_ptr store, long bytes) {
    ERREXIT(c,JERR_NO_BACKING_STORE);
}

typedef struct {
    struct jpeg_decompress_struct image;
    struct jpeg_error_mgr errors;
    struct jpeg_progress_mgr progress;
    const void* stop;
    jmp_buf failed;
} Reader;

static void fail(j_common_ptr c) {
    longjmp(((Reader*)c)->failed,1);
}

static void message(j_common_ptr c, int level) {
    if (level>=0) return;
    // Do not turn a synthesized EOI, damaged scan or invented pixels into
    // a successful import. Metadata revision notices do not affect scans.
    switch (c->err->msg_code) {
        case JWRN_JFIF_MAJOR:
        case JWRN_BOGUS_ICC:
        case JWRN_EXTRANEOUS_DATA:
            return;
        default: fail(c);
    }
}

static void progress(j_common_ptr c) {
    if (cosmic_jpeg_stopped(((Reader*)c)->stop)) fail(c);
}

static uint32_t clamp_sample(int64_t v, uint32_t highest) {
    return v<0 ? 0u : (v>highest ? highest : (uint32_t)v);
}

static uint32_t sample(const void* row, size_t i, int bits) {
    return bits<=8 ? ((const JSAMPLE*)row)[i] :
           bits<=12 ? (uint32_t)((const J12SAMPLE*)row)[i] :
                      ((const J16SAMPLE*)row)[i];
}

// The decoder writes an interleaved row into the final buffer. Walk
// backwards so an expanding channel or sample never overwrites its input.
static int expand_row(const struct jpeg_decompress_struct* image, void* row) {
    const int bits=image->data_precision;
    const uint32_t highest=(1u<<bits)-1;
    const int wide=bits!=8;
    const uint32_t full=wide ? UINT16_MAX : UINT8_MAX;
    // libjpeg injects full alpha for its 8-, 12- or 16-bit decoder.
    // Only the encoded components must fit the file's precision.
    const int components=image->out_color_space==JCS_EXT_RGBA ? 3 : image->output_components;
    for (size_t pixel=image->output_width;pixel-- > 0;) {
        uint32_t v[4]={0};
        for (int i=0;i<components;i++) {
            v[i]=sample(row,pixel*image->output_components+i,bits);
            if (v[i]>highest) return 0;
        }
        if (image->out_color_space==JCS_GRAYSCALE)
            v[1]=v[2]=v[0];
        // Keep the chroma fractions and the black component through to
        // the destination format. Rounding first to source precision can
        // discard most of the color in a low-bit-depth lossless JPEG.
        uint32_t range=highest;
        if (image->out_color_space==JCS_YCbCr || image->out_color_space==JCS_YCCK) {
            // Use libjpeg's full-range YCbCr coefficients in 16.16 form.
            const int64_t y=v[0], cb=(int64_t)v[1]-(1u<<(bits-1)), cr=(int64_t)v[2]-(1u<<(bits-1));
            const int64_t rgb[]={y*65536+91881*cr, y*65536-22554*cb-46802*cr, y*65536+116130*cb};
            range=highest<<16;
            for (int i=0;i<3;i++) {
                v[i]=clamp_sample(rgb[i],range);
                if (image->out_color_space==JCS_YCCK) v[i]=range-v[i];
            }
        }
        uint64_t scale=full, divisor=range;
        if (image->out_color_space==JCS_CMYK || image->out_color_space==JCS_YCCK) {
            if (!image->saw_Adobe_marker) {
                for (int i=0;i<3;i++) v[i]=range-v[i];
                v[3]=highest-v[3];
            }
            scale*=v[3];
            divisor*=highest;
        }
        // Even the largest YCCK product fits in 64 bits including rounding:
        // (65535 << 16) * 65535 * (65535 + 1/2).
        for (int i=0;i<3;i++) v[i]=(uint32_t)((v[i]*scale+divisor/2)/divisor);
        v[3]=full;
        for (int i=0;i<4;i++) {
            if (wide) ((uint16_t*)row)[pixel*4+i]=(uint16_t)v[i];
            else ((uint8_t*)row)[pixel*4+i]=(uint8_t)v[i];
        }
    }
    return 1;
}

static int read_image(Reader* reader, const uint8_t* source, size_t size, CosmicJpegInfo* info,
                      void* rgba, size_t bytes) {
    struct jpeg_decompress_struct* image=&reader->image;
    if (setjmp(reader->failed)) return 0;
    image->err=jpeg_std_error(&reader->errors);
    reader->errors.error_exit=fail;
    reader->errors.emit_message=message;
    jpeg_create_decompress(image);
    reader->progress.progress_monitor=progress;
    image->progress=&reader->progress;
    jpeg_mem_src(image,source,(unsigned long)size);
    if (jpeg_read_header(image,TRUE)!=JPEG_HEADER_OK) return 0;
    const int bits=image->data_precision;
    if (bits<2 || bits>16 || !image->image_width || !image->image_height) return 0;
    switch (image->jpeg_color_space) {
        case JCS_GRAYSCALE:
        case JCS_CMYK:
            image->out_color_space=image->jpeg_color_space;
            break;
        case JCS_YCCK:
            image->out_color_space=JCS_YCCK;
            break;
        case JCS_YCbCr:
            // Lossless mode requires raw YCbCr. For 12-bit DCT images
            // also preserve chroma fractions until we produce RGBA16.
            image->out_color_space=image->master->lossless || bits!=8 ? JCS_YCbCr : JCS_EXT_RGBA;
            break;
        case JCS_RGB:
            image->out_color_space=JCS_EXT_RGBA;
            break;
        default: return 0;
    }
    if (!rgba) {
        info->width=image->image_width;
        info->height=image->image_height;
        info->precision=(uint32_t)bits;
        return 1;
    }
    const size_t stride=(size_t)image->image_width*(bits==8 ? 4 : 8);
    if (image->image_width!=info->width || image->image_height!=info->height ||
        (uint32_t)bits!=info->precision || (uint64_t)stride*image->image_height!=bytes) return 0;
    if (!jpeg_start_decompress(image) || image->output_width!=info->width ||
        image->output_height!=info->height || image->output_components<1 || image->output_components>4)
        return 0;
    while (image->output_scanline<image->output_height) {
        void* row=(uint8_t*)rgba+stride*image->output_scanline;
        if (bits<=8) {
            JSAMPROW scan=row;
            if (jpeg_read_scanlines(image,&scan,1)!=1) return 0;
        } else if (bits<=12) {
            J12SAMPROW scan=row;
            if (jpeg12_read_scanlines(image,&scan,1)!=1) return 0;
        } else {
            J16SAMPROW scan=row;
            if (jpeg16_read_scanlines(image,&scan,1)!=1) return 0;
        }
        if ((bits!=8 || image->out_color_space!=JCS_EXT_RGBA) && !expand_row(image,row)) return 0;
    }
    return jpeg_finish_decompress(image);
}

int cosmic_jpeg_read(const uint8_t* source, size_t size, CosmicJpegInfo* info,
                     void* rgba, size_t bytes, const void* stop) {
    if (!source || !size || size>ULONG_MAX || !info || cosmic_jpeg_stopped(stop)) return 0;
    // Keep decompressor state outside the function containing setjmp.
    // No C++ frame or destructor lies between the codec and its handler.
    Reader reader={0};
    reader.stop=stop;
    int success=read_image(&reader,source,size,info,rgba,bytes);
    jpeg_destroy_decompress(&reader.image);
    return success;
}
