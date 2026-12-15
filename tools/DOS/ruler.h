/* ruler.h -- centring ruler shared by cgapat.c and egapat.c.

   The same ruler in every BIOS mode, so a report per mode shows how the
   picture moves between them:
     - a 1px frame on the outermost active pixels/lines; in text a double-line
       box in the outermost cells, so a cut through a cell drops or thins one
       of its two lines (a solid block hides it)
     - ticks every 8 px, labelled every W/10 (64 or 32 px); every 10 lines,
       labelled every 50. Text: cells alternate white/grey, every 10th column
       and 5th row yellow and numbered.
     - a centre cross, exactly symmetric, and the mode under it
     - the overscan border BLUE (dark grey in CGA 320x200, where the border
       and the background are one register; none in CGA 640x200, where that
       register is the foreground). Blue on the capture = the window is off,
       and its width is the error. */

#include <string.h>

#define G_TEXT   0
#define G_CGA4   1          /* 320x200, 2 bpp, interleaved at B800 */
#define G_CGA2   2          /* 640x200, 1 bpp, interleaved at B800 */
#define G_PLANAR 3          /* EGA 0Dh/0Eh/10h, 4 planes at A000 */
#define G_FONT8  0x100      /* or'd into mode: 8x8 font, 80x43 on 350 lines */

typedef struct { int mode, kind, w, h; } grid_t;

static int g_ega;           /* 1 = EGA BIOS (overscan register, rows in BDA) */

static void r_video(unsigned ax, unsigned bx, unsigned cx, unsigned dx)
{
    union REGS r;
    r.x.ax = ax; r.x.bx = bx; r.x.cx = cx; r.x.dx = dx;
    int86(0x10, &r, &r);
}

static void r_border(int kind)
{
    if (g_ega)               r_video(0x1001, 0x0100, 0, 0);   /* AC 11h = blue */
    else if (kind == G_TEXT) r_video(0x0B00, 1, 0, 0);
    else if (kind == G_CGA4) r_video(0x0B00, 8, 0, 0);
}

/* --- text --- */

static unsigned char far *r_text;
static int r_cols;

static void r_cell(int row, int col, int ch, int attr)
{
    unsigned char far *p = r_text + (row * r_cols + col) * 2;
    p[0] = (unsigned char)ch; p[1] = (unsigned char)attr;
}

static void r_str(int row, int col, const char *s, int attr)
{
    while (*s) r_cell(row, col++, *s++, attr);
}

static int r_edge(int i, int step) { return i % step == 0 ? 14 : (i & 1) ? 7 : 15; }

static void ruler_text(const grid_t *g)
{
    int rows = 25, ch = 8, cols = g->w, r, c, cr, cc;
    char s[40];

    r_text = (unsigned char far *)MK_FP(0xB800, 0);
    r_cols = cols;
    if (g_ega) { rows = peekb(0x40, 0x84) + 1; ch = peekb(0x40, 0x85); }
    r_video(0x0100, 0, 0x2000, 0);                    /* cursor off */

    for (c = 1; c < cols - 1; c++) {
        r_cell(0, c, 0xCD, r_edge(c, 10));
        r_cell(rows - 1, c, 0xCD, r_edge(c, 10));
    }
    for (r = 1; r < rows - 1; r++) {
        r_cell(r, 0, 0xBA, r_edge(r, 5));
        r_cell(r, cols - 1, 0xBA, r_edge(r, 5));
    }
    r_cell(0, 0, 0xC9, 15);        r_cell(0, cols - 1, 0xBB, 15);
    r_cell(rows - 1, 0, 0xC8, 15); r_cell(rows - 1, cols - 1, 0xBC, 15);
    for (c = 10; c + 2 < cols - 1; c += 10) { sprintf(s, "%d", c); r_str(1, c, s, 14); }
    for (r = 5; r < rows - 1; r += 5)       { sprintf(s, "%d", r); r_str(r, 1, s, 14); }

    cr = rows / 2; cc = cols / 2;                     /* rows odd, cols even */
    for (c = cc - 4; c < cc + 4; c++) r_cell(cr, c, 0xDB, 15);
    for (r = cr - 2; r <= cr + 2; r++) { r_cell(r, cc - 1, 0xDB, 15); r_cell(r, cc, 0xDB, 15); }

    sprintf(s, "mode %02Xh  %dx%d  8x%d cells", g->mode & 0xFF, cols, rows, ch);
    r_str(cr + 4, (cols - (int)strlen(s)) / 2, s, 15);
}

/* --- graphics --- */

static int r_kind, r_wbytes;

