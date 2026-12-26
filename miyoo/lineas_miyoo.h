// Assemblage 2D rapide pour la Miyoo, inclus par runtime/video.c : même résultat que dibuja_linea() à l'échelle 1,
// mais tuile par tuile et 8 pixels à la fois (NEON), sans les données servant aux images agrandies ou intermédiaires.
// MKDS_COMPARA_2D=1 : dessine aussi chaque ligne avec l'ancien code et compte les différences.
#include <arm_neon.h>

static uint8_t *pag(uint8_t **t, uint32_t mask, uint32_t o) {
    uint8_t *p = t[(o &= mask) >> 14];
    return p ? p + (o & 0x3FFF) : NULL;
}

static void texto_rapido(const Motor *m, int n, int y) {
    uint16_t cnt = r16(m, 0x08 + 2 * n);
    uint32_t dc = r32(m, 0);
    int hofs = r16(m, 0x10 + 4 * n) & 0x1FF, vofs = r16(m, 0x12 + 4 * n) & 0x1FF;
    int w = (cnt >> 14) & 1 ? 512 : 256, h = (cnt >> 14) & 2 ? 512 : 256;
    uint32_t chr = ((cnt >> 2) & 15) * 0x4000 + (m->es_a ? ((dc >> 24) & 7) * 0x10000 : 0);
    uint32_t scr = ((cnt >> 8) & 31) * 0x800 + (m->es_a ? ((dc >> 27) & 7) * 0x10000 : 0);
    int bpp8 = (cnt >> 7) & 1, yy = (y + vofs) & (h - 1);
    const uint16_t *ext = NULL;
    if (bpp8 && (dc >> 30) & 1) ext = (const uint16_t *)m->ext_bg[(n < 2 && (cnt & 0x2000)) ? n + 2 : n];
    uint16_t buf[256 + 16], *d = buf + 8 - (hofs & 7);
    memset(buf, 0, sizeof buf);
    for (int k = 0, xx = hofs & ~7; k < 33; k++, xx += 8, d += 8) {
        int x = xx & (w - 1);
        const uint8_t *pe = pag(m->bg, m->bg_mask, scr + (uint32_t)(((yy >> 8) * (w >> 8) + (x >> 8)) * 0x800) +
                                                       (uint32_t)((((yy & 255) >> 3) * 32 + ((x & 255) >> 3)) * 2));
        uint32_t e = pe ? (uint32_t)(pe[0] | pe[1] << 8) : 0;
        int py = e & 0x800 ? 7 - (yy & 7) : yy & 7, voltea = e & 0x400 ? 7 : 0;
        if (bpp8) {
            const uint8_t *t = pag(m->bg, m->bg_mask, chr + (e & 0x3FF) * 64 + (uint32_t)py * 8);
            if (!t) continue;
            uint32_t v[2]; memcpy(v, t, 8);
            if (!(v[0] | v[1])) continue;
            const uint16_t *pal = ext ? ext + (e >> 12) * 256 : m->pal_bg;
            for (int i = 0; i < 8; i++) { int c = t[i ^ voltea]; if (c) d[i] = pal[c] | OPACO; }
        } else {
            const uint8_t *t = pag(m->bg, m->bg_mask, chr + (e & 0x3FF) * 32 + (uint32_t)py * 4);
            uint32_t v;
            if (!t) continue;
            memcpy(&v, t, 4);
            if (!v) continue;
            const uint16_t *pal = m->pal_bg + (e >> 12) * 16;
            for (int i = 0; i < 8; i++) { int c = v >> ((i ^ voltea) * 4) & 15; if (c) d[i] = pal[c] | OPACO; }
        }
    }
    memcpy(lin_bg[n], buf + 8, 512);
}

