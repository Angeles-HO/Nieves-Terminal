#define _POSIX_C_SOURCE 200809L

#include "sixel.h"

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HISTOGRAM_SIZE 32768
#define MAX_PALETTE_COLORS 256

typedef struct {
    uint64_t count;
    uint64_t sums[3];
} HistogramBin;

typedef struct {
    unsigned char rgb[3];
    uint64_t count;
} ColorSample;

typedef struct {
    size_t start;
    size_t end;
    uint64_t count;
    unsigned char minimum[3];
    unsigned char maximum[3];
} ColorBox;

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} SixelBuffer;

static int sort_channel;

static int append_bytes(SixelBuffer *buffer, const char *data, size_t length)
{
    size_t required;

    if (length > SIZE_MAX - buffer->length - 1) {
        errno = EOVERFLOW;
        return 0;
    }
    required = buffer->length + length + 1;
    if (required > buffer->capacity) {
        size_t capacity = buffer->capacity == 0 ? 4096 : buffer->capacity;
        char *resized;

        while (capacity < required) {
            if (capacity > SIZE_MAX / 2) {
                capacity = required;
                break;
            }
            capacity *= 2;
        }
        resized = realloc(buffer->data, capacity);
        if (resized == NULL) {
            return 0;
        }
        buffer->data = resized;
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return 1;
}

static int append_format(SixelBuffer *buffer, const char *format, ...)
{
    char text[96];
    va_list arguments;
    int length;

    va_start(arguments, format);
    length = vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    return length > 0 && (size_t)length < sizeof(text) &&
           append_bytes(buffer, text, (size_t)length);
}

static int write_all(const char *data, size_t length)
{
    while (length > 0) {
        ssize_t written = write(STDOUT_FILENO, data, length);

        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 0;
        }
        if (written == 0) {
            errno = EIO;
            return 0;
        }
        data += written;
        length -= (size_t)written;
    }
    return 1;
}

static void read_pixel(GdkPixbuf *pixbuf, int x, int y,
                       const unsigned char background[3], unsigned char rgb[3])
{
    int channels = gdk_pixbuf_get_n_channels(pixbuf);
    int rowstride = gdk_pixbuf_get_rowstride(pixbuf);
    const guchar *pixel = gdk_pixbuf_read_pixels(pixbuf) + y * rowstride + x * channels;
    unsigned int alpha = gdk_pixbuf_get_has_alpha(pixbuf) ? pixel[3] : 255;
    size_t channel;

    for (channel = 0; channel < 3; channel++) {
        rgb[channel] = (unsigned char)((pixel[channel] * alpha +
            background[channel] * (255 - alpha) + 127) / 255);
    }
}

static int compare_samples(const void *left, const void *right)
{
    const ColorSample *a = left;
    const ColorSample *b = right;
    int offset;

    for (offset = 0; offset < 3; offset++) {
        int channel = (sort_channel + offset) % 3;

        if (a->rgb[channel] != b->rgb[channel]) {
            return (int)a->rgb[channel] - (int)b->rgb[channel];
        }
    }
    return 0;
}

static void measure_box(ColorBox *box, const ColorSample *samples)
{
    size_t index;
    int channel;

    box->count = 0;
    memset(box->minimum, 255, sizeof(box->minimum));
    memset(box->maximum, 0, sizeof(box->maximum));
    for (index = box->start; index < box->end; index++) {
        box->count += samples[index].count;
        for (channel = 0; channel < 3; channel++) {
            if (samples[index].rgb[channel] < box->minimum[channel]) {
                box->minimum[channel] = samples[index].rgb[channel];
            }
            if (samples[index].rgb[channel] > box->maximum[channel]) {
                box->maximum[channel] = samples[index].rgb[channel];
            }
        }
    }
}