static void r_pset(int x, int y, int c)
{
    volatile unsigned char far *p;
    int sh;
    switch (r_kind) {
    case G_CGA4:
        p = (unsigned char far *)MK_FP(0xB800, (y & 1) * 0x2000 + (y >> 1) * 80 + (x >> 2));
        sh = (3 - (x & 3)) * 2;
        *p = (unsigned char)((*p & ~(3 << sh)) | ((c & 3) << sh));
        break;
    case G_CGA2:
        p = (unsigned char far *)MK_FP(0xB800, (y & 1) * 0x2000 + (y >> 1) * 80 + (x >> 3));
        if (c) *p |= (unsigned char)(0x80 >> (x & 7));
        else   *p &= (unsigned char)~(0x80 >> (x & 7));
        break;
    case G_PLANAR:                                    /* write mode 2 */
        p = (unsigned char far *)MK_FP(0xA000, y * r_wbytes + (x >> 3));
        outportb(0x3CE, 8); outportb(0x3CF, (unsigned char)(0x80 >> (x & 7)));
        sh = *p;                                      /* load the latches */
        *p = (unsigned char)c;
        break;
    }
}

static void r_hline(int x0, int x1, int y, int c) { for (; x0 <= x1; x0++) r_pset(x0, y, c); }
static void r_vline(int x, int y0, int y1, int c) { for (; y0 <= y1; y0++) r_pset(x, y0, c); }

static void r_gstr(int row, int col, const char *s, int c)
{
    r_video(0x0200, 0, 0, (row << 8) | col);
    while (*s) r_video(0x0E00 | (unsigned char)*s++, c, 0, 0);
}

static void ruler_gfx(const grid_t *g)
{
    int W = g->w, H = g->h, M = g->w / 10, ch = g->h == 350 ? 14 : 8;
    int frame = 15, major = 14, minor = 7, x, y, len;
    char s[40];

    r_kind = g->kind;
    r_wbytes = W / 8;
    if (r_kind == G_CGA4) { frame = 3; major = 2; minor = 1; }
    if (r_kind == G_CGA2) { frame = major = minor = 1; }

    /* BIOS text first: it repaints whole cells, and needs write mode 0 */
    for (x = M; x < W; x += M)  { sprintf(s, "%d", x); r_gstr(2, x / 8, s, frame); }
    for (y = 50; y < H; y += 50) { sprintf(s, "%d", y); r_gstr(y / ch, 2, s, frame); }
    sprintf(s, "mode %02Xh  %dx%d", g->mode & 0xFF, W, H);
    r_gstr(H / ch / 2 + 2, (W / 8 - (int)strlen(s)) / 2, s, frame);

    if (r_kind == G_PLANAR) {
        outportb(0x3C4, 2); outportb(0x3C5, 0x0F);    /* all planes */
        outportb(0x3CE, 1); outportb(0x3CF, 0x00);    /* no set/reset */
        outportb(0x3CE, 3); outportb(0x3CF, 0x00);    /* replace */
        outportb(0x3CE, 5); outportb(0x3CF, 0x02);    /* write mode 2 */
    }

    r_hline(0, W - 1, 0, frame);
    r_hline(0, W - 1, H - 1, frame);
    r_vline(0, 0, H - 1, frame);
    r_vline(W - 1, 0, H - 1, frame);
    for (x = 8; x < W - 1; x += 8) {
        len = x % M == 0 ? 8 : 3;
        r_vline(x, 1, len, x % M == 0 ? major : minor);
        r_vline(x, H - 1 - len, H - 2, x % M == 0 ? major : minor);
    }
    for (y = 10; y < H - 1; y += 10) {
        len = y % 50 == 0 ? 8 : 3;
        r_hline(1, len, y, y % 50 == 0 ? major : minor);
        r_hline(W - 1 - len, W - 2, y, y % 50 == 0 ? major : minor);
    }
    r_hline(W / 2 - 16, W / 2 + 15, H / 2 - 1, frame);
    r_hline(W / 2 - 16, W / 2 + 15, H / 2, frame);
    r_vline(W / 2 - 1, H / 2 - 10, H / 2 + 9, frame);
    r_vline(W / 2, H / 2 - 10, H / 2 + 9, frame);

    if (r_kind == G_PLANAR) {
        outportb(0x3CE, 5); outportb(0x3CF, 0x00);
        outportb(0x3CE, 8); outportb(0x3CF, 0xFF);
    }
}

static void ruler_show(const grid_t *g)
{
    r_video(g->mode & 0xFF, 0, 0, 0);
    if (g->mode & G_FONT8) r_video(0x1112, 0, 0, 0);
    r_border(g->kind);
    if (g->kind == G_TEXT) ruler_text(g);
    else                   ruler_gfx(g);
}
