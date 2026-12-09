#include "ui_cover.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <jpeglib.h>
#include <png.h>

enum { MAX_EDGE = 8192, MAX_PIXELS = 32 * 1024 * 1024 };

typedef struct {
    lv_image_dsc_t *image;
    uint8_t *row;
    unsigned extent;
    lv_color_t background;
} thumbnail_t;

static bool valid_size(unsigned width, unsigned height)
{
    return width && height && width <= MAX_EDGE && height <= MAX_EDGE &&
           width * height <= MAX_PIXELS;
}

static bool allocate_thumbnail(thumbnail_t *thumb, unsigned width, unsigned height, unsigned channels)
{
    unsigned longest = LV_MAX(width, height);
    unsigned extent = LV_MIN(longest, thumb->extent);
    unsigned w = LV_MAX(1u, width * extent / longest);
    unsigned h = LV_MAX(1u, height * extent / longest);
    lv_image_dsc_t *image = thumb->image;
    image->header = (lv_image_header_t){.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                                        .w = w, .h = h, .stride = w * 2};
    image->data_size = w * h * 2;
    image->data = malloc(image->data_size);
    thumb->row = malloc(width * channels);
    return image->data && thumb->row;
}

static uint16_t rgb565(unsigned r, unsigned g, unsigned b)
{
    return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
}

static unsigned source_pixel(unsigned pixel, unsigned source, unsigned dest)
{
    return ((2 * pixel + 1) * source) / (2 * dest);
}

typedef struct {
    struct jpeg_error_mgr errors;
    jmp_buf failure;
} jpeg_errors_t;

static void jpeg_failed(j_common_ptr jpeg)
{
    jpeg_errors_t *errors = (jpeg_errors_t *)jpeg->err;
    longjmp(errors->failure, 1);
}

static long jpeg_memory_budget(void)
{
    /* 渐进 JPEG 会保留整张图的 DCT 系数，即使只请求 1/8 尺寸。 */
    const long mib = 1024 * 1024;
    long pages = sysconf(_SC_AVPHYS_PAGES), page_size = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || page_size <= 0) return 8 * mib;
    int64_t available = (int64_t)pages * page_size;
    return (long)LV_CLAMP(mib, available - 12 * mib, 48 * mib);
}

static bool jpeg_thumbnail(thumbnail_t *thumb, FILE *file,
                           struct jpeg_decompress_struct *jpeg, jpeg_errors_t *errors)
{
    jpeg->err = jpeg_std_error(&errors->errors);
    errors->errors.error_exit = jpeg_failed;
    if (setjmp(errors->failure)) return false;
    jpeg_create_decompress(jpeg);
    jpeg->mem->max_memory_to_use = jpeg_memory_budget();
    jpeg_stdio_src(jpeg, file);
    if (jpeg_read_header(jpeg, TRUE) != JPEG_HEADER_OK ||
        !valid_size(jpeg->image_width, jpeg->image_height)) return false;
    unsigned longest = LV_MAX(jpeg->image_width, jpeg->image_height);
    jpeg->scale_num = jpeg->scale_denom = 1;
    for (unsigned div = 2; div <= 8 && longest / div >= thumb->extent; div *= 2)
        jpeg->scale_denom = div;
    jpeg->out_color_space = JCS_RGB;
    if (!jpeg_start_decompress(jpeg) || jpeg->output_components != 3 ||
        !allocate_thumbnail(thumb, jpeg->output_width, jpeg->output_height, 3)) return false;
    const lv_image_header_t *out = &thumb->image->header;
    uint16_t *pixels = (uint16_t *)thumb->image->data;
    unsigned dy = 0;
    while (jpeg->output_scanline < jpeg->output_height) {
        unsigned y = jpeg->output_scanline;
        if (jpeg_read_scanlines(jpeg, &thumb->row, 1) != 1) return false;
        if (dy >= out->h || y != source_pixel(dy, jpeg->output_height, out->h)) continue;
        for (unsigned x = 0; x < out->w; ++x) {
            uint8_t *rgb = thumb->row + 3 * source_pixel(x, jpeg->output_width, out->w);
            *pixels++ = rgb565(rgb[0], rgb[1], rgb[2]);
        }
        ++dy;
    }
    return jpeg_finish_decompress(jpeg) != FALSE;
}

