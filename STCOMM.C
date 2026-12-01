/*****************************************************************
 *  ST COMMANDER  -  dual panel file manager for the Atari ST
 *
 *  Language : Pure C (Borland/Application Systems Heidelberg)
 *  Target   : TOS 1.x/2.x/3.x/4.x, GEM, medium or high resolution
 *             (needs at least 64 text columns)
 *
 *  Functions: copy, rename/move, delete, make folder,
 *             text/hex file viewer, multi-file marking
 *  Interface: keyboard and mouse
 *
 *  Pure C project file (STCOMM.PRJ):
 *
 *      STCOMM.PRG
 *      =
 *      PCSTART.O
 *      STCOMM.C
 *      PCSTDLIB.LIB
 *      PCTOSLIB.LIB
 *      PCGEMLIB.LIB
 *
 *****************************************************************/

#include <aes.h>
#include <vdi.h>
#include <tos.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

unsigned long _StkSize = 16384UL;      /* recursion needs a bigger stack */

#define VERSION     "1.0"
#define MAXF        500                /* max entries per directory      */
#define PLEN        130                /* path buffer length             */
#define MAXCOL      250                /* max text columns supported     */
#define VIEW_MAX    131072L            /* max bytes loaded by viewer     */
#define VIEW_LINES  12000L             /* max indexed lines in viewer    */
#define A_DIR       0x10
#define MAXBTN      4

/* what to redraw */
#define D_TITLE     0x01
#define D_LEFT      0x02
#define D_RIGHT     0x04
#define D_STAT      0x08
#define D_BAR       0x10
#define D_DLG       0x20
#define D_ROWS      0x40   /* only queued rows / viewer rows */
#define D_PANELS    (D_LEFT|D_RIGHT)
#define D_ALL       0x3F
#define PD(i)       ((i)==0 ? D_LEFT : D_RIGHT)

/* text styles */
#define S_INV       1
#define S_UL        2
#define S_IT        4

/*---------------------------------------------------------------*/
/* data types                                                    */
/*---------------------------------------------------------------*/

typedef struct {
    char         name[14];
    long         size;
    unsigned int time;
    unsigned int date;
    char         attr;
    char         mark;
} FENT;

typedef struct {
    int   drive;                /* 0 = A:                              */
    char  path[PLEN];           /* "\DIR\SUB\"  (always ends in '\')   */
    FENT *ent;
    int   n, cur, top;
    long  err;
} PANEL;

typedef struct {
    int         on;
    const char *title;
    const char *line[26];
    int         nl;
    int         list;      /* 1 = selectable list, no buttons */
    char       *buf;            /* input field or NULL */
    int         maxlen, pos, scroll, fresh;
    const char *btn[MAXBTN];
    int         nb, sel;
    int         c0, r0, wc, hr, in_row, btn_row;
    int         bc[MAXBTN], bw[MAXBTN];
} DLG;

typedef struct {
    int   on, hex, bpl, vis;
    char *buf;
    long  len, fsize;
    long *ls;
    long  n_ls, max_ls, next_pos;
    long  top;
    char  name[16];
} VIEW;

/*---------------------------------------------------------------*/
/* globals                                                       */
/*---------------------------------------------------------------*/

static int   vh, win, ap_id;
static int   cw, chh;                   /* character cell size           */
static int   wx, wy, ww, whh;           /* window work area              */
static int   cols, rows;
static PANEL pn[2];
static int   act;
static char  stat_msg[PLEN];
static int   dirty;
static DLG   dlg;
static int   dlg_list_req;
static long  op_cur, op_total;          /* progress: file op_cur of op_total */
static long  tgt_cnt[MAXF];             /* files inside each selected item   */
static long  cur_item_cnt;
static int   op_count_del;              /* delete_tree counts its files      */
static VIEW  vw;
static int   tgt[MAXF];
static int   ow_mode, trunc_flag;
static char *iobuf;
static long  iosize;
static int   rb_down, rb_pan = -1, rb_idx, rb_mode;
static int   cur_eff, cur_inv;          /* cached VDI text state        */
static int   drawn_top[2], drawn_cur[2];/* what is currently on screen  */
static int   rq_n, rq_p[16], rq_i[16];  /* queue of single rows to redraw */
static int   vrow_lo, vrow_hi;          /* viewer rows to redraw        */
static MFDB  scr_mfdb;                  /* zeroed = the screen          */

static const char *btn_ok[] = { "OK" };

static const char *fk[10] = {
    "DrvL", "DrvR", "View", "Mark", "Copy",
    "RenMov", "MkDir", "Delete", "Invert", "Quit"
};

/* forward declarations */
static void refresh_rect(int mask, int rx, int ry, int rw, int rh);
static void refresh(int mask);
static void status(const char *a, const char *b);
static void say(const char *a, const char *b);

/*---------------------------------------------------------------*/
/* small utilities                                               */
/*---------------------------------------------------------------*/

static int uc(int c)
{
    return (c >= 'a' && c <= 'z') ? c - 32 : c;
}

static int icmp(const char *a, const char *b)
{
    while (*a && uc((unsigned char)*a) == uc((unsigned char)*b)) { a++; b++; }
    return uc((unsigned char)*a) - uc((unsigned char)*b);
}

static int icmpn(const char *a, const char *b, int n)
{
    while (n > 0 && *a && uc((unsigned char)*a) == uc((unsigned char)*b)) {
        a++; b++; n--;
    }
    if (n == 0) return 0;
    return uc((unsigned char)*a) - uc((unsigned char)*b);
}

static void str_upper(char *s)
{
    for (; *s; s++) *s = (char)uc((unsigned char)*s);
}

static void trim(char *s)
{
    int n;
    char *p = s;
    while (*p == ' ') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    n = (int)strlen(s);
    while (n > 0 && s[n - 1] == ' ') s[--n] = 0;
}

static void shorten(const char *s, int max, char *out)
{
    int n = (int)strlen(s);
    if (n <= max) strcpy(out, s);
    else {
        strcpy(out, "...");
        strcpy(out + 3, s + n - (max - 3));
    }
}

static const char *err_text(long e)
{
    switch ((int)e) {
    case   -1: return "General error";
    case   -2: return "Drive not ready";
    case   -8: return "Sector not found";
    case  -10: return "Write fault";
    case  -11: return "Read fault";
    case  -13: return "Disk is write protected";
    case  -14: return "Disk changed";
    case  -17: return "Insert other disk";
    case  -33: return "File not found";
    case  -34: return "Path not found";
    case  -35: return "Too many open files";
    case  -36: return "Access denied";
    case  -39: return "Out of memory";
    case  -46: return "Invalid drive";
    case  -48: return "Different drives";
    case -100: return "Disk full";
    default:   return "Disk error";
    }
}

static void dirspec(const PANEL *p, char *out)
{
    sprintf(out, "%c:%s", 'A' + p->drive, p->path);
}

static void make_full(const PANEL *p, const char *name, char *out)
{
    sprintf(out, "%c:%s%s", 'A' + p->drive, p->path, name);
}

/* attribute of a file/folder, or -1 if it does not exist */
static int attr_of(const char *path)
{
    char t[PLEN + 8];
    int n;
    long r;

    strcpy(t, path);
    n = (int)strlen(t);
    if (n <= 3 && n >= 2 && t[1] == ':') return A_DIR;     /* a root */
    if (n > 3 && t[n - 1] == '\\') t[n - 1] = 0;
    r = Fattrib(t, 0, 0);
    return (r < 0) ? -1 : (int)r;
}

static int path_exists(const char *p) { return attr_of(p) >= 0; }

static int is_dirpath(const char *p)
{
    int a = attr_of(p);
    return (a >= 0 && (a & A_DIR));
}

/* DOS style wildcard match: * and ? */
static int wild(const char *pat, const char *s)
{
    while (*pat) {
        if (*pat == '*') {
            pat++;
            if (!*pat) return 1;
            for (;;) {
                if (wild(pat, s)) return 1;
                if (!*s) return 0;
                s++;
            }
        }
        if (!*s) return 0;
        if (*pat != '?' && uc((unsigned char)*pat) != uc((unsigned char)*s))
            return 0;
        pat++; s++;
    }
    return *s == 0;
}

/*---------------------------------------------------------------*/
/* low level drawing                                             */
/*---------------------------------------------------------------*/

static void frame(int x1, int y1, int x2, int y2)
{
    int p[10];
    p[0] = x1; p[1] = y1; p[2] = x2; p[3] = y1;
    p[4] = x2; p[5] = y2; p[6] = x1; p[7] = y2;
    p[8] = x1; p[9] = y1;
    v_pline(vh, 5, p);
}

/* draw text in a field of 'width' character cells at (col,row) */
static void cell_text(int col, int row, int width, const char *s, int style)
{
    char b[MAXCOL + 4];
    int  pxy[4], i, len, x, y, eff;

    if (width <= 0) return;
    if (width > MAXCOL) width = MAXCOL;
    len = (int)strlen(s);
    for (i = 0; i < width; i++) b[i] = (i < len) ? s[i] : ' ';
    b[width] = 0;
    x = wx + col * cw;
    y = wy + row * chh;

    eff = 0;
    if (style & S_UL) eff |= 8;
    if (style & S_IT) eff |= 4;
    if (eff != cur_eff) { vst_effects(vh, eff); cur_eff = eff; }

    if (style & S_INV) {
        pxy[0] = x;  pxy[1] = y;
        pxy[2] = x + width * cw - 1;
        pxy[3] = y + chh - 1;
        vr_recfl(vh, pxy);               /* fill attrs: solid, colour 1 */
        if (!cur_inv) { vswr_mode(vh, 2); vst_color(vh, 0); cur_inv = 1; }
        v_gtext(vh, x, y, b);
    } else {
        if (cur_inv) { vswr_mode(vh, 1); vst_color(vh, 1); cur_inv = 0; }
        v_gtext(vh, x, y, b);
    }
}

/*---------------------------------------------------------------*/
/* directory reading                                             */
/*---------------------------------------------------------------*/

static int fcmp(const void *a, const void *b)
{
    const FENT *x = (const FENT *)a;
    const FENT *y = (const FENT *)b;
    int dx = (x->attr & A_DIR) != 0;
    int dy = (y->attr & A_DIR) != 0;
    if (dx != dy) return dy - dx;
    return icmp(x->name, y->name);
}