static size_t build_palette(HistogramBin *histogram, ColorSample *samples,
                            unsigned char palette[MAX_PALETTE_COLORS][3])
{
    ColorBox boxes[MAX_PALETTE_COLORS];
    size_t sample_count = 0;
    size_t box_count = 1;
    size_t bin;
    size_t index;

    for (bin = 0; bin < HISTOGRAM_SIZE; bin++) {
        if (histogram[bin].count == 0) {
            continue;
        }
        samples[sample_count].count = histogram[bin].count;
        for (index = 0; index < 3; index++) {
            samples[sample_count].rgb[index] = (unsigned char)(
                (histogram[bin].sums[index] + histogram[bin].count / 2) /
                histogram[bin].count);
        }
        sample_count++;
    }
    if (sample_count == 0) {
        return 0;
    }

    boxes[0].start = 0;
    boxes[0].end = sample_count;
    measure_box(&boxes[0], samples);
    while (box_count < MAX_PALETTE_COLORS) {
        size_t selected_box = SIZE_MAX;
        int selected_channel = 0;
        uint64_t highest_score = 0;

        for (index = 0; index < box_count; index++) {
            int channel;
            int widest_channel = 0;
            unsigned int widest_range = 0;

            if (boxes[index].end - boxes[index].start < 2) {
                continue;
            }
            for (channel = 0; channel < 3; channel++) {
                unsigned int range = boxes[index].maximum[channel] -
                                     boxes[index].minimum[channel];
                if (range > widest_range) {
                    widest_range = range;
                    widest_channel = channel;
                }
            }
            if ((uint64_t)widest_range * boxes[index].count > highest_score) {
                highest_score = (uint64_t)widest_range * boxes[index].count;
                selected_box = index;
                selected_channel = widest_channel;
            }
        }
        if (selected_box == SIZE_MAX) {
            break;
        }

        {
            ColorBox *box = &boxes[selected_box];
            uint64_t target = (box->count + 1) / 2;
            uint64_t accumulated;
            size_t split;
            ColorBox new_box;

            sort_channel = selected_channel;
            qsort(samples + box->start, box->end - box->start,
                  sizeof(*samples), compare_samples);
            split = box->start + 1;
            accumulated = samples[box->start].count;
            while (split < box->end - 1 && accumulated < target) {
                accumulated += samples[split].count;
                split++;
            }
            new_box.start = split;
            new_box.end = box->end;
            box->end = split;
            measure_box(box, samples);
            measure_box(&new_box, samples);
            boxes[box_count++] = new_box;
        }
    }

    for (index = 0; index < box_count; index++) {
        uint64_t sums[3] = {0, 0, 0};
        size_t sample;
        int channel;

        for (sample = boxes[index].start; sample < boxes[index].end; sample++) {
            for (channel = 0; channel < 3; channel++) {
                sums[channel] += samples[sample].rgb[channel] * samples[sample].count;
            }
        }
        for (channel = 0; channel < 3; channel++) {
            palette[index][channel] = (unsigned char)(
                (sums[channel] + boxes[index].count / 2) / boxes[index].count);
        }
    }
    return box_count;
}

static void build_color_lookup(const HistogramBin *histogram,
                               const unsigned char *palette,
                               size_t palette_count, unsigned char lookup[HISTOGRAM_SIZE])
{
    size_t bin;

    for (bin = 0; bin < HISTOGRAM_SIZE; bin++) {
        unsigned char rgb[3];
        uint64_t best_distance = UINT64_MAX;
        size_t best_color = 0;
        size_t color;
        int channel;

        for (channel = 0; channel < 3; channel++) {
            unsigned int component = (unsigned int)((bin >> (10 - 5 * channel)) & 31);
            rgb[channel] = histogram[bin].count != 0
                ? (unsigned char)((histogram[bin].sums[channel] + histogram[bin].count / 2) /
                                  histogram[bin].count)
                : (unsigned char)(component * 8 + 4);
        }
        for (color = 0; color < palette_count; color++) {
            uint64_t distance = 0;

            for (channel = 0; channel < 3; channel++) {
                int difference = (int)rgb[channel] - palette[color * 3 + channel];
                distance += (uint64_t)(difference * difference);
            }
            if (distance < best_distance) {
                best_distance = distance;
                best_color = color;
            }
        }
        lookup[bin] = (unsigned char)best_color;
    }
}

static int append_sixel_run(SixelBuffer *output, unsigned char value, size_t count)
{
    if (count >= 4) {
        char repeat[32];
        int length = snprintf(repeat, sizeof(repeat), "!%zu%c", count, value);

        return length > 0 && (size_t)length < sizeof(repeat) &&
               append_bytes(output, repeat, (size_t)length);
    }
    while (count-- > 0) {
        if (!append_bytes(output, (const char *)&value, 1)) {
            return 0;
        }
    }
    return 1;
}

static int append_color_plane(SixelBuffer *output, const unsigned char *masks,
                              int width, size_t color, int last_color)
{
    unsigned char current_value = 0;
    size_t run_length = 0;
    int x;

    if (!append_format(output, "#%zu", color)) {
        return 0;
    }
    for (x = 0; x < width; x++) {
        unsigned char value = (unsigned char)(63 + masks[(size_t)x * MAX_PALETTE_COLORS + color]);

        if (run_length != 0 && value != current_value) {
            if (!append_sixel_run(output, current_value, run_length)) {
                return 0;
            }
            run_length = 0;
        }
        current_value = value;
        run_length++;
    }
    if (!append_sixel_run(output, current_value, run_length)) {
        return 0;
    }
    return append_bytes(output, last_color ? "-" : "$", 1);
}