// Fond affine étendu à tuiles (la carte de l'écran du bas) ou affine simple : la ligne de tuile en cours est gardée
static void afin_rapido(const Motor *m, int n, int extendido) {
    uint16_t cnt = r16(m, 0x08 + 2 * n);
    uint32_t dc = r32(m, 0);
    int o = n == 2 ? 0x20 : 0x30, sz = (cnt >> 14) & 3, w = 128 << sz, vuelve = (cnt >> 13) & 1;
    int pa = (int16_t)r16(m, o), pc = (int16_t)r16(m, o + 4);
    int32_t *rx = &ref_x[!m->es_a][n - 2], *ry = &ref_y[!m->es_a][n - 2], fx = *rx, fy = *ry;
    uint32_t chr = ((cnt >> 2) & 15) * 0x4000 + (m->es_a ? ((dc >> 24) & 7) * 0x10000 : 0);
    uint32_t scr = ((cnt >> 8) & 31) * 0x800 + (m->es_a ? ((dc >> 27) & 7) * 0x10000 : 0);
    const uint16_t *ext = (dc >> 30) & 1 ? (const uint16_t *)m->ext_bg[n] : NULL, *pal = m->pal_bg;
    const uint8_t *t = NULL;
    uint16_t *d = lin_bg[n];
    int vieja = -1, voltea = 0;
    for (int x = 0; x < 256; x++, fx += pa, fy += pc) {
        int tx = fx >> 8, ty = fy >> 8;
        if (vuelve) { tx &= w - 1; ty &= w - 1; }
        else if ((unsigned)tx >= (unsigned)w || (unsigned)ty >= (unsigned)w) { d[x] = 0; continue; }
        int clave = ty << 12 | tx >> 3;
        if (clave != vieja) {
            vieja = clave;
            uint32_t k = (uint32_t)((ty >> 3) * (w >> 3) + (tx >> 3)), py = ty & 7, e;
            if (extendido) {
                const uint8_t *p = pag(m->bg, m->bg_mask, scr + k * 2);
                e = p ? (uint32_t)(p[0] | p[1] << 8) : 0;
                voltea = e & 0x400 ? 7 : 0;
                if (e & 0x800) py = 7 - py;
                pal = ext ? ext + (e >> 12) * 256 : m->pal_bg;
                e &= 0x3FF;
            } else e = v8(m->bg, m->bg_mask, scr + k);
            t = pag(m->bg, m->bg_mask, chr + e * 64 + py * 8);
        }
        int i = t ? t[(tx & 7) ^ voltea] : 0;
        d[x] = i ? pal[i] | OPACO : 0;
    }
    *rx += (int16_t)r16(m, o + 2);
    *ry += (int16_t)r16(m, o + 6);
}

// les sprites normaux ; les tournés ou agrandis passent par le code d'origine (un seul à la fois : sprite_lento)
static void sprite_punto(int sx, uint16_t c, int prio, int semi) {
    if (prio > prio_obj[sx]) return;
    lin_obj[sx] = c | OPACO; prio_obj[sx] = (uint8_t)prio; semi_obj[sx] = (uint8_t)semi;
}
static void sprites_rapido(const Motor *m, int y) {
    uint32_t dc = r32(m, 0);
    memset(lin_obj, 0, sizeof lin_obj);
    memset(prio_obj, 4, sizeof prio_obj);
    memset(semi_obj, 0, sizeof semi_obj);
    memset(ventana_obj, 0, sizeof ventana_obj);
    if (!((dc >> 12) & 1)) return;
    for (int i = 127; i >= 0; i--) {
        const uint16_t *e = (const uint16_t *)(m->oam + i * 8);
        uint32_t a0 = e[0], a1, a2;
        if ((a0 & 0x300) == 0x200) continue;
        int forma = a0 >> 14;
        if (forma == 3) continue;
        a1 = e[1];
        int h = obj_h[forma][a1 >> 14], afin = (a0 >> 8) & 1, bh = (a0 & 0x300) == 0x300 ? h * 2 : h;
        int oy = a0 & 0xFF;
        if (oy + bh > 256) oy -= 256;
        int fila = y - oy;
        if (fila < 0 || fila >= bh) continue;
        a2 = e[2];
        int w = obj_w[forma][a1 >> 14], bw = bh != h ? w * 2 : w, ox = a1 & 0x1FF;
        if (ox >= 256) ox -= 512;
        int modo = (a0 >> 10) & 3, bpp8 = (a0 >> 13) & 1, prio = (a2 >> 10) & 3;
        int semi = modo == 1 ? 1 : modo == 3 ? (int)(2 + (a2 >> 12)) : 0;
        uint32_t tile = a2 & 0x3FF, limite = 32u << ((dc >> 20) & 3);
        if (modo == 3 && !(a2 >> 12)) continue;
        const uint16_t *pal = m->pal_obj;
        if (bpp8) { if (dc >> 31) pal = m->ext_obj ? (const uint16_t *)m->ext_obj + (a2 >> 12) * 256 : NULL; }
        else pal += (a2 >> 12) * 16;
        int x0 = ox < 0 ? -ox : 0, x1 = ox + bw > 256 ? 256 - ox : bw;
        int tx = 0, ty = 0, px = 0, py = 0, pa = 0, pc = 0;
        if (afin) {
            const int16_t *p = (const int16_t *)(m->oam + ((a1 >> 9) & 31) * 32);
            int cy = fila - bh / 2;
            pa = p[3]; pc = p[11];
            px = pa * (x0 - bw / 2) + p[7] * cy; py = pc * (x0 - bw / 2) + p[15] * cy;
        } else ty = (a1 & 0x2000) ? h - 1 - fila : fila;
        const uint8_t *t = NULL; uint32_t t_o = ~0u;  // morceau de 8 pixels (ou ligne de bitmap) en cours
        for (int bx = x0; bx < x1; bx++, px += pa, py += pc) {
            if (afin) {
                tx = (px >> 8) + w / 2; ty = (py >> 8) + h / 2;
                if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
            } else tx = (a1 & 0x1000) ? w - 1 - bx : bx;
            uint32_t o;
            if (modo == 3) {
                if ((dc >> 6) & 1) o = tile * (128u << ((dc >> 22) & 1)) + (uint32_t)(ty * w + (tx & ~7)) * 2;
                else {
                    uint32_t ancho = (dc >> 5) & 1 ? 256 : 128, mask = ancho == 256 ? 0x1F : 0x0F;
                    o = (tile & mask) * 0x10 + (tile & ~mask) * 0x80 + ((uint32_t)ty * ancho + (uint32_t)(tx & ~7)) * 2;
                }
            } else if ((dc >> 4) & 1)
                o = tile * limite + (uint32_t)(((ty >> 3) * (w >> 3) + (tx >> 3)) * (bpp8 ? 64 : 32) + (ty & 7) * (bpp8 ? 8 : 4));
            else o = (tile + (uint32_t)((ty >> 3) * 32 + (tx >> 3) * (bpp8 ? 2 : 1))) * 32 + (uint32_t)((ty & 7) * (bpp8 ? 8 : 4));
            if (o != t_o) { t_o = o; t = pag(m->obj, m->obj_mask, o); }
            if (!t) continue;
            uint16_t c;
            if (modo == 3) {
                c = ((const uint16_t *)t)[tx & 7];
                if (!(c & 0x8000)) continue;
            } else {
                int ix = bpp8 ? t[tx & 7] : t[(tx & 7) >> 1] >> ((tx & 1) * 4) & 15;
                if (!ix) continue;
                if (modo == 2) { ventana_obj[ox + bx] = 1; continue; }
                c = pal ? pal[ix] : 0;
            }
            sprite_punto(ox + bx, c, prio, semi);
        }
    }
}