/* dir = "X:\PATH\" ; returns number of entries, *err = TOS error or 0 */
static int read_dir(const char *dir, FENT *out, int max, int parent, long *err)
{
    DTA  dta;
    DTA *old;
    char spec[PLEN + 8];
    int  n = 0;
    long r;

    *err = 0;
    trunc_flag = 0;
    if (parent) {
        strcpy(out[0].name, "..");
        out[0].size = 0L;
        out[0].time = 0;
        out[0].date = 0;
        out[0].attr = A_DIR;
        out[0].mark = 0;
        n = 1;
    }
    sprintf(spec, "%s*.*", dir);
    old = Fgetdta();
    Fsetdta(&dta);
    r = Fsfirst(spec, 0x17);
    while (r == 0) {
        if (!(dta.d_fname[0] == '.' &&
              (dta.d_fname[1] == 0 ||
               (dta.d_fname[1] == '.' && dta.d_fname[2] == 0)))
            && !(dta.d_attrib & 0x08)) {
            if (n < max) {
                strncpy(out[n].name, dta.d_fname, 13);
                out[n].name[13] = 0;
                out[n].size = dta.d_length;
                out[n].time = dta.d_time;
                out[n].date = dta.d_date;
                out[n].attr = dta.d_attrib;
                out[n].mark = 0;
                n++;
            } else {
                trunc_flag = 1;
            }
        }
        r = Fsnext();
    }
    Fsetdta(old);
    if (r != -33L && r != -49L) *err = r;
    if (n - parent > 1) qsort(out + parent, n - parent, sizeof(FENT), fcmp);
    return n;
}

/*---------------------------------------------------------------*/
/* panel helpers                                                 */
/*---------------------------------------------------------------*/

static void fix_view(PANEL *p)
{
    int vis = rows - 4;
    if (p->cur >= p->n) p->cur = p->n - 1;
    if (p->cur < 0) p->cur = 0;
    if (p->top > p->cur) p->top = p->cur;
    if (p->cur >= p->top + vis) p->top = p->cur - vis + 1;
    if (p->top < 0) p->top = 0;
}

static void fmt_entry(const FENT *e, char *out)
{
    char sz[16];
    unsigned int d = e->date, t = e->time;

    if (!strcmp(e->name, "..")) {
        sprintf(out, " %-12s%8s", e->name, "<UP>");
        return;
    }
    if (e->attr & A_DIR) strcpy(sz, "<DIR>");
    else if (e->size >= 10000000L) sprintf(sz, "%ldK", e->size / 1024L);
    else sprintf(sz, "%ld", e->size);

    sprintf(out, "%c%-12s%8s %02d.%02d.%02d %02d:%02d",
            e->mark ? '*' : ' ', e->name, sz,
            (int)(d & 31), (int)((d >> 5) & 15),
            (int)((1980 + ((d >> 9) & 127)) % 100),
            (int)((t >> 11) & 31), (int)((t >> 5) & 63));
}

static void count_marks(const PANEL *p, int *cnt, long *bytes)
{
    int i;
    *cnt = 0; *bytes = 0L;
    for (i = 0; i < p->n; i++)
        if (p->ent[i].mark) {
            (*cnt)++;
            if (!(p->ent[i].attr & A_DIR)) *bytes += p->ent[i].size;
        }
}

/*---------------------------------------------------------------*/
/* viewer: data + drawing                                        */
/*---------------------------------------------------------------*/

static long scan_line(const char *b, long len, long pos, int width, long *end)
{
    int  col = 0, w;
    long p = pos;
    char c;

    while (p < len) {
        c = b[p];
        if (c == '\r') {
            *end = p; p++;
            if (p < len && b[p] == '\n') p++;
            return p;
        }
        if (c == '\n') { *end = p; return p + 1; }
        w = (c == '\t') ? 8 - (col & 7) : 1;
        if (col + w > width) { *end = p; return p; }
        col += w; p++;
    }
    *end = p;
    return p;
}

static void v_ensure(long i)
{
    long e;
    while (vw.n_ls <= i && vw.next_pos < vw.len && vw.n_ls < vw.max_ls) {
        vw.ls[vw.n_ls++] = vw.next_pos;
        vw.next_pos = scan_line(vw.buf, vw.len, vw.next_pos, cols, &e);
    }
}

static int v_at_eof(void)
{
    return (vw.next_pos >= vw.len || vw.n_ls >= vw.max_ls);
}

static void v_goto(long t)
{
    long total;
    if (t < 0) t = 0;
    if (vw.hex) total = (vw.len + vw.bpl - 1) / vw.bpl;
    else {
        v_ensure(t + vw.vis - 1);
        total = v_at_eof() ? vw.n_ls : -1L;
    }
    if (total >= 0 && t > total - vw.vis) t = total - vw.vis;
    if (t < 0) t = 0;
    if (!vw.hex) v_ensure(t + vw.vis - 1);
    vw.top = t;
}

static void text_line(long idx, char *out)
{
    long s, e, p;
    int  col = 0, c;

    if (idx >= vw.n_ls) { out[0] = 0; return; }
    s = vw.ls[idx];
    scan_line(vw.buf, vw.len, s, cols, &e);
    for (p = s; p < e && col < MAXCOL - 9; p++) {
        c = (unsigned char)vw.buf[p];
        if (c == '\t') {
            do { out[col++] = ' '; } while (col & 7);
        } else if (c < 32 || c == 127) out[col++] = '.';
        else out[col++] = (char)c;
    }
    out[col] = 0;
}

static void hex_line(long idx, char *out)
{
    static const char hx[] = "0123456789ABCDEF";
    long off = idx * vw.bpl;
    int  j, c, k = 0;
    long v;

    if (off >= vw.len) { out[0] = 0; return; }
    for (j = 20; j >= 0; j -= 4) out[k++] = hx[(int)((off >> j) & 15)];
    out[k++] = ':'; out[k++] = ' ';
    for (j = 0; j < vw.bpl; j++) {
        v = off + j;
        if (v < vw.len) {
            c = (unsigned char)vw.buf[v];
            out[k++] = hx[(c >> 4) & 15];
            out[k++] = hx[c & 15];
        } else { out[k++] = ' '; out[k++] = ' '; }
        out[k++] = ' ';
    }
    out[k++] = ' ';
    for (j = 0; j < vw.bpl; j++) {
        v = off + j;
        if (v < vw.len) {
            c = (unsigned char)vw.buf[v];
            out[k++] = (c < 32 || c == 127) ? '.' : (char)c;
        }
    }
    out[k] = 0;
}

static const char *vbtn[7] = { "Home", "PgUp", "Up", "Down", "PgDn", "End", "Close" };

static void draw_viewer(int mask)
{
    char b[MAXCOL + 16];
    int  r, k, bw, lo, hi;
    long pos, pct;

    if (mask & D_TITLE) {
        pos = vw.hex ? vw.top * vw.bpl :
              (vw.top < vw.n_ls ? vw.ls[vw.top] : 0L);
        pct = (vw.len > 0) ? (pos * 100L) / vw.len : 0L;
        sprintf(b, " VIEW: %s  %s %s line %ld  %ld%%  (%ld bytes)",
                vw.name, vw.hex ? "[HEX]" : "[TEXT]",
                (vw.fsize > vw.len) ? "[TRUNCATED]" : "",
                vw.top + 1, pct, vw.fsize);
        cell_text(0, 0, cols, b, S_INV);
    }
    if (mask & (D_LEFT | D_ROWS)) {
        lo = (mask & D_LEFT) ? 0 : vrow_lo;
        hi = (mask & D_LEFT) ? vw.vis - 1 : vrow_hi;
        for (r = lo; r <= hi; r++) {
            if (vw.hex) hex_line(vw.top + r, b);
            else text_line(vw.top + r, b);
            cell_text(0, 1 + r, cols, b, 0);
        }
    }
    if (mask & D_BAR) {
        bw = cols / 7;
        cell_text(0, rows - 1, cols, "", 0);
        for (k = 0; k < 7; k++)
            cell_text(k * bw, rows - 1, bw, vbtn[k], S_INV);
    }
}

/*---------------------------------------------------------------*/
/* dialog: layout + drawing                                      */
/*---------------------------------------------------------------*/

static void dlg_layout(void)
{
    int i, w, tw, l, x;

    w = (int)strlen(dlg.title) + 4;
    for (i = 0; i < dlg.nl; i++) {
        l = (int)strlen(dlg.line[i]) + 4;
        if (l > w) w = l;
    }
    tw = 0;
    for (i = 0; i < dlg.nb; i++)
        tw += (int)strlen(dlg.btn[i]) + 4 + (i ? 2 : 0);
    if (tw + 4 > w) w = tw + 4;
    if (dlg.buf && w < 48) w = 48;
    if (w < 30) w = 30;
    if (w > cols - 2) w = cols - 2;

    dlg.wc = w;
    dlg.hr = dlg.list ? dlg.nl + 3 : dlg.nl + 5 + (dlg.buf ? 1 : 0);
    dlg.c0 = (cols - w) / 2;
    dlg.r0 = (rows - dlg.hr) / 2;
    if (dlg.r0 < 0) dlg.r0 = 0;
    dlg.in_row  = 2 + dlg.nl;
    dlg.btn_row = dlg.hr - 2;
    x = (w - tw) / 2;
    for (i = 0; i < dlg.nb; i++) {
        dlg.bc[i] = x;
        dlg.bw[i] = (int)strlen(dlg.btn[i]) + 4;
        x += dlg.bw[i] + 2;
    }
}

static void dlg_rect(int *x, int *y, int *w, int *h)
{
    *x = wx + dlg.c0 * cw - 5;
    *y = wy + dlg.r0 * chh - 5;
    *w = dlg.wc * cw + 10;
    *h = dlg.hr * chh + 10;
}