static void png_sample_row(thumbnail_t *thumb, unsigned width, unsigned dy, int pass)
{
    uint16_t *pixels = (uint16_t *)thumb->image->data + dy * thumb->image->header.w;
    unsigned w = thumb->image->header.w;
    for (unsigned x = 0; x < w; ++x) {
        unsigned sx = source_pixel(x, width, w);
        if (pass >= 0 && !PNG_COL_IN_INTERLACE_PASS(sx, pass)) continue;
        uint8_t *p = thumb->row + 4 * sx;
        unsigned a = p[3], inv = 255 - a;
        pixels[x] = rgb565((p[0] * a + thumb->background.red   * inv) / 255,
                           (p[1] * a + thumb->background.green * inv) / 255,
                           (p[2] * a + thumb->background.blue  * inv) / 255);
    }
}

static bool png_thumbnail(thumbnail_t *thumb, FILE *file, png_structp png, png_infop info)
{
    if (setjmp(png_jmpbuf(png))) return false;
    png_set_user_limits(png, MAX_EDGE, MAX_EDGE);
    png_set_chunk_malloc_max(png, 256 * 1024);
    png_init_io(png, file);
    png_read_info(png, info);
    unsigned w = png_get_image_width(png, info), h = png_get_image_height(png, info);
    if (!valid_size(w, h) || !allocate_thumbnail(thumb, w, h, 4)) return false;
    png_set_expand(png);
    png_set_strip_16(png);
    png_set_gray_to_rgb(png);
    if (!(png_get_color_type(png, info) & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_add_alpha(png, 255, PNG_FILLER_AFTER);
    int passes = png_set_interlace_handling(png);
    png_read_update_info(png, info);
    if (png_get_rowbytes(png, info) != w * 4 || png_get_channels(png, info) != 4) return false;
    for (int pass = 0; pass < passes; ++pass) {
        unsigned dy = 0;
        for (unsigned y = 0; y < h; ++y) {
            png_read_row(png, thumb->row, NULL);
            if (dy >= thumb->image->header.h || y != source_pixel(dy, h, thumb->image->header.h)) continue;
            /* Adam7 逐遍填缩略图，只取本遍新解出的像素，无需保留原图。 */
            if (passes == 1 || PNG_ROW_IN_INTERLACE_PASS(y, pass))
                png_sample_row(thumb, w, dy, passes == 1 ? -1 : pass);
            ++dy;
        }
    }
    png_read_end(png, NULL);
    return true;
}

bool music_cover_load(lv_image_dsc_t *image, const char *path, unsigned extent, lv_color_t background)
{
    if (!path || !extent || extent > 1024) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    thumbnail_t thumb = {.image = image, .extent = extent, .background = background};
    uint8_t signature[8];
    size_t length = fread(signature, 1, sizeof(signature), file);
    rewind(file);
    bool ok = false;
    if (length == sizeof(signature) && !png_sig_cmp(signature, 0, sizeof(signature))) {
        png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
        png_infop info = png ? png_create_info_struct(png) : NULL;
        if (info) ok = png_thumbnail(&thumb, file, png, info);
        if (png) png_destroy_read_struct(&png, &info, NULL);
    } else if (length >= 2 && signature[0] == 0xff && signature[1] == 0xd8) {
        struct jpeg_decompress_struct jpeg = {0};
        jpeg_errors_t errors;
        ok = jpeg_thumbnail(&thumb, file, &jpeg, &errors);
        jpeg_destroy_decompress(&jpeg);
    }
    fclose(file);
    free(thumb.row);
    if (!ok) music_cover_clear(image);
    return ok;
}

void music_cover_clear(lv_image_dsc_t *image)
{
    free((void *)image->data);
    *image = (lv_image_dsc_t){0};
}