static int encode_sixel(SixelBuffer *output, GdkPixbuf *pixbuf,
                        const unsigned char background[3])
{
    int width = gdk_pixbuf_get_width(pixbuf);
    int height = gdk_pixbuf_get_height(pixbuf);
    HistogramBin *histogram = NULL;
    ColorSample *samples = NULL;
    unsigned char palette[MAX_PALETTE_COLORS][3];
    unsigned char lookup[HISTOGRAM_SIZE];
    unsigned char *indices = NULL;
    unsigned char *masks = NULL;
    size_t pixel_count;
    size_t palette_count;
    size_t index;
    int y;
    int success = 0;

    if (width <= 0 || height <= 0 || (size_t)width > SIZE_MAX / (size_t)height) {
        errno = EOVERFLOW;
        goto cleanup;
    }
    pixel_count = (size_t)width * (size_t)height;
    histogram = calloc(HISTOGRAM_SIZE, sizeof(*histogram));
    samples = malloc(HISTOGRAM_SIZE * sizeof(*samples));
    if (histogram == NULL || samples == NULL) {
        goto cleanup;
    }

    for (y = 0; y < height; y++) {
        int x;
        for (x = 0; x < width; x++) {
            unsigned char rgb[3];
            size_t bin;
            int channel;

            read_pixel(pixbuf, x, y, background, rgb);
            bin = ((size_t)(rgb[0] >> 3) << 10) |
                  ((size_t)(rgb[1] >> 3) << 5) | (rgb[2] >> 3);
            histogram[bin].count++;
            for (channel = 0; channel < 3; channel++) {
                histogram[bin].sums[channel] += rgb[channel];
            }
        }
    }

    palette_count = build_palette(histogram, samples, palette);
    if (palette_count == 0) {
        errno = EINVAL;
        goto cleanup;
    }
    build_color_lookup(histogram, &palette[0][0], palette_count, lookup);
    indices = malloc(pixel_count);
    masks = calloc((size_t)width, MAX_PALETTE_COLORS);
    if (indices == NULL || masks == NULL) {
        goto cleanup;
    }
    index = 0;
    for (y = 0; y < height; y++) {
        int x;
        for (x = 0; x < width; x++) {
            unsigned char rgb[3];
            read_pixel(pixbuf, x, y, background, rgb);
            indices[index++] = lookup[((size_t)(rgb[0] >> 3) << 10) |
                                      ((size_t)(rgb[1] >> 3) << 5) | (rgb[2] >> 3)];
        }
    }

    if (!append_format(output, "\033Pq\"1;1;%d;%d", width, height)) {
        goto cleanup;
    }
    for (index = 0; index < palette_count; index++) {
        unsigned int red = (palette[index][0] * 100U + 127U) / 255U;
        unsigned int green = (palette[index][1] * 100U + 127U) / 255U;
        unsigned int blue = (palette[index][2] * 100U + 127U) / 255U;

        if (!append_format(output, "#%zu;2;%u;%u;%u", index, red, green, blue)) {
            goto cleanup;
        }
    }

    for (y = 0; y < height; y += 6) {
        unsigned char used[MAX_PALETTE_COLORS] = {0};
        size_t used_count = 0;
        size_t emitted = 0;
        int line;
        int x;

        memset(masks, 0, (size_t)width * MAX_PALETTE_COLORS);
        for (line = 0; line < 6 && y + line < height; line++) {
            for (x = 0; x < width; x++) {
                unsigned char color = indices[(size_t)(y + line) * width + x];
                masks[(size_t)x * MAX_PALETTE_COLORS + color] |= (unsigned char)(1U << line);
                used[color] = 1;
            }
        }
        for (index = 0; index < palette_count; index++) {
            used_count += used[index] != 0;
        }
        for (index = 0; index < palette_count; index++) {
            if (!used[index]) {
                continue;
            }
            emitted++;
            if (!append_color_plane(output, masks, width, index, emitted == used_count)) {
                goto cleanup;
            }
        }
    }
    if (!append_bytes(output, "\033\\", 2)) {
        goto cleanup;
    }
    success = 1;

cleanup:
    free(masks);
    free(indices);
    free(samples);
    free(histogram);
    return success;
}

int icat_render_sixel(GdkPixbuf *pixbuf, const unsigned char background[3])
{
    SixelBuffer output = {0};
    int success = encode_sixel(&output, pixbuf, background);

    if (!success) {
        perror("icat: no se pudo codificar SIXEL");
    } else if (!write_all(output.data, output.length)) {
        perror("icat: no se pudo escribir SIXEL");
        success = 0;
    }
    free(output.data);
    return success;
}