static void draw_dialog(void)
{
    int  x, y, w, h, i, fw, len, c, pxy[4];
    char t[MAXCOL + 4], ch[2], bt[40];

    x = wx + dlg.c0 * cw;
    y = wy + dlg.r0 * chh;
    w = dlg.wc * cw;
    h = dlg.hr * chh;

    pxy[0] = x - 3;  pxy[1] = y - 3;
    pxy[2] = x + w + 2; pxy[3] = y + h + 2;
    vsf_interior(vh, 1);
    vsf_color(vh, 0);
    vr_recfl(vh, pxy);
    vsf_color(vh, 1);
    vsl_color(vh, 1);
    vsl_type(vh, 1);
    frame(x - 3, y - 3, x + w + 2, y + h + 2);
    frame(x - 1, y - 1, x + w, y + h);

    sprintf(t, " %s", dlg.title);
    cell_text(dlg.c0, dlg.r0, dlg.wc, t, S_INV);

    for (i = 0; i < dlg.nl; i++)
        cell_text(dlg.c0 + 2, dlg.r0 + 2 + i, dlg.wc - 4, dlg.line[i],
                  (dlg.list && i == dlg.sel) ? S_INV : 0);

    if (dlg.buf) {
        fw  = dlg.wc - 4;
        len = (int)strlen(dlg.buf);
        for (i = 0; i < fw && i < MAXCOL; i++) {
            c = dlg.scroll + i;
            t[i] = (c < len) ? dlg.buf[c] : ' ';
        }
        t[i] = 0;
        if (dlg.fresh) {
            cell_text(dlg.c0 + 2, dlg.r0 + dlg.in_row, fw, t, S_INV);
        } else {
            cell_text(dlg.c0 + 2, dlg.r0 + dlg.in_row, fw, t, S_UL);
            ch[0] = (dlg.pos < len) ? dlg.buf[dlg.pos] : ' ';
            ch[1] = 0;
            cell_text(dlg.c0 + 2 + dlg.pos - dlg.scroll,
                      dlg.r0 + dlg.in_row, 1, ch, S_INV);
        }
    }

    for (i = 0; i < dlg.nb; i++) {
        sprintf(bt, "[ %s ]", dlg.btn[i]);
        cell_text(dlg.c0 + dlg.bc[i], dlg.r0 + dlg.btn_row,
                  dlg.bw[i], bt, (i == dlg.sel) ? S_INV : 0);
    }
}

/*---------------------------------------------------------------*/
/* main screen drawing                                           */
/*---------------------------------------------------------------*/

static void draw_title(void)
{
    char b[MAXCOL + 4];
    sprintf(b, " ST Commander %s  -  Tab:panel  Ins:mark  F1/F2:drive  Help:keys",
            VERSION);
    cell_text(0, 0, cols, b, S_INV);
}

static void draw_row(int i, int r)
{
    PANEL *p = &pn[i];
    int    c0, wd, idx, st;
    char   b[PLEN + 16];

    if (r < 0 || r >= rows - 4) return;
    c0 = (i == 0) ? 0 : cols / 2;
    wd = (i == 0) ? cols / 2 - 1 : cols - cols / 2;
    idx = p->top + r;
    if (idx < p->n) {
        fmt_entry(&p->ent[idx], b);
        st = 0;
        if (p->ent[idx].mark) st |= S_IT;
        if (idx == p->cur) st |= (i == act) ? S_INV : S_UL;
        cell_text(c0, 2 + r, wd, b, st);
    } else {
        cell_text(c0, 2 + r, wd, "", 0);
    }
}

static void draw_panel(int i)
{
    PANEL *p = &pn[i];
    int    c0, wd, r, vis, pxy[4];
    char   b[PLEN + 16], h[PLEN + 16];

    c0  = (i == 0) ? 0 : cols / 2;
    wd  = (i == 0) ? cols / 2 - 1 : cols - cols / 2;
    vis = rows - 4;

    sprintf(h, "%c:%s", 'A' + p->drive, p->path);
    shorten(h, wd - 3, b);
    sprintf(h, " %s", b);
    cell_text(c0, 1, wd, h, (i == act) ? S_INV : S_UL);

    for (r = 0; r < vis; r++) draw_row(i, r);
    drawn_top[i] = p->top;
    drawn_cur[i] = p->cur;
    if (i == 0) {                       /* separator in its own cell */
        pxy[0] = wx + (cols / 2 - 1) * cw;
        pxy[1] = wy + chh;
        pxy[2] = pxy[0] + cw - 1;
        pxy[3] = wy + (rows - 2) * chh - 1;
        vsf_color(vh, 0);
        vr_recfl(vh, pxy);
        vsf_color(vh, 1);
        pxy[0] = pxy[2] = wx + (cols / 2 - 1) * cw + cw / 2;
        vsl_color(vh, 1);
        vsl_type(vh, 1);
        v_pline(vh, 2, pxy);
    }
}

static void draw_status(void)
{
    PANEL *p = &pn[act];
    FENT  *e;
    char   b[PLEN * 2], t[80];
    int    cnt;
    long   bytes;
    unsigned int d;

    if (stat_msg[0]) {
        cell_text(0, rows - 2, cols, stat_msg, 0);
        return;
    }
    b[0] = 0;
    if (p->n > 0) {
        e = &p->ent[p->cur];
        d = e->date;
        if (!strcmp(e->name, ".."))
            sprintf(b, " Parent folder");
        else if (e->attr & A_DIR)
            sprintf(b, " %s  <folder>  %02d.%02d.%04d", e->name,
                    (int)(d & 31), (int)((d >> 5) & 15),
                    (int)(1980 + ((d >> 9) & 127)));
        else
            sprintf(b, " %s  %ld bytes  %02d.%02d.%04d", e->name, e->size,
                    (int)(d & 31), (int)((d >> 5) & 15),
                    (int)(1980 + ((d >> 9) & 127)));
    } else {
        strcpy(b, " (empty)");
    }
    count_marks(p, &cnt, &bytes);
    if (cnt > 0) {
        sprintf(t, "   Marked: %d, %ld bytes", cnt, bytes);
        strcat(b, t);
    }
    cell_text(0, rows - 2, cols, b, 0);
}

static void draw_bar(void)
{
    int  k, cwid = cols / 10, nl;
    char num[4];

    cell_text(0, rows - 1, cols, "", 0);
    for (k = 0; k < 10; k++) {
        sprintf(num, "%d", k + 1);
        nl = (int)strlen(num);
        cell_text(k * cwid, rows - 1, nl, num, 0);
        cell_text(k * cwid + nl, rows - 1, cwid - nl, fk[k], S_INV);
    }
}

static void draw_content(int mask)
{
    int k;

    if (vw.on) {
        draw_viewer(mask);
    } else {
        if (mask & D_TITLE) draw_title();
        if (mask & D_LEFT)  draw_panel(0);
        if (mask & D_RIGHT) draw_panel(1);
        if (mask & D_ROWS)
            for (k = 0; k < rq_n; k++)
                draw_row(rq_p[k], rq_i[k] - pn[rq_p[k]].top);
        if (mask & D_STAT)  draw_status();
        if (mask & D_BAR)   draw_bar();
    }
    if (dlg.on && (mask & D_DLG)) draw_dialog();
}

static void refresh_rect(int mask, int rx, int ry, int rw, int rh)
{
    int x, y, w, h, cl[4], ax, ay, bx, by;

    wind_update(BEG_UPDATE);
    graf_mouse(M_OFF, 0L);
    wind_get(win, WF_FIRSTXYWH, &x, &y, &w, &h);
    while (w > 0 && h > 0) {
        ax = (x > rx) ? x : rx;
        ay = (y > ry) ? y : ry;
        bx = (x + w < rx + rw) ? x + w : rx + rw;
        by = (y + h < ry + rh) ? y + h : ry + rh;
        if (bx > ax && by > ay) {
            cl[0] = ax; cl[1] = ay; cl[2] = bx - 1; cl[3] = by - 1;
            vs_clip(vh, 1, cl);
            draw_content(mask);
        }
        wind_get(win, WF_NEXTXYWH, &x, &y, &w, &h);
    }
    vs_clip(vh, 0, cl);
    graf_mouse(M_ON, 0L);
    wind_update(END_UPDATE);
}

static void refresh(int mask)
{
    refresh_rect(mask, wx, wy, ww, whh);
}

static void status(const char *a, const char *b)
{
    char sh[80], cnt[40];
    int  m = cols - 28;

    if (m > 60) m = 60;
    if (m < 20) m = 20;
    shorten(b, m, sh);
    cnt[0] = 0;
    if (op_total > 0) sprintf(cnt, "[%ld/%ld] ", op_cur, op_total);
    sprintf(stat_msg, " %s%s%s", cnt, a, sh);
    refresh(D_STAT);
}

static void do_message(int *m)
{
    switch (m[0]) {
    case WM_REDRAW:
        refresh_rect(D_ALL, m[4], m[5], m[6], m[7]);
        break;
    case WM_TOPPED:
        wind_set(m[3], WF_TOP, 0, 0, 0, 0);
        break;
    default:
        break;
    }
}

/*---------------------------------------------------------------*/
/* event helpers                                                 */
/*---------------------------------------------------------------*/

/*---------------------------------------------------------------*/
/* fast incremental screen update                                */
/*---------------------------------------------------------------*/

static void queue_row(int pan, int idx)
{
    int k;
    for (k = 0; k < rq_n; k++)
        if (rq_p[k] == pan && rq_i[k] == idx) return;
    if (rq_n < 16) {
        rq_p[rq_n] = pan;
        rq_i[rq_n] = idx;
        rq_n++;
    } else {
        dirty |= PD(pan);
    }
    dirty |= D_ROWS;
}

/* Scroll n text rows (first one at cell row r0, columns c0..c0+wd-1) by
   d rows with a screen blit; d > 0 moves the content up.  Only done when
   the whole window is visible.  Returns 1 on success. */
static int blit_rows(int c0, int wd, int r0, int n, int d)
{
    int x, y, w, h, ok, cl[4], pxy[8], ad = (d < 0) ? -d : d;

    if (ad == 0 || ad >= n) return 0;
    wind_update(BEG_UPDATE);
    graf_mouse(M_OFF, 0L);
    wind_get(win, WF_FIRSTXYWH, &x, &y, &w, &h);
    ok = (x == wx && y == wy && w == ww && h == whh);
    if (ok) {
        wind_get(win, WF_NEXTXYWH, &x, &y, &w, &h);
        ok = (w <= 0 || h <= 0);
    }
    if (ok) {
        cl[0] = wx + c0 * cw;
        cl[2] = cl[0] + wd * cw - 1;
        cl[1] = wy + r0 * chh;
        cl[3] = cl[1] + n * chh - 1;
        vs_clip(vh, 1, cl);
        pxy[0] = pxy[4] = cl[0];
        pxy[2] = pxy[6] = cl[2];
        if (d > 0) {
            pxy[1] = cl[1] + ad * chh;  pxy[3] = cl[3];
            pxy[5] = cl[1];             pxy[7] = cl[3] - ad * chh;
        } else {
            pxy[1] = cl[1];             pxy[3] = cl[3] - ad * chh;
            pxy[5] = cl[1] + ad * chh;  pxy[7] = cl[3];
        }
        vro_cpyfm(vh, 3, pxy, &scr_mfdb, &scr_mfdb);
        vs_clip(vh, 0, cl);
    }
    graf_mouse(M_ON, 0L);
    wind_update(END_UPDATE);
    return ok;
}