static void intervalo(uint8_t *en, int a, int b) {  // [a, b) avec retour à la ligne, comme la console
    if (a <= b) memset(en + a, 1, (size_t)(b - a));
    else { memset(en, 1, (size_t)b); memset(en + a, 1, (size_t)(256 - a)); }
}

static void linea_rapida(const Motor *m, int y, uint32_t *out) {
    uint32_t dc = r32(m, 0);
    int modo_pantalla = (dc >> 16) & (m->es_a ? 3 : 1);
    if (modo_pantalla != 1 || (dc & 0x80)) { dibuja_linea(m, y, out); return; }
    int modo_bg = dc & 7, activo[4], hay_3d = 0;
    for (int n = 0; n < 4; n++) {
        if (!(activo[n] = (dc >> (8 + n)) & 1)) continue;
        int tipo = 0;
        if (n == 0 && m->es_a && (dc & 8)) {
            const uint16_t *c3 = c3_act + y * 256;
            const uint8_t *a3 = a3_act + y * 256;
            int hofs = r16(m, 0x10) & 0x1FF;
            if (hofs & 0x100) hofs -= 0x200;
            hofs_3d = hofs; hay_3d = 1;
            if (!hofs) {
                memcpy(alfa_3d, a3, 256);
                for (int x = 0; x < 256; x += 8) {
                    uint16x8_t a = vmovl_u8(vld1_u8(a3 + x));
                    vst1q_u16(lin_bg[0] + x, vandq_u16(vorrq_u16(vld1q_u16(c3 + x), vdupq_n_u16(OPACO)), vtstq_u16(a, a)));
                }
            } else for (int x = 0; x < 256; x++) {
                int sx = x + hofs;
                uint8_t a = (sx >= 0 && sx < 256) ? a3[sx] : 0;
                alfa_3d[x] = a;
                lin_bg[0][x] = a ? c3[sx] | OPACO : 0;
            }
            continue;
        }
        if (n == 2) tipo = (modo_bg == 2 || modo_bg == 4) ? 1 : modo_bg == 5 ? 2 : 0;
        if (n == 3) tipo = (modo_bg == 1 || modo_bg == 2) ? 1 : modo_bg >= 3 ? 2 : 0;
        if (modo_bg == 6 && n != 0) { activo[n] = 0; continue; }
        if (tipo == 0) texto_rapido(m, n, y);
        else if (tipo == 1 || !(r16(m, 0x08 + 2 * n) & 0x80)) afin_rapido(m, n, tipo == 2);
        else fondo_afin(m, n, y, 1);
    }
    sprites_rapido(m, y);

    uint8_t vis[256];
    int hay_ventanas = (dc >> 13) & 7;
    if (hay_ventanas) {
        uint16_t winin = r16(m, 0x48), winout = r16(m, 0x4A);
        memset(vis, winout & 0x3F, 256);
        if (dc >> 15 & 1) for (int x = 0; x < 256; x++) if (ventana_obj[x]) vis[x] = (winout >> 8) & 0x3F;
        for (int w = 1; w >= 0; w--) {
            if (!((dc >> (13 + w)) & 1)) continue;
            int x1 = m->r[0x41 + 2 * w], x2 = m->r[0x40 + 2 * w], y1 = m->r[0x45 + 2 * w], y2 = m->r[0x44 + 2 * w];
            if (!(y1 <= y2 ? (y >= y1 && y < y2) : (y >= y1 || y < y2))) continue;
            uint8_t en[256] = {0};
            intervalo(en, x1, x2);
            for (int x = 0; x < 256; x++) if (en[x]) vis[x] = (winin >> (8 * w)) & 0x3F;
        }
    } else memset(vis, 0x3F, 256);

    // les deux couches du dessus, 8 pixels à la fois ; orden = du fond vers l'avant, 4 = sprites de cette priorité
    int orden[8], no = 0;
    for (int pr = 3; pr >= 0; pr--) {
        for (int n = 3; n >= 0; n--) if (activo[n] && (r16(m, 0x08 + 2 * n) & 3) == pr) orden[no++] = n;
        orden[no++] = 4 | pr << 4;
        if (no > 7) break;
    }
    uint16_t bldcnt = r16(m, 0x50), bldalpha = r16(m, 0x52), fondo = m->pal_bg[0] & 0x7FFF, mb = r16(m, 0x6C);
    int efecto = (bldcnt >> 6) & 3, eva = bldalpha & 31, evb = (bldalpha >> 8) & 31, evy = r16(m, 0x54) & 31;
    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    uint16_t c1[256], c2[256]; uint8_t id1[256], id2[256];
    uint8x8_t toca = vdup_n_u8(0);  // y a-t-il un pixel avec effet possible sur cette ligne ?
    uint8_t bits1[8] = {0}, m1 = efecto ? bldcnt & 0x3F : 0;
    for (int i = 0; i < 6; i++) bits1[i] = (uint8_t)((m1 >> i & 1) | (i == 4 ? 2 : 0) | (i == 0 && hay_3d ? 4 : 0));
    uint8x8_t tb = vld1_u8(bits1);
    for (int x = 0; x < 256; x += 8) {
        uint16x8_t a = vdupq_n_u16(fondo), b = a;
        uint8x8_t ia = vdup_n_u8(5), ib = ia, v = vld1_u8(vis + x), pro = vld1_u8(prio_obj + x);
        for (int k = 0; k < no; k++) {
            int n = orden[k] & 7;
            uint16x8_t l = vld1q_u16(n == 4 ? lin_obj + x : lin_bg[n] + x);
            uint8x8_t q = vand_u8(vmovn_u16(vtstq_u16(l, vdupq_n_u16(OPACO))), vtst_u8(v, vdup_n_u8((uint8_t)(1 << n))));
            if (n == 4) q = vand_u8(q, vceq_u8(pro, vdup_n_u8((uint8_t)(orden[k] >> 4))));
            uint16x8_t q16 = vreinterpretq_u16_s16(vmovl_s8(vreinterpret_s8_u8(q)));
            b = vbslq_u16(q16, a, b); ib = vbsl_u8(q, ia, ib);
            a = vbslq_u16(q16, l, a); ia = vbsl_u8(q, vdup_n_u8((uint8_t)n), ia);
        }
        vst1q_u16(c1 + x, vandq_u16(a, vdupq_n_u16(0x7FFF))); vst1q_u16(c2 + x, vandq_u16(b, vdupq_n_u16(0x7FFF)));
        vst1_u8(id1 + x, ia); vst1_u8(id2 + x, ib);
        uint8x8_t f = vtbl1_u8(tb, ia);
        toca = vorr_u8(toca, vand_u8(f, vdup_n_u8(1)));
        toca = vorr_u8(toca, vand_u8(vtst_u8(f, vdup_n_u8(2)), vld1_u8(semi_obj + x)));
        if (hay_3d) toca = vorr_u8(toca, vand_u8(vtst_u8(f, vdup_n_u8(4)), vclt_u8(vld1_u8(alfa_3d + x), vdup_n_u8(31))));
    }
    uint32x2_t tt = vreinterpret_u32_u8(toca);
    if (vget_lane_u32(tt, 0) | vget_lane_u32(tt, 1)) {
        for (int x = 0; x < 256; x++) {
            int i1 = id1[x], seg = bldcnt >> (8 + id2[x]) & 1;
            if (i1 == 0 && hay_3d && alfa_3d[x] < 31 && seg) {
                int a = (alfa_3d[x] + 1) / 2;
                c1[x] = mezcla(c1[x], c2[x], a, 16 - a);
            } else if (i1 == 4 && semi_obj[x] && seg) {
                if (semi_obj[x] >= 2) c1[x] = mezcla(c1[x], c2[x], semi_obj[x] - 1, 17 - semi_obj[x]);
                else c1[x] = mezcla(c1[x], c2[x], eva, evb);
            } else if ((m1 >> i1 & 1) && vis[x] & 0x20) {
                if (efecto == 1) { if (seg) c1[x] = mezcla(c1[x], c2[x], eva, evb); }
                else c1[x] = brillo(c1[x], efecto - 1, evy);
            }
        }
    }
    if (m->es_a) { memcpy(lin_a15, c1, 512); brillo_a = mb; }
    brillo_lin[!m->es_a] = mb;
    int bm = mb >> 14, f = mb & 31;
    if (f > 16) f = 16;
    const uint16x8_t k31 = vdupq_n_u16(31), vf = vdupq_n_u16((uint16_t)f);
    for (int x = 0; x < 256; x += 8) {
        uint16x8_t c = vld1q_u16(c1 + x), r = vandq_u16(c, k31), g = vandq_u16(vshrq_n_u16(c, 5), k31), b = vshrq_n_u16(c, 10);
        if (bm == 1) {
            r = vaddq_u16(r, vshrq_n_u16(vmulq_u16(vsubq_u16(k31, r), vf), 4));
            g = vaddq_u16(g, vshrq_n_u16(vmulq_u16(vsubq_u16(k31, g), vf), 4));
            b = vaddq_u16(b, vshrq_n_u16(vmulq_u16(vsubq_u16(k31, b), vf), 4));
        } else if (bm == 2) {
            r = vsubq_u16(r, vshrq_n_u16(vmulq_u16(r, vf), 4));
            g = vsubq_u16(g, vshrq_n_u16(vmulq_u16(g, vf), 4));
            b = vsubq_u16(b, vshrq_n_u16(vmulq_u16(b, vf), 4));
        }
        uint8x8x4_t s;  // r * 255 / 31 exact pour 0..31
        s.val[0] = vshrn_n_u16(vmulq_n_u16(b, 2106), 8); s.val[1] = vshrn_n_u16(vmulq_n_u16(g, 2106), 8);
        s.val[2] = vshrn_n_u16(vmulq_n_u16(r, 2106), 8); s.val[3] = vdup_n_u8(0);
        vst4_u8((uint8_t *)(out + x), s);
    }
}

static void linea_miyoo(const Motor *m, int y, uint32_t *out) {
    static int compara = -1;
    if (compara < 0) compara = getenv("MKDS_COMPARA_2D") != NULL;
    if (!compara) { linea_rapida(m, y, out); return; }
    static int lineas, malas; uint32_t ref[256];
    int32_t gx[2][2], gy[2][2];
    memcpy(gx, ref_x, sizeof gx); memcpy(gy, ref_y, sizeof gy);
    dibuja_linea(m, y, ref);
    memcpy(ref_x, gx, sizeof gx); memcpy(ref_y, gy, sizeof gy);
    linea_rapida(m, y, out);
    lineas++;
    if (memcmp(ref, out, sizeof ref)) {
        int x = 0; while (ref[x] == out[x]) x++;
        if (malas++ < 20) fprintf(stderr, "[compara] motor %c y %d x %d : %06X au lieu de %06X (DISPCNT %08X BLD %04X)\n",
                                  m->es_a ? 'A' : 'B', y, x, out[x], ref[x], r32(m, 0), r16(m, 0x50));
    }
    if (lineas % 200000 == 0) fprintf(stderr, "[compara] %d lignes, %d différentes\n", lineas, malas);
}
