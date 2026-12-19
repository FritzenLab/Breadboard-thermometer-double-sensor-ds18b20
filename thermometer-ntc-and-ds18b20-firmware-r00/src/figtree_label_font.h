/*
 * figtree_label_font.h
 *
 * Small label font for the "Internal" / "External" captions, plus the two
 * block arrows of the screen design.
 *
 * Letter shapes follow Figtree SemiBold at 10 px per em:
 *   cap height / ascender = 7 rows, x-height = 5 rows, stems = 1 px.
 * A straight 1-bit rasterisation of the TTF at this size merges n, r, t and x
 * into blobs, so the nine letters below were pixel-tuned by hand against the
 * font's outlines (art is shown above every glyph, '#' = lit pixel).
 *
 * Conventions (same as figtree_font.h):
 *   - rows[] are right-aligned, bit (width - 1 - column) is the pixel at
 *     that column, row 0 is the top row of the bitmap;
 *   - y is the BASELINE: the first row BELOW the letters. A glyph's top row
 *     is drawn at  baseline + y_offset  (negative = above the baseline);
 *   - advance already includes the 1 px gap between letters.
 */
#ifndef FIGTREE_LABEL_FONT_H
#define FIGTREE_LABEL_FONT_H

#include <stdint.h>

#define LABEL_ASCENT         7      /* rows from the top of the tallest letter to the baseline */
#define LABEL_LETTER_GAP     1      /* blank column after each letter (inside advance) */
#define LABEL_MAX_ROWS       7

typedef struct
{
    char     character;
    uint8_t  width;                 /* bitmap width in pixels */
    uint8_t  height;                /* bitmap height in rows */
    int8_t   y_offset;              /* top row relative to the baseline */
    uint8_t  advance;               /* pen advance in pixels (width + letter gap) */
    uint16_t rows[LABEL_MAX_ROWS];
} LabelGlyph;

static const LabelGlyph labelGlyphs[] =
{
    /* 'E'
     * ####
     * #...
     * #...
     * ###.
     * #...
     * #...
     * ####
     */
    { 'E', 4, 7, -7, 5, { 0b1111, 0b1000, 0b1000, 0b1110, 0b1000, 0b1000, 0b1111 } },

    /* 'I'
     * #
     * #
     * #
     * #
     * #
     * #
     * #
     */
    { 'I', 1, 7, -7, 2, { 0b1, 0b1, 0b1, 0b1, 0b1, 0b1, 0b1 } },

    /* 'a'
     * .###.
     * ....#
     * .####
     * #...#
     * .####
     */
    { 'a', 5, 5, -5, 6, { 0b01110, 0b00001, 0b01111, 0b10001, 0b01111, 0, 0 } },

    /* 'e'
     * .###.
     * #...#
     * #####
     * #....
     * .####
     */
    { 'e', 5, 5, -5, 6, { 0b01110, 0b10001, 0b11111, 0b10000, 0b01111, 0, 0 } },

    /* 'l'
     * #
     * #
     * #
     * #
     * #
     * #
     * #
     */
    { 'l', 1, 7, -7, 2, { 0b1, 0b1, 0b1, 0b1, 0b1, 0b1, 0b1 } },

    /* 'n'
     * ###.
     * #..#
     * #..#
     * #..#
     * #..#
     */
    { 'n', 4, 5, -5, 5, { 0b1110, 0b1001, 0b1001, 0b1001, 0b1001, 0, 0 } },

    /* 'r'
     * #.#
     * ##.
     * #..
     * #..
     * #..
     */
    { 'r', 3, 5, -5, 4, { 0b101, 0b110, 0b100, 0b100, 0b100, 0, 0 } },

    /* 't'
     * .#.
     * ###
     * .#.
     * .#.
     * .#.
     * .##
     */
    { 't', 3, 6, -6, 4, { 0b010, 0b111, 0b010, 0b010, 0b010, 0b011, 0 } },

    /* 'x'
     * #...#
     * .#.#.
     * ..#..
     * .#.#.
     * #...#
     */
    { 'x', 5, 5, -5, 6, { 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0, 0 } },

};

#define LABEL_GLYPH_COUNT    (sizeof(labelGlyphs) / sizeof(labelGlyphs[0]))

/*
 * Block arrows, 9 x 5 pixels, vertically centred on the 7-row capital height.
 * Same bit layout as the glyph rows above.
 */
#define LABEL_ARROW_WIDTH     9
#define LABEL_ARROW_HEIGHT    5
#define LABEL_ARROW_Y_OFFSET  -6    /* top row relative to the baseline */

/* Points right:
     * ......#..
     * ########.
     * #########
     * ########.
     * ......#..
 */
static const uint16_t labelArrowRight[LABEL_ARROW_HEIGHT] =
{ 0b000000100, 0b111111110, 0b111111111, 0b111111110, 0b000000100 };

/* Points left (mirror image):
     * ..#......
     * .########
     * #########
     * .########
     * ..#......
 */
static const uint16_t labelArrowLeft[LABEL_ARROW_HEIGHT] =
{ 0b001000000, 0b011111111, 0b111111111, 0b011111111, 0b001000000 };

#endif /* FIGTREE_LABEL_FONT_H */