/* bring the screen up to date with the minimum amount of drawing */
static void flush(void)
{
    int    i, d, k, c0, wd, vis = rows - 4;
    PANEL *p;

    for (i = 0; i < 2; i++) {
        p = &pn[i];
        if (dirty & PD(i)) continue;            /* full redraw pending */
        d = p->top - drawn_top[i];
        if (d != 0) {
            c0 = (i == 0) ? 0 : cols / 2;
            wd = (i == 0) ? cols / 2 - 1 : cols - cols / 2;
            if (d > 3 || d < -3 || !blit_rows(c0, wd, 2, vis, d)) {
                dirty |= PD(i);
                continue;
            }
            if (d > 0)
                for (k = 0; k < d; k++) queue_row(i, p->top + vis - 1 - k);
            else
                for (k = 0; k < -d; k++) queue_row(i, p->top + k);
            drawn_top[i] = p->top;
        }
        if (drawn_cur[i] != p->cur) {
            queue_row(i, drawn_cur[i]);
            queue_row(i, p->cur);
            drawn_cur[i] = p->cur;
        }
    }
    if (dirty) refresh(dirty);
    dirty = 0;
    rq_n = 0;
}

static int get_event(int flags, int clicks, int timer, int *m,
                     int *mx, int *my, int *mb, int *ks, int *key, int *clk)
{
    return evnt_multi(flags, clicks, 1, 1,
                      0, 0, 0, 0, 0,
                      0, 0, 0, 0, 0,
                      m, timer, 0,
                      mx, my, mb, ks, key, clk);
}

static void wait_release(void)
{
    int x, y, b, k;
    for (;;) {
        graf_mkstate(&x, &y, &b, &k);
        if (!(b & 1)) break;
        evnt_timer(20, 0);
    }
}

/*---------------------------------------------------------------*/
/* dialog engine                                                 */
/*---------------------------------------------------------------*/

static void dlg_fix(void)
{
    int fw = dlg.wc - 4;
    if (dlg.pos < dlg.scroll) dlg.scroll = dlg.pos;
    if (dlg.pos >= dlg.scroll + fw) dlg.scroll = dlg.pos - fw + 1;
    if (dlg.scroll < 0) dlg.scroll = 0;
}

static void dlg_redraw(void)
{
    int x, y, w, h;
    dlg_rect(&x, &y, &w, &h);
    refresh_rect(D_DLG, x, y, w, h);
}

/* returns -2 = continue, -1 = cancel, >=0 = button */
static int dlg_key(int key)
{
    int sc = (key >> 8) & 0xFF;
    int as = key & 0xFF;
    int i, len;
    char *b;

    if (sc == 0x01 || sc == 0x61) return -1;               /* Esc, Undo */
    if (sc == 0x1C || sc == 0x72) return dlg.sel;          /* Return    */
    if (dlg.list) {
        if (sc == 0x48) dlg.sel = (dlg.sel + dlg.nl - 1) % dlg.nl;
        else if (sc == 0x50) dlg.sel = (dlg.sel + 1) % dlg.nl;
        else if (sc == 0x47) dlg.sel = 0;
        else {                                  /* drive letter hotkey */
            for (i = 0; i < dlg.nl; i++)
                if (as && uc(as) == uc((unsigned char)dlg.line[i][2])) return i;
            return -2;
        }
        dlg_redraw();
        return -2;
    }
    if (sc == 0x0F) {                                      /* Tab       */
        dlg.sel = (dlg.sel + 1) % dlg.nb;
        dlg_redraw();
        return -2;
    }
    if (dlg.buf) {
        b = dlg.buf;
        len = (int)strlen(b);
        if (sc == 0x0E) {                                  /* Backspace */
            if (dlg.fresh) { b[0] = 0; dlg.pos = 0; dlg.fresh = 0; }
            else if (dlg.pos > 0) {
                memmove(b + dlg.pos - 1, b + dlg.pos, len - dlg.pos + 1);
                dlg.pos--;
            }
        } else if (sc == 0x53) {                           /* Delete    */
            if (dlg.fresh) { b[0] = 0; dlg.pos = 0; dlg.fresh = 0; }
            else if (dlg.pos < len)
                memmove(b + dlg.pos, b + dlg.pos + 1, len - dlg.pos);
        } else if (sc == 0x4B) {                           /* Left      */
            if (dlg.pos > 0) dlg.pos--;
            dlg.fresh = 0;
        } else if (sc == 0x4D) {                           /* Right     */
            if (dlg.pos < len) dlg.pos++;
            dlg.fresh = 0;
        } else if (sc == 0x47) {                           /* Home      */
            dlg.pos = 0; dlg.fresh = 0;
        } else if (as >= 32 && as != 127) {
            if (dlg.fresh) { b[0] = 0; dlg.pos = 0; len = 0; dlg.fresh = 0; }
            if (len < dlg.maxlen - 1) {
                memmove(b + dlg.pos + 1, b + dlg.pos, len - dlg.pos + 1);
                b[dlg.pos] = (char)as;
                dlg.pos++;
            }
        } else {
            return -2;
        }
        dlg_fix();
        dlg_redraw();
        return -2;
    }
    /* no input field: buttons only */
    if (sc == 0x4B) dlg.sel = (dlg.sel + dlg.nb - 1) % dlg.nb;
    else if (sc == 0x4D) dlg.sel = (dlg.sel + 1) % dlg.nb;
    else {
        for (i = 0; i < dlg.nb; i++)
            if (as && uc(as) == uc((unsigned char)dlg.btn[i][0])) return i;
        return -2;
    }
    dlg_redraw();
    return -2;
}

static int dlg_mouse(int mx, int my)
{
    int col, row, i, len;

    if (mx < wx || my < wy) return -2;
    col = (mx - wx) / cw - dlg.c0;
    row = (my - wy) / chh - dlg.r0;
    if (dlg.list) {
        if (row >= 2 && row < 2 + dlg.nl && col >= 0 && col < dlg.wc)
            return row - 2;
        return -2;
    }
    if (row == dlg.btn_row) {
        for (i = 0; i < dlg.nb; i++)
            if (col >= dlg.bc[i] && col < dlg.bc[i] + dlg.bw[i]) return i;
    } else if (dlg.buf && row == dlg.in_row && col >= 2 && col < dlg.wc - 2) {
        len = (int)strlen(dlg.buf);
        dlg.pos = dlg.scroll + col - 2;
        if (dlg.pos > len) dlg.pos = len;
        dlg.fresh = 0;
        dlg_redraw();
    }
    return -2;
}

static int dlg_run(const char *title, const char **lines, int nl,
                   char *inbuf, int maxlen, const char **btns, int nb, int def)
{
    int m[8], mx, my, mb, ks, key, clk, ev, res = -2, i;
    int x, y, w, h;

    flush();
    memset(&dlg, 0, sizeof(dlg));
    dlg.list = dlg_list_req;
    dlg_list_req = 0;
    dlg.title = title;
    if (nl > 26) nl = 26;
    for (i = 0; i < nl; i++) dlg.line[i] = lines[i];
    dlg.nl = nl;
    dlg.buf = inbuf;
    dlg.maxlen = maxlen;
    if (inbuf) { dlg.pos = (int)strlen(inbuf); dlg.fresh = 1; }
    for (i = 0; i < nb && i < MAXBTN; i++) dlg.btn[i] = btns[i];
    dlg.nb = nb;
    dlg.sel = def;
    dlg_layout();
    dlg_fix();
    dlg.on = 1;
    dlg_redraw();

    while (res == -2) {
        ev = get_event(MU_KEYBD | MU_BUTTON | MU_MESAG, 1, 0, m,
                       &mx, &my, &mb, &ks, &key, &clk);
        if (ev & MU_MESAG) do_message(m);
        if (ev & MU_KEYBD) res = dlg_key(key);
        if (res == -2 && (ev & MU_BUTTON)) {
            res = dlg_mouse(mx, my);
            wait_release();
        }
    }
    dlg_rect(&x, &y, &w, &h);
    dlg.on = 0;
    refresh_rect(D_ALL, x, y, w, h);
    return res;
}

static int box2(const char *title, const char *a, const char *b,
                const char **btns, int nb, int def)
{
    const char *l[2];
    int n = 0;
    if (a) l[n++] = a;
    if (b) l[n++] = b;
    return dlg_run(title, l, n, NULL, 0, btns, nb, def);
}

static void say(const char *a, const char *b)
{
    box2("ST Commander", a, b, btn_ok, 1, 0);
}

static void err_box(const char *what, const char *name, long e)
{
    char l1[PLEN], l2[PLEN], sh[60];
    shorten(name, 50, sh);
    sprintf(l1, "%s", what);
    sprintf(l2, "%s: %s (%ld)", sh, err_text(e), e);
    box2("Error", l1, l2, btn_ok, 1, 0);
}

/* returns -1 = abort operation, 1 = skip this item */
static int fail(const char *what, const char *name, long e)
{
    char l1[PLEN], l2[PLEN], sh[60];
    const char *b[2];
    b[0] = "Skip"; b[1] = "Abort";
    shorten(name, 50, sh);
    sprintf(l1, "%s", what);
    sprintf(l2, "%s: %s (%ld)", sh, err_text(e), e);
    return (box2("Error", l1, l2, b, 2, 0) == 0) ? 1 : -1;
}

/*---------------------------------------------------------------*/
/* panel operations                                              */
/*---------------------------------------------------------------*/

static int pidx(const PANEL *p) { return (p == &pn[0]) ? 0 : 1; }

static void panel_read(PANEL *p, const char *sel)
{
    char dir[PLEN + 8];
    int  i, parent;

    dirspec(p, dir);
    parent = (strlen(p->path) > 1);
    p->n = read_dir(dir, p->ent, MAXF, parent, &p->err);
    if (sel && *sel)
        for (i = 0; i < p->n; i++)
            if (!icmp(p->ent[i].name, sel)) { p->cur = i; break; }
    fix_view(p);
}

static void panel_reload(PANEL *p)
{
    char keep[16];
    int  oc = p->cur, ot = p->top;

    keep[0] = 0;
    if (p->n > 0) strcpy(keep, p->ent[p->cur].name);
    p->cur = oc; p->top = ot;
    panel_read(p, keep);
}

static void panel_goto(PANEL *p, int drive, const char *path, const char *sel)
{
    int  od = p->drive, oc = p->cur, ot = p->top;
    char op[PLEN], dir[PLEN + 8];
    long e;

    strcpy(op, p->path);
    p->drive = drive;
    strcpy(p->path, path);
    p->cur = p->top = 0;
    panel_read(p, sel);
    if (p->err) {
        e = p->err;
        dirspec(p, dir);
        p->drive = od;
        strcpy(p->path, op);
        p->cur = oc; p->top = ot;
        panel_read(p, NULL);
        err_box("Cannot read folder", dir, e);
    }
}

static void panel_enter(PANEL *p, const char *name)
{
    char np[PLEN], sel[16], *s;
    int  n;

    sel[0] = 0;
    strcpy(np, p->path);
    if (!strcmp(name, "..")) {
        n = (int)strlen(np);
        if (n <= 1) return;
        np[n - 1] = 0;
        s = strrchr(np, '\\');
        strncpy(sel, s + 1, 13);
        sel[13] = 0;
        s[1] = 0;
    } else {
        if (strlen(np) + strlen(name) + 2 >= PLEN) {
            say("Path too long", NULL);
            return;
        }
        strcat(np, name);
        strcat(np, "\\");
    }
    panel_goto(p, p->drive, np, sel);
    dirty |= PD(pidx(p)) | D_STAT;
}

/* pop-up list of all installed drives; returns drive number or -1 */
static int pick_drive(int cur)
{
    static char txt[26][24];
    const char *ln[26];
    int  dr[26], n = 0, d, sel = 0, r, maxn = rows - 5;
    long map = Drvmap();

    if (maxn > 26) maxn = 26;
    for (d = 0; d < 26 && n < maxn; d++) {
        if (map & (1L << d)) {
            sprintf(txt[n], "  %c:%s", 'A' + d, (d == cur) ? "   <- current" : "");
            ln[n] = txt[n];
            dr[n] = d;
            if (d == cur) sel = n;
            n++;
        }
    }
    if (n == 0) { say("No drives found", NULL); return -1; }
    dlg_list_req = 1;
    r = dlg_run("Select drive", ln, n, NULL, 0, NULL, 0, sel);
    return (r >= 0) ? dr[r] : -1;
}

static void next_drive(int pi)              /* choose drive from the list */
{
    PANEL *p = &pn[pi];
    int    d = pick_drive(p->drive);

    if (d < 0) return;
    if (d == p->drive) panel_reload(p);     /* same drive: re-read (disk change) */
    else panel_goto(p, d, "\\", NULL);
    dirty |= PD(pi) | D_STAT;
}

static void toggle_mark(PANEL *p, int i)
{
    if (i < 0 || i >= p->n) return;
    if (!strcmp(p->ent[i].name, "..")) return;
    p->ent[i].mark ^= 1;
}

static void invert_marks(PANEL *p)
{
    int i;
    for (i = 0; i < p->n; i++)
        if (!(p->ent[i].attr & A_DIR)) p->ent[i].mark ^= 1;
}

static void unmark_all(PANEL *p)
{
    int i;
    for (i = 0; i < p->n; i++) p->ent[i].mark = 0;
}

/* targets of an operation: marked entries, or the entry under the cursor */
static int collect(PANEL *p, int *idx, int max)
{
    int i, n = 0;
    for (i = 0; i < p->n; i++)
        if (p->ent[i].mark && n < max) idx[n++] = i;
    if (n == 0 && p->n > 0 && strcmp(p->ent[p->cur].name, ".."))
        idx[n++] = p->cur;
    return n;
}

/*---------------------------------------------------------------*/
/* viewer: loading + event loop                                  */
/*---------------------------------------------------------------*/

static void view_move(int a)
{
    switch (a) {
    case 0: v_goto(0L); break;
    case 1: v_goto(vw.top - (vw.vis - 1)); break;
    case 2: v_goto(vw.top - 1); break;
    case 3: v_goto(vw.top + 1); break;
    case 4: v_goto(vw.top + (vw.vis - 1)); break;
    case 5:
        if (vw.hex) v_goto((vw.len + vw.bpl - 1) / vw.bpl);
        else { v_ensure(vw.max_ls); v_goto(vw.n_ls); }
        break;
    default: break;
    }
}

static void view_action(int a)
{
    long old = vw.top, dl;
    int  d;

    view_move(a);
    dl = vw.top - old;
    if (dl == 0L) return;
    if (dl >= -3L && dl <= 3L) {
        d = (int)dl;
        if (blit_rows(0, cols, 1, vw.vis, d)) {
            if (d > 0) { vrow_lo = vw.vis - d; vrow_hi = vw.vis - 1; }
            else       { vrow_lo = 0;          vrow_hi = -d - 1;    }
            refresh(D_TITLE | D_ROWS);
            return;
        }
    }
    refresh(D_TITLE | D_LEFT);
}

static int view_key(int key, int ks)
{
    int sc = (key >> 8) & 0xFF, as = key & 0xFF;

    (void)ks;
    switch (sc) {
    case 0x01: case 0x61: case 0x44: return 1;         /* Esc Undo F10 */
    case 0x48: view_action(2); break;                  /* Up   */
    case 0x50: view_action(3); break;                  /* Down */
    case 0x4B: case 0x0E: view_action(1); break;       /* Left, Backspace */
    case 0x4D: case 0x39: case 0x1C: case 0x72:
               view_action(4); break;                  /* Right, Space, Return */
    case 0x47: view_action(0); break;                  /* Home */
    default:
        switch (uc(as)) {
        case 'Q': return 1;
        case 'E': view_action(5); break;
        case 'T': view_action(0); break;
        case 'B': view_action(1); break;
        case 'F': view_action(4); break;
        default: return 0;
        }
    }
    return 0;
}

static int view_click(int mx, int my)
{
    int row, col, bw, a, x, y, b, k;

    if (mx < wx || my < wy) return 0;
    row = (my - wy) / chh;
    col = (mx - wx) / cw;
    if (row != rows - 1) { wait_release(); return 0; }
    bw = cols / 7;
    a = col / bw;
    if (a > 6) a = 6;
    if (a == 6) { wait_release(); return 1; }
    view_action(a);
    if (a >= 1 && a <= 4) {                         /* auto repeat */
        evnt_timer(350, 0);
        for (;;) {
            graf_mkstate(&x, &y, &b, &k);
            if (!(b & 1)) break;
            view_action(a);
            evnt_timer(60, 0);
        }
    } else wait_release();
    return 0;
}

static void view_file(const char *path, const char *name)
{
    int   fh, i, c, done = 0, ev, m[8], mx, my, mb, ks, key, clk;
    long  size, cap, got, r, nb, ctrl = 0;
    char *buf = NULL;
    int   nul = 0;

    flush();
    status("Loading ", path);
    fh = Fopen(path, 0);
    if (fh < 0) { err_box("Cannot open file", path, (long)fh); return; }
    size = Fseek(0L, fh, 2);
    Fseek(0L, fh, 0);
    if (size < 0L) size = 0L;
    if (size == 0L) {
        Fclose(fh);
        say("The file is empty.", NULL);
        return;
    }
    cap = size;
    if (cap > VIEW_MAX) cap = VIEW_MAX;
    for (;;) {
        buf = (char *)malloc((unsigned long)cap + 1UL);
        if (buf || cap < 1024L) break;
        cap /= 2L;
    }
    if (!buf) { Fclose(fh); say("Out of memory", NULL); return; }
    got = 0L;
    while (got < cap) {
        r = Fread(fh, cap - got, buf + got);
        if (r <= 0L) break;
        got += r;
    }
    Fclose(fh);

    memset(&vw, 0, sizeof(vw));
    vw.buf = buf;
    vw.len = got;
    vw.fsize = size;
    strncpy(vw.name, name, 15);
    vw.vis = rows - 2;

    nb = (got < 1024L) ? got : 1024L;
    for (i = 0; i < (int)nb; i++) {
        c = (unsigned char)buf[i];
        if (c == 0) nul = 1;
        else if (c < 32 && c != '\t' && c != '\r' && c != '\n' && c != 12) ctrl++;
    }
    vw.hex = (nul || ctrl * 20L > nb) ? 1 : 0;

    if (vw.hex) {
        vw.bpl = (cols - 9) / 4;
        if (vw.bpl > 16) vw.bpl = 16;
        vw.bpl &= ~3;
        if (vw.bpl < 4) vw.bpl = 4;
    } else {
        vw.max_ls = VIEW_LINES;
        for (;;) {
            vw.ls = (long *)malloc((unsigned long)vw.max_ls * 4UL);
            if (vw.ls || vw.max_ls < 256L) break;
            vw.max_ls /= 2L;
        }
        if (!vw.ls) {
            free(buf);
            memset(&vw, 0, sizeof(vw));
            say("Out of memory", NULL);
            return;
        }
    }
    v_goto(0L);
    vw.on = 1;
    stat_msg[0] = 0;
    refresh(D_ALL);

    while (!done) {
        ev = get_event(MU_KEYBD | MU_BUTTON | MU_MESAG, 1, 0, m,
                       &mx, &my, &mb, &ks, &key, &clk);
        if (ev & MU_MESAG) do_message(m);
        if (ev & MU_KEYBD) done = view_key(key, ks);
        if (!done && (ev & MU_BUTTON)) done = view_click(mx, my);
    }
    vw.on = 0;
    if (vw.ls) free(vw.ls);
    free(vw.buf);
    memset(&vw, 0, sizeof(vw));
    refresh(D_ALL);
}

/*---------------------------------------------------------------*/
/* file operations                                               */
/*---------------------------------------------------------------*/

static int abort_pressed(void)
{
    long k;
    if (Cconis()) {
        k = Crawcin();
        if ((k & 0xFFL) == 27L) return 1;
    }
    return 0;
}

static int io_alloc(void)
{
    iosize = 32768L;
    iobuf = NULL;
    while (iosize >= 512L) {
        iobuf = (char *)malloc((unsigned long)iosize);
        if (iobuf) return 1;
        iosize /= 2L;
    }
    say("Out of memory", NULL);
    return 0;
}

static void io_free(void)
{
    if (iobuf) free(iobuf);
    iobuf = NULL;
}

static void op_step(void)
{
    op_cur++;
    if (op_cur > op_total) op_total = op_cur;
}

/* number of files in a folder tree (path without trailing backslash) */
static long count_tree(const char *path)
{
    FENT *list;
    char  sub[PLEN + 16], dir[PLEN + 16];
    int   n, i;
    long  err, total = 0L;

    if (strlen(path) > PLEN - 20) return 0L;
    list = (FENT *)malloc((unsigned long)MAXF * sizeof(FENT));
    if (!list) return 0L;
    sprintf(dir, "%s\\", path);
    n = read_dir(dir, list, MAXF, 0, &err);
    if (!err) {
        for (i = 0; i < n; i++) {
            if (list[i].attr & A_DIR) {
                sprintf(sub, "%s\\%s", path, list[i].name);
                total += count_tree(sub);
            } else total++;
        }
    }
    free(list);
    return total;
}

/* count all files of the selected items (recursively) -> op_total */
static void count_targets(PANEL *s, int n)
{
    int  i;
    long sum = 0L;
    char path[PLEN + 16];

    op_cur = 0L;
    op_total = 0L;
    for (i = 0; i < n; i++) {
        if (s->ent[tgt[i]].attr & A_DIR) {
            make_full(s, s->ent[tgt[i]].name, path);
            status("Counting files in ", path);
            tgt_cnt[i] = count_tree(path);
        } else {
            tgt_cnt[i] = 1L;
        }
        sum += tgt_cnt[i];
    }
    op_total = sum;
}

/* 0 = Replace, 1 = All, 2 = Skip, -1 = abort */
static int ask_overwrite(const char *dst)
{
    char sh[60];
    const char *b[3];
    b[0] = "Replace"; b[1] = "All"; b[2] = "Skip";
    shorten(dst, 50, sh);
    return box2("File exists", sh, "Overwrite this file?", b, 3, 0);
}

/* returns 0 ok, 1 skipped, -1 abort */
static int copy_file(const char *src, const char *dst)
{
    int      hs, hd, a, abrt;
    long     n, w, e;
    DOSTIME  dt;

    if (icmp(src, dst) == 0) {
        say("Cannot copy a file onto itself:", src);
        return -1;
    }
    op_step();
    status("Copying ", src);
    if (path_exists(dst)) {
        if (ow_mode == 2) return 1;
        if (ow_mode == 0) {
            a = ask_overwrite(dst);
            if (a < 0) return -1;
            if (a == 1) ow_mode = 1;
            else if (a == 2) return 1;
        }
        Fattrib(dst, 1, 0);
    }
    hs = Fopen(src, 0);
    if (hs < 0) return fail("Cannot open", src, (long)hs);
    hd = Fcreate(dst, 0);
    if (hd < 0) {
        Fclose(hs);
        return fail("Cannot create", dst, (long)hd);
    }
    Fdatime(&dt, hs, 0);
    e = 0L; abrt = 0;
    for (;;) {
        n = Fread(hs, iosize, iobuf);
        if (n < 0L) { e = n; break; }
        if (n == 0L) break;
        w = Fwrite(hd, n, iobuf);
        if (w < 0L) { e = w; break; }
        if (w != n) { e = -100L; break; }
        if (abort_pressed()) { abrt = 1; break; }
    }
    if (!e && !abrt) Fdatime(&dt, hd, 1);
    Fclose(hd);
    Fclose(hs);
    if (e || abrt) {
        Fdelete(dst);
        if (abrt) return -1;
        return fail("Error while copying", src, e);
    }
    return 0;
}

/* src, dst: folder names without trailing backslash. 0 ok, 1 incomplete, -1 abort */
static int copy_tree(const char *src, const char *dst)
{
    FENT *list;
    char  s2[PLEN + 16], s3[PLEN + 16], d3[PLEN + 16];
    int   n, i, r = 0, res = 0, tr;
    long  err, e;
    int   l;

    if (strlen(src) > PLEN - 20 || strlen(dst) > PLEN - 20) {
        say("Path too long", NULL);
        return 1;
    }
    l = (int)strlen(src);
    if (icmpn(dst, src, l) == 0 && (dst[l] == '\\' || dst[l] == 0)) {
        say("Cannot copy a folder into itself", NULL);
        return -1;
    }
    if (!path_exists(dst)) {
        e = Dcreate(dst);
        if (e < 0L) return fail("Cannot create folder", dst, e);
    }
    status("Copying ", src);
    list = (FENT *)malloc((unsigned long)MAXF * sizeof(FENT));
    if (!list) { say("Out of memory", NULL); return -1; }
    sprintf(s2, "%s\\", src);
    n = read_dir(s2, list, MAXF, 0, &err);
    tr = trunc_flag;
    if (err) {
        free(list);
        return fail("Cannot read folder", src, err);
    }
    if (tr) {
        say("Folder has too many entries;", "some files will not be copied.");
        res = 1;
    }
    for (i = 0; i < n; i++) {
        sprintf(s3, "%s\\%s", src, list[i].name);
        sprintf(d3, "%s\\%s", dst, list[i].name);
        if (list[i].attr & A_DIR) r = copy_tree(s3, d3);
        else r = copy_file(s3, d3);
        if (r < 0) break;
        if (r > 0) res = 1;
    }
    free(list);
    return (r < 0) ? -1 : res;
}

/* path = folder without trailing backslash. 0 ok, 1 not removed, -1 abort */
static int delete_tree(const char *path)
{
    FENT *list;
    char  sub[PLEN + 16], dir[PLEN + 16];
    int   n, i, progress, r, res = 0, pass, tr;
    long  err, e;

    if (strlen(path) > PLEN - 20) { say("Path too long", NULL); return 1; }
    list = (FENT *)malloc((unsigned long)MAXF * sizeof(FENT));
    if (!list) { say("Out of memory", NULL); return -1; }
    sprintf(dir, "%s\\", path);

    for (pass = 0; pass < 1000; pass++) {
        n = read_dir(dir, list, MAXF, 0, &err);
        tr = trunc_flag;
        if (err || n == 0) break;
        progress = 0;
        for (i = 0; i < n; i++) {
            sprintf(sub, "%s\\%s", path, list[i].name);
            if (list[i].attr & A_DIR) {
                r = delete_tree(sub);
                if (r < 0) { free(list); return -1; }
                if (r == 0) progress++; else res = 1;
            } else {
                if (op_count_del) op_step();
                status("Deleting ", sub);
                Fattrib(sub, 1, 0);
                e = Fdelete(sub);
                if (e < 0L) {
                    if (fail("Cannot delete", sub, e) < 0) {
                        free(list);
                        return -1;
                    }
                    res = 1;
                } else progress++;
            }
            if (abort_pressed()) { free(list); return -1; }
        }
        if (!(tr && progress > 0)) break;
    }
    free(list);
    if (res) return 1;
    status("Deleting ", path);
    e = Ddelete(path);
    if (e < 0L) return fail("Cannot remove folder", path, e);
    return 0;
}

/* resolve user text to a full path; returns 1 if it denotes a folder
   (out then ends with a backslash) */
static int resolve_dest(const char *in, const PANEL *base, char *out)
{
    char t[PLEN + 8];
    int  len;

    strncpy(t, in, PLEN - 1);
    t[PLEN - 1] = 0;
    trim(t);
    str_upper(t);
    if (t[0] && t[1] == ':') strcpy(out, t);
    else if (t[0] == '\\') sprintf(out, "%c:%s", 'A' + base->drive, t);
    else sprintf(out, "%c:%s%s", 'A' + base->drive, base->path, t);
    len = (int)strlen(out);
    if (len == 2 && out[1] == ':') { strcat(out, "\\"); return 1; }
    if (len > 0 && out[len - 1] == '\\') return 1;
    if (is_dirpath(out)) { strcat(out, "\\"); return 1; }
    return 0;
}

/* make sure a destination folder (with trailing '\') exists */
static int ensure_dir(const char *dirslash)
{
    char t[PLEN + 8];
    int  n;
    long e;

    strcpy(t, dirslash);
    n = (int)strlen(t);
    if (n > 3 && t[n - 1] == '\\') t[n - 1] = 0;
    if (path_exists(t)) return 1;
    e = Dcreate(t);
    if (e < 0L) { err_box("Cannot create folder", t, e); return 0; }
    return 1;
}

static void after_op(void)
{
    op_total = 0;
    panel_reload(&pn[0]);
    panel_reload(&pn[1]);
    stat_msg[0] = 0;
    refresh(D_ALL);
}

static void cmd_copy(void)
{
    PANEL *s = &pn[act], *d = &pn[1 - act];
    int    n, i, r, isdir;
    char   in[PLEN], dest[PLEN + 8], src[PLEN + 16], dst[PLEN + 16], l1[PLEN];
    const char *b[2], *l[1];
    FENT  *e;

    b[0] = "Copy"; b[1] = "Cancel";
    n = collect(s, tgt, MAXF);
    if (n == 0) { strcpy(stat_msg, " Nothing to copy"); dirty |= D_STAT; return; }
    sprintf(in, "%c:%s", 'A' + d->drive, d->path);
    if (n == 1) sprintf(l1, "Copy %s to:", s->ent[tgt[0]].name);
    else        sprintf(l1, "Copy %d items to:", n);
    l[0] = l1;
    r = dlg_run("Copy", l, 1, in, PLEN - 10, b, 2, 0);
    if (r != 0) return;
    trim(in);
    if (!in[0]) return;
    isdir = resolve_dest(in, s, dest);
    if (!isdir && n > 1) { say("Destination must be a folder", NULL); return; }
    if (isdir) {
        if (!ensure_dir(dest)) return;
        {   char sd[PLEN + 8];
            dirspec(s, sd);
            if (icmp(sd, dest) == 0) {
                say("Source and destination are the same", NULL);
                return;
            }
        }
    }
    if (!io_alloc()) return;
    ow_mode = 0;
    op_count_del = 0;
    count_targets(s, n);
    for (i = 0; i < n; i++) {
        e = &s->ent[tgt[i]];
        make_full(s, e->name, src);
        if (isdir) sprintf(dst, "%s%s", dest, e->name);
        else strcpy(dst, dest);
        if (e->attr & A_DIR) r = copy_tree(src, dst);
        else r = copy_file(src, dst);
        if (r < 0) break;
    }
    io_free();
    after_op();
}

static int move_item(const char *src, const char *dst, int isdir)
{
    long e;
    int  r, a, l, same;
    char sh[60];

    if (icmp(src, dst) == 0) return 0;
    l = (int)strlen(src);
    if (isdir && icmpn(dst, src, l) == 0 && dst[l] == '\\') {
        say("Cannot move a folder into itself", NULL);
        return -1;
    }
    if (path_exists(dst)) {
        if (isdir || is_dirpath(dst)) {
            shorten(dst, 50, sh);
            say("Target already exists:", sh);
            return 1;
        }
        if (ow_mode == 2) return 1;
        if (ow_mode == 0) {
            a = ask_overwrite(dst);
            if (a < 0) return -1;
            if (a == 1) ow_mode = 1;
            else if (a == 2) return 1;
        }
        Fattrib(dst, 1, 0);
        Fdelete(dst);
    }
    same = (uc((unsigned char)src[0]) == uc((unsigned char)dst[0]));
    if (same && !isdir) op_step();
    status("Moving ", src);
    if (same) {
        e = Frename(0, (char *)src, (char *)dst);
        if (e == 0L) {
            if (isdir) {                 /* whole folder moved in one go */
                op_cur += cur_item_cnt;
                if (op_cur > op_total) op_total = op_cur;
            }
            return 0;
        }
        if (!isdir) return fail("Cannot rename", src, e);
        /* folders: fall through to copy + delete */
    }
    if (isdir) r = copy_tree(src, dst);
    else r = copy_file(src, dst);
    if (r != 0) return r;
    if (isdir) return delete_tree(src);
    Fattrib(src, 1, 0);
    e = Fdelete(src);
    if (e < 0L) return fail("Cannot delete source", src, e);
    return 0;
}

static void cmd_move(void)
{
    PANEL *s = &pn[act], *d = &pn[1 - act];
    int    n, i, r, isdir = 0, ren = 0;
    char   in[PLEN], dest[PLEN + 8], src[PLEN + 16], dst[PLEN + 16], l1[PLEN];
    const char *b[2], *l[1];
    FENT  *e;

    b[0] = "OK"; b[1] = "Cancel";
    n = collect(s, tgt, MAXF);
    if (n == 0) { strcpy(stat_msg, " Nothing to rename"); dirty |= D_STAT; return; }
    if (n == 1) {
        e = &s->ent[tgt[0]];
        strcpy(in, e->name);
        sprintf(l1, "Rename / move %s to:", e->name);
    } else {
        sprintf(in, "%c:%s", 'A' + d->drive, d->path);
        sprintf(l1, "Move %d items to:", n);
    }
    l[0] = l1;
    r = dlg_run("Rename / Move", l, 1, in, PLEN - 10, b, 2, 0);
    if (r != 0) return;
    trim(in);
    if (!in[0]) return;

    if (n == 1 && !strchr(in, '\\') && !strchr(in, ':')) {
        str_upper(in);
        dirspec(s, dst);
        strcat(dst, in);
        ren = 1;
    } else {
        isdir = resolve_dest(in, s, dest);
        if (!isdir && n > 1) { say("Destination must be a folder", NULL); return; }
        if (isdir && !ensure_dir(dest)) return;
    }
    if (!io_alloc()) return;
    ow_mode = 0;
    op_count_del = 0;
    count_targets(s, n);
    for (i = 0; i < n; i++) {
        e = &s->ent[tgt[i]];
        cur_item_cnt = tgt_cnt[i];
        make_full(s, e->name, src);
        if (!ren) {
            if (isdir) sprintf(dst, "%s%s", dest, e->name);
            else strcpy(dst, dest);
        }
        r = move_item(src, dst, (e->attr & A_DIR) != 0);
        if (r < 0) break;
    }
    io_free();
    after_op();
}

static void cmd_delete(void)
{
    PANEL *s = &pn[act];
    int    n, i, r, hasdir = 0;
    char   l1[PLEN], path[PLEN + 16];
    const char *b[2];
    long   e;
    FENT  *f;

    b[0] = "Delete"; b[1] = "Cancel";
    n = collect(s, tgt, MAXF);
    if (n == 0) { strcpy(stat_msg, " Nothing to delete"); dirty |= D_STAT; return; }
    for (i = 0; i < n; i++)
        if (s->ent[tgt[i]].attr & A_DIR) hasdir = 1;
    if (n == 1) sprintf(l1, "Delete %s ?", s->ent[tgt[0]].name);
    else        sprintf(l1, "Delete %d marked items ?", n);
    r = box2("Delete", l1,
             hasdir ? "Folders are deleted WITH their contents!" : NULL,
             b, 2, 1);
    if (r != 0) return;
    op_count_del = 1;
    count_targets(s, n);
    for (i = 0; i < n; i++) {
        f = &s->ent[tgt[i]];
        make_full(s, f->name, path);
        if (f->attr & A_DIR) {
            r = delete_tree(path);
        } else {
            op_step();
            status("Deleting ", path);
            Fattrib(path, 1, 0);
            e = Fdelete(path);
            r = (e < 0L) ? fail("Cannot delete", path, e) : 0;
        }
        if (r < 0) break;
    }
    after_op();
}

static void cmd_mkdir(void)
{
    PANEL *p = &pn[act];
    char   in[PLEN], path[PLEN + 8], sel[16], *s;
    int    r, n;
    long   e;
    const char *b[2], *l[1];

    b[0] = "OK"; b[1] = "Cancel";
    l[0] = "Name of the new folder:";
    in[0] = 0;
    r = dlg_run("Create folder", l, 1, in, 60, b, 2, 0);
    if (r != 0) return;
    trim(in);
    if (!in[0]) return;
    resolve_dest(in, p, path);
    n = (int)strlen(path);
    while (n > 3 && path[n - 1] == '\\') path[--n] = 0;
    e = Dcreate(path);
    if (e < 0L) { err_box("Cannot create folder", path, e); return; }
    s = strrchr(path, '\\');
    sel[0] = 0;
    if (s) { strncpy(sel, s + 1, 13); sel[13] = 0; }
    panel_read(p, sel);
    panel_reload(&pn[1 - act]);
    stat_msg[0] = 0;
    refresh(D_ALL);
}

static void cmd_mark(int on)
{
    PANEL *p = &pn[act];
    char   pat[40], l1[80];
    int    i, r, cnt = 0;
    const char *b[2], *l[1];

    b[0] = "OK"; b[1] = "Cancel";
    l[0] = "File mask (e.g. *.TXT or A*.*):";
    strcpy(pat, "*.*");
    r = dlg_run(on ? "Mark files" : "Unmark files", l, 1, pat, 36, b, 2, 0);
    if (r != 0) return;
    trim(pat);
    if (!pat[0]) return;
    for (i = 0; i < p->n; i++) {
        if (p->ent[i].attr & A_DIR) continue;
        if (!strcmp(pat, "*.*") || wild(pat, p->ent[i].name)) {
            p->ent[i].mark = (char)on;
            cnt++;
        }
    }
    sprintf(l1, " %d file(s) %s", cnt, on ? "marked" : "unmarked");
    strcpy(stat_msg, l1);
    dirty |= PD(act) | D_STAT;
}

static void cmd_help(void)
{
    static const char *h[14] = {
        "Tab          switch panel",
        "Up / Down    move cursor",
        "Left / Right page up / page down",
        "Home         first entry (Shift+Home: last)",
        "Return       enter folder / run PRG APP TOS TTP GTP",
        "Backspace    parent folder",
        "Ins / Space  mark / unmark and move down",
        "+  -  *      mark, unmark by mask / invert",
        "Undo         unmark all",
        "F1 / F2      drive list for left / right panel",
        "F3 View file   F4 Mark   F5 Copy   F6 Rename/Move",
        "F7 MkDir  F8 or Del Delete   F9 Invert  F10 Quit",
        "Mouse: click = select, double-click = open,",
        "right button (drag) = mark, click on F-key bar."
    };
    dlg_run("ST Commander " VERSION " - keys", h, 14, NULL, 0, btn_ok, 1, 0);
}

static int cmd_quit(void)
{
    const char *b[2];
    b[0] = "Yes"; b[1] = "No";
    return box2("Quit", "Leave ST Commander?", NULL, b, 2, 0) == 0;
}

/* ---- running programs ---- */

static const char *file_ext(const char *name)
{
    const char *e = strrchr(name, '.');
    return e ? e + 1 : "";
}

static int is_exec(const char *name)
{
    const char *e = file_ext(name);
    return (!icmp(e, "PRG") || !icmp(e, "APP") || !icmp(e, "TOS") ||
            !icmp(e, "TTP") || !icmp(e, "GTP"));
}

static int is_text_prog(const char *name)      /* TOS / TTP: text mode */
{
    const char *e = file_ext(name);
    return (!icmp(e, "TOS") || !icmp(e, "TTP"));
}

static int needs_args(const char *name)        /* TTP / GTP: take parameters */
{
    const char *e = file_ext(name);
    return (!icmp(e, "TTP") || !icmp(e, "GTP"));
}

static void run_program(PANEL *p, const char *name)
{
    char full[PLEN + 16], args[PLEN], tail[132], cwd[PLEN], dpath[PLEN], l1[PLEN];
    int  olddrv, text, n;
    long r;
    const char *b[2], *l[1];

    b[0] = "OK"; b[1] = "Cancel";
    make_full(p, name, full);
    args[0] = 0;
    if (needs_args(name)) {
        sprintf(l1, "Command line for %s:", name);
        l[0] = l1;
        if (dlg_run("Run program", l, 1, args, 100, b, 2, 0) != 0) return;
        trim(args);
    }
    if (strlen(args) > 124) args[124] = 0;
    tail[0] = (char)strlen(args);
    strcpy(tail + 1, args);
    text = is_text_prog(name);

    flush();
    olddrv = Dgetdrv();
    Dgetpath(cwd, 0);
    if (cwd[0] == 0) strcpy(cwd, "\\");
    Dsetdrv(p->drive);                  /* program starts in its own folder */
    strcpy(dpath, p->path);
    n = (int)strlen(dpath);
    if (n > 1) dpath[n - 1] = 0;
    Dsetpath(dpath);

    if (text) {
        graf_mouse(M_OFF, 0L);
        v_enter_cur(vh);                /* switch to text screen */
    }
    r = Pexec(0, full, tail, NULL);
    if (text) {
        Cconws("\r\n[ Press any key to return ]");
        Cnecin();
        v_exit_cur(vh);
        graf_mouse(M_ON, 0L);
    }

    Dsetdrv(olddrv);
    Dsetpath(cwd);
    vswr_mode(vh, 1);                   /* restore our VDI text state */
    vst_color(vh, 1);
    vst_effects(vh, 0);
    vsf_interior(vh, 1);
    vsf_color(vh, 1);
    cur_eff = 0;
    cur_inv = 0;
    graf_mouse(ARROW, 0L);
    if (r <= -32L && r >= -67L)         /* GEMDOS error, not an exit code */
        err_box("Cannot run program", full, r);
    after_op();                         /* files may have changed */
}

/* F3: view a file (folders are entered) */
static void view_item(void)
{
    PANEL *p = &pn[act];
    FENT  *e;
    char   full[PLEN + 16];

    if (p->n == 0) return;
    e = &p->ent[p->cur];
    if (e->attr & A_DIR) panel_enter(p, e->name);
    else {
        make_full(p, e->name, full);
        view_file(full, e->name);
    }
}

/* Return / double-click: enter folder or run program */
static void activate_item(void)
{
    PANEL *p = &pn[act];
    FENT  *e;

    if (p->n == 0) return;
    e = &p->ent[p->cur];
    if (e->attr & A_DIR) panel_enter(p, e->name);
    else if (is_exec(e->name)) run_program(p, e->name);
    else {
        strcpy(stat_msg, " Not a program - press F3 to view this file");
        dirty |= D_STAT;
    }
}

/*---------------------------------------------------------------*/
/* keyboard / mouse input                                        */
/*---------------------------------------------------------------*/

static void set_cur(PANEL *p, int idx)
{
    p->cur = idx;
    fix_view(p);
    dirty |= D_STAT;
}

static void do_fkey(int k)
{
    switch (k) {
    case 0: next_drive(0); break;
    case 1: next_drive(1); break;
    case 2: view_item(); break;
    case 3: cmd_mark(1); break;
    case 4: cmd_copy(); break;
    case 5: cmd_move(); break;
    case 6: cmd_mkdir(); break;
    case 7: cmd_delete(); break;
    case 8: invert_marks(&pn[act]); dirty |= PD(act) | D_STAT; break;
    default: break;
    }
}

/* returns 1 to quit */
static int handle_key(int key, int ks)
{
    int    sc = (key >> 8) & 0xFF, as = key & 0xFF, vis = rows - 4;
    PANEL *p = &pn[act];

    stat_msg[0] = 0;
    dirty |= D_STAT;

    switch (sc) {
    case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
    case 0x40: case 0x41: case 0x42: case 0x43:
        do_fkey(sc - 0x3B);
        return 0;
    case 0x44: return cmd_quit();
    case 0x53: do_fkey(7); return 0;                     /* Delete  */
    case 0x0F: act = 1 - act; dirty |= D_PANELS; return 0;
    case 0x48: set_cur(p, p->cur - 1); return 0;
    case 0x50: set_cur(p, p->cur + 1); return 0;
    case 0x4B: set_cur(p, p->cur - (vis - 1)); return 0;
    case 0x4D: set_cur(p, p->cur + (vis - 1)); return 0;
    case 0x47: set_cur(p, (ks & 3) ? p->n - 1 : 0); return 0;
    case 0x52: case 0x39:                                /* Ins, Space */
        toggle_mark(p, p->cur);
        queue_row(act, p->cur);
        set_cur(p, p->cur + 1);
        return 0;
    case 0x1C: case 0x72: activate_item(); return 0;
    case 0x0E: panel_enter(p, ".."); return 0;
    case 0x61: unmark_all(p); dirty |= PD(act); return 0;
    case 0x62: cmd_help(); return 0;
    default: break;
    }
    switch (as) {
    case '+': cmd_mark(1); break;
    case '-': cmd_mark(0); break;
    case '*': invert_marks(p); dirty |= PD(act); break;
    default: break;
    }
    return 0;
}

static void click_main(int mx, int my, int ks, int clicks)
{
    int    col, row, pi, k, idx, c0;
    PANEL *p;

    if (mx < wx || my < wy) return;
    col = (mx - wx) / cw;
    row = (my - wy) / chh;
    stat_msg[0] = 0;
    dirty |= D_STAT;

    if (row == rows - 1) {
        k = col / (cols / 10);
        if (k > 9) k = 9;
        if (k == 9) { if (cmd_quit()) { dirty = -1; } }
        else do_fkey(k);
        return;
    }
    if (row < 1 || row > rows - 3) return;
    pi = (col < cols / 2) ? 0 : 1;
    p = &pn[pi];
    if (pi != act) { act = pi; dirty |= D_PANELS; }
    c0 = (pi == 0) ? 0 : cols / 2;

    if (row == 1) {                              /* header line */
        if (col - c0 < 3) next_drive(pi);
        else panel_enter(p, "..");
        return;
    }
    idx = p->top + row - 2;
    if (idx >= p->n) return;
    set_cur(p, idx);
    if (ks & 7) {                                /* Shift / Ctrl */
        toggle_mark(p, idx);
        queue_row(pi, idx);
    } else if (clicks >= 2) {
        activate_item();
    }
}

static int hit_panel(int mx, int my, int *pi, int *idx)
{
    int col, row;

    if (mx < wx || my < wy) return 0;
    col = (mx - wx) / cw;
    row = (my - wy) / chh;
    if (row < 2 || row > rows - 3 || col >= cols) return 0;
    *pi  = (col < cols / 2) ? 0 : 1;
    *idx = pn[*pi].top + row - 2;
    if (*idx >= pn[*pi].n) return 0;
    return 1;
}

/* right mouse button: toggle mark, drag to mark / unmark a range */
static void poll_right(void)
{
    int    mx, my, mb, ks, pi, idx, j, lo, hi;
    PANEL *p;

    graf_mkstate(&mx, &my, &mb, &ks);
    if (!(mb & 2)) { rb_down = 0; rb_pan = -1; return; }

    if (!rb_down) {
        rb_down = 1;
        rb_pan = -1;
        if (hit_panel(mx, my, &pi, &idx)) {
            p = &pn[pi];
            if (pi != act) { act = pi; dirty |= D_PANELS; }
            p->cur = idx;
            if (strcmp(p->ent[idx].name, "..")) {
                rb_mode = !p->ent[idx].mark;
                p->ent[idx].mark = (char)rb_mode;
                rb_pan = pi;
                rb_idx = idx;
            }
            if (rb_pan >= 0) queue_row(pi, idx);
            stat_msg[0] = 0;
            dirty |= D_STAT;
        }
    } else if (rb_pan >= 0) {
        if (hit_panel(mx, my, &pi, &idx) && pi == rb_pan && idx != rb_idx) {
            p = &pn[pi];
            lo = (idx < rb_idx) ? idx : rb_idx;
            hi = (idx < rb_idx) ? rb_idx : idx;
            for (j = lo; j <= hi; j++)
                if (strcmp(p->ent[j].name, "..")) {
                    p->ent[j].mark = (char)rb_mode;
                    queue_row(pi, j);
                }
            rb_idx = idx;
            p->cur = idx;
            dirty |= D_STAT;
        }
    }
}

/*---------------------------------------------------------------*/
/* main                                                          */
/*---------------------------------------------------------------*/

int main(void)
{
    int  work_in[11], work_out[57];
    int  i, dummy, ev, m[8], mx, my, mb, ks, key, clk;
    int  ev2, m2[8], mx2, my2, mb2, ks2, key2, clk2;
    int  dx, dy, dw, dh, quit = 0, d;
    char tmp[PLEN];

    ap_id = appl_init();
    if (ap_id < 0) return 1;

    vh = graf_handle(&cw, &chh, &dummy, &dummy);
    for (i = 0; i < 10; i++) work_in[i] = 1;
    work_in[10] = 2;
    v_opnvwk(work_in, &vh, work_out);
    if (vh == 0) { appl_exit(); return 1; }

    wind_get(0, WF_WORKXYWH, &dx, &dy, &dw, &dh);
    win = wind_create(0, dx, dy, dw, dh);
    if (win < 0) {
        form_alert(1, "[3][Cannot create window.][OK]");
        v_clsvwk(vh);
        appl_exit();
        return 1;
    }
    graf_mouse(ARROW, 0L);
    wind_open(win, dx, dy, dw, dh);
    wind_get(win, WF_WORKXYWH, &wx, &wy, &ww, &whh);

    cols = ww / cw;
    rows = whh / chh;
    if (cols > MAXCOL) cols = MAXCOL;
    if (cols < 64 || rows < 12) {
        form_alert(1, "[3][ST Commander needs at|least 64 columns.|Use medium or high|resolution.][OK]");
        wind_close(win);
        wind_delete(win);
        v_clsvwk(vh);
        appl_exit();
        return 1;
    }

    vst_alignment(vh, 0, 5, &dummy, &dummy);       /* top aligned text */
    vswr_mode(vh, 1);
    vst_color(vh, 1);
    vst_effects(vh, 0);
    vsf_interior(vh, 1);
    vsf_color(vh, 1);
    cur_eff = 0;
    cur_inv = 0;
    vsl_type(vh, 1);
    vsl_color(vh, 1);

    for (i = 0; i < 2; i++) {
        pn[i].ent = (FENT *)malloc((unsigned long)MAXF * sizeof(FENT));
        if (!pn[i].ent) {
            form_alert(1, "[3][Out of memory.][OK]");
            wind_close(win);
            wind_delete(win);
            v_clsvwk(vh);
            appl_exit();
            return 1;
        }
    }

    d = Dgetdrv();
    Dgetpath(tmp, 0);
    if (tmp[0] == 0) strcpy(tmp, "\\");
    else if (tmp[strlen(tmp) - 1] != '\\') strcat(tmp, "\\");
    for (i = 0; i < 2; i++) {
        pn[i].drive = d;
        strcpy(pn[i].path, tmp);
        pn[i].cur = pn[i].top = 0;
        panel_read(&pn[i], NULL);
    }
    act = 0;
    stat_msg[0] = 0;
    refresh(D_ALL);

    while (!quit) {
        ev = get_event(MU_KEYBD | MU_MESAG | MU_BUTTON | MU_TIMER,
                       2, 40, m, &mx, &my, &mb, &ks, &key, &clk);
        if (ev & MU_MESAG) do_message(m);
        if (ev & MU_KEYBD) {
            if (handle_key(key, ks)) quit = 1;
            /* swallow queued key repeats so we redraw only once */
            for (i = 0; i < 12 && !quit; i++) {
                ev2 = get_event(MU_KEYBD | MU_TIMER, 1, 0, m2,
                                &mx2, &my2, &mb2, &ks2, &key2, &clk2);
                if (!(ev2 & MU_KEYBD)) break;
                if (handle_key(key2, ks2)) quit = 1;
            }
        }
        if (!quit && (ev & MU_BUTTON)) {
            click_main(mx, my, ks, clk);
            wait_release();
            if (dirty == -1) quit = 1;
        }
        if (!quit) poll_right();
        if (!quit) flush();
    }

    for (i = 0; i < 2; i++) if (pn[i].ent) free(pn[i].ent);
    wind_close(win);
    wind_delete(win);
    v_clsvwk(vh);
    appl_exit();
    return 0;
}
