// Rasteriseur rapide pour la Miyoo (Cortex-A7, sans GPU), inclus par runtime/gpu3d.c.
//   - textures décodées une fois et gardées (RGB555 + alpha), revérifiées seulement si la VRAM a changé ;
//   - perspective exacte tous les 8 pixels, linéaire en virgule fixe entre les deux ;
//   - couleur constante (le cas courant) : une table par polygone au lieu de trois produits par pixel ;
//   - profondeur : MKDS utilise partout le w-buffer. On garde 1/w (float), linéaire à l'écran : même ordre que w,
//     sans division, et NEON teste 8 pixels à la fois ;
//   - les cas rares (toon, décalcomanie, z-buffer) restent à triangulo(), qui lit et écrit le même tampon.
#include <arm_neon.h>

extern volatile uint32_t g_vram_gen;  // video.c : augmente quand une texture a pu changer

// ---- cache de textures ----
typedef struct TexC_ { uint32_t ti, pltt, gen; uint64_t huella; uint16_t *c; uint8_t *a; uint32_t bytes; int usado; } TexC;
#define NTEXC 1024
static TexC texc[NTEXC];
static uint32_t texc_bytes;
static int texc_n;
#define TEXC_MAX (10u << 20)

static uint64_t mezcla_bloque(uint64_t x, const uint8_t *p, uint32_t n) {
    uint32_t a = (uint32_t)x, b = (uint32_t)(x >> 32);
    for (uint32_t i = 0; i + 4 <= n; i += 4) {
        uint32_t v; memcpy(&v, p + i, 4);
        a = (a ^ v) * 0x9E3779B1u; b = ((b << 7 | b >> 25) + v) ^ (a >> 15);
    }
    return (uint64_t)b << 32 | a;
}
static uint64_t huella_rapida(uint32_t ti, uint32_t pltt) {
    static const uint8_t bits[8] = {0, 8, 2, 4, 8, 2, 8, 16};
    static const uint16_t pal[8] = {0, 64, 8, 32, 512, 0, 16, 0};
    int fmt = (ti >> 26) & 7;
    uint32_t n = ((64u << ((ti >> 20) & 7)) << ((ti >> 23) & 7)) * bits[fmt] / 8, base = (ti & 0xFFFF) * 8;
    uint32_t pb = fmt == 2 ? pltt * 8 : pltt * 16, np = pal[fmt];
    const uint8_t *t = g_tex[(base >> 17) & 3], *p = g_texpal[(pb % 0x18000) >> 14];
    if (fmt == 5 || !t || (base & 0x1FFFF) + n > 0x20000 || (np && (!p || (pb & 0x3FFF) + np > 0x4000)))
        return gx_tex_huella(ti, pltt);
    uint64_t x = mezcla_bloque(0x1234567887654321ull, t + (base & 0x1FFFF), n);
    return np ? mezcla_bloque(x, p + (pb & 0x3FFF), np) : x;
}

static void texc_vacia(void) {
    for (int i = 0; i < NTEXC; i++) { free(texc[i].c); memset(&texc[i], 0, sizeof texc[i]); }
    texc_bytes = 0; texc_n = 0;
}

static const TexC *texc_busca(uint32_t ti, uint32_t pltt, uint32_t gen) {
    ti &= 0x3FF0FFFF;  // sans la répétition ni le mode de coordonnées
    uint32_t h = ((ti * 2654435761u) ^ (pltt * 40503u)) >> 22;
    while (texc[h].usado && (texc[h].ti != ti || texc[h].pltt != pltt)) h = (h + 1) % NTEXC;
    TexC *e = &texc[h];
    if (e->usado && e->gen == gen) return e;
    uint64_t hu = huella_rapida(ti, pltt);
    if (e->usado && e->huella == hu) { e->gen = gen; return e; }
    int w = 8 << ((ti >> 20) & 7), al = 8 << ((ti >> 23) & 7), fmt = (ti >> 26) & 7;
    if (!e->usado) {
        e->bytes = (uint32_t)(w * al) * 3;
        e->c = malloc(e->bytes);
        if (!e->c) return NULL;
        e->a = (uint8_t *)(e->c + w * al);
        e->usado = 1; e->ti = ti; e->pltt = pltt;
        texc_bytes += e->bytes; texc_n++;
    }
    (void)fmt;
    for (int t = 0, i = 0; t < al; t++)
        for (int s = 0; s < w; s++, i++) {
            int a;
            e->c[i] = texel(ti, pltt, s, t, &a) & 0x7FFF;
            e->a[i] = (uint8_t)a;
        }
    e->gen = gen; e->huella = hu;
    return e;
}

// Après prepara() : texture, bornes en y et cas rapide de chaque polygone
static void prepara_rapido(int wbuf) {
    uint32_t gen = g_vram_gen;
    if (texc_bytes > TEXC_MAX || texc_n > NTEXC * 3 / 4) texc_vacia();
    for (int k = 0; k < npp; k++) {
        PP *p = &pp[k];
        float y0 = p->v[0].y, y1 = y0, iwm = p->v[0].iw;
        float r = p->v[0].r / iwm, g = p->v[0].g / iwm, b = p->v[0].b / iwm;
        int cte = 1;
        for (int i = 1; i < p->n; i++) {
            const VP *v = &p->v[i];
            if (v->y < y0) y0 = v->y;
            if (v->y > y1) y1 = v->y;
            if (v->iw < iwm) iwm = v->iw;
            float e = 0.02f * v->iw;
            if (fabsf(v->r - r * v->iw) > e || fabsf(v->g - g * v->iw) > e || fabsf(v->b - b * v->iw) > e) cte = 0;
        }
        p->y0 = y0 < 0 ? 0 : y0 > 32000 ? 32000 : (int16_t)y0;
        p->y1 = y1 < 0 ? -1 : y1 > 32000 ? 32000 : (int16_t)(y1 + 1);
        p->tc = NULL;
        if (p->texturas) p->tc = texc_busca(p->teximage, p->pltt, gen);
        p->rapido = wbuf && (p->modo == 0 || p->modo == 3) && iwm > 0 && (p->tc || !p->texturas);
        p->cte = (uint8_t)cte;
        if (cte && p->rapido) {
            int c[3] = {(int)(r * 2 + 0.5f), (int)(g * 2 + 0.5f), (int)(b * 2 + 0.5f)};
            for (int j = 0; j < 3; j++) {
                c[j] = c[j] < 0 ? 0 : c[j] > 63 ? 63 : c[j];
                for (int i = 0; i < 32; i++)
                    p->tab[j][i] = (uint16_t)((((i * 2 + (i != 0) + 1) * (c[j] + 1) - 1) / 64 >> 1) << (5 * j));
            }
            p->plano = (uint16_t)(c[0] >> 1 | (c[1] >> 1) << 5 | (c[2] >> 1) << 10);
            p->blanco = c[0] == 63 && c[1] == 63 && c[2] == 63;
        }
    }
}

static inline int envuelve(int s, int m, int rep, int esp) {  // m = taille - 1
    if (!rep) return s < 0 ? 0 : s > m ? m : s;
    if (esp && (s & (m + 1))) s = ~s;
    return s & m;
}

static uint16_t texel_c(const PP *p, int s, int t, int *alfa) {
    uint32_t ti = p->teximage;
    if (!p->tc) return texel(ti, p->pltt, s, t, alfa);
    int lw = 3 + ((ti >> 20) & 7);
    int o = (envuelve(t, (8 << ((ti >> 23) & 7)) - 1, (ti >> 17) & 1, (ti >> 19) & 1) << lw) +
            envuelve(s, (1 << lw) - 1, (ti >> 16) & 1, (ti >> 18) & 1);
    *alfa = p->tc->a[o];
    return p->tc->c[o];
}

static const float inv_n[9] = {0, 1, 1 / 2.f, 1 / 3.f, 1 / 4.f, 1 / 5.f, 1 / 6.f, 1 / 7.f, 1 / 8.f};
#define FIJO 65536.0f

// quels pixels du bloc de 8 sont visibles (un bit chacun) ; zn = leur 1/w
#define MARGE_Z 1.0000012f  // à égalité, le premier dessiné reste (le w de la console n'a que 12 bits de fraction)
static inline uint32_t pasan(const float *zb, float32x4_t a, float32x4_t b, int igual, float *zn) {
    float32x4_t za = vld1q_f32(zb), zc = vld1q_f32(zb + 4);
    uint32x4_t ma, mb;
    vst1q_f32(zn, a); vst1q_f32(zn + 4, b);
    if (igual) {  // |w - w0| <= 0.125  <=>  |1/w - 1/w0| <= 0.125 / (w w0)
        ma = vcleq_f32(vabdq_f32(a, za), vmulq_n_f32(vmulq_f32(a, za), 0.125f));
        mb = vcleq_f32(vabdq_f32(b, zc), vmulq_n_f32(vmulq_f32(b, zc), 0.125f));
    } else {
        ma = vcgtq_f32(a, vmulq_n_f32(za, MARGE_Z));
        mb = vcgtq_f32(b, vmulq_n_f32(zc, MARGE_Z));
    }
    static const uint8_t bits[8] = {1, 2, 4, 8, 16, 32, 64, 128};
    uint8x8_t m = vand_u8(vmovn_u16(vcombine_u16(vmovn_u32(ma), vmovn_u32(mb))), vld1_u8(bits));
    m = vpadd_u8(m, m); m = vpadd_u8(m, m); m = vpadd_u8(m, m);
    return vget_lane_u8(m, 0);
}

// masque d'ombre : marque les pixels où la profondeur échoue
static void tri_mascara(const PP *p, const VP *A, const VP *B, const VP *C, int yb0, int yb1, const Trabajo *tj, int ct);

static inline __attribute__((always_inline)) void tri_rapido(
    const PP *p, const VP *A, const VP *B, const VP *C, int yb0, int yb1, const Trabajo *tj, int capa_trasl,
    const int con_tex, const int cte, const int simple, const int mascara) {  // simple : opaque, ni test alpha ni brouillard
    float d = (B->x - A->x) * (C->y - A->y) - (C->x - A->x) * (B->y - A->y);
    if (fabsf(d) < 1e-6f) return;
    float id = 1.0f / d;
    float ymin = fminf(A->y, fminf(B->y, C->y)), ymax = fmaxf(A->y, fmaxf(B->y, C->y));
    float xmin = fminf(A->x, fminf(B->x, C->x)), xmax = fmaxf(A->x, fmaxf(B->x, C->x));
    if (ymax < (float)yb0 || ymin > (float)(yb1 + 1) || xmax < 0 || xmin > 256) return;
    int y0 = (int)floorf(ymin), y1 = (int)ceilf(ymax), xa = (int)floorf(xmin), xb = (int)ceilf(xmax);
    if (y0 < yb0) y0 = yb0;
    if (y1 > yb1) y1 = yb1;
    if (xa < 0) xa = 0;
    if (xb > 255) xb = 255;
    if (y0 > y1 || xa > xb) return;
    float k0 = B->x * C->y - C->x * B->y, k0x = B->y - C->y, k0y = C->x - B->x;
    float k1 = C->x * A->y - A->x * C->y, k1x = C->y - A->y, k1y = A->x - C->x;
    float l0x = k0x * id, l1x = k1x * id, l0y = k0y * id, l1y = k1y * id;
    const float eps = -1e-4f;
    float paso[3] = {l0x, l1x, -l0x - l1x}, ipaso[3];
    for (int e = 0; e < 3; e++) ipaso[e] = paso[e] != 0 ? 1.0f / paso[e] : 0;
    // chaque attribut : valeur en C + l0 * (A - C) + l1 * (B - C) -> gradient en x
#define GR(c) const float c##A = A->c - C->c, c##B = B->c - C->c, c##C = C->c, c##x = l0x * c##A + l1x * c##B
    GR(iw); GR(s); GR(t); GR(r); GR(g);
#undef GR
    const float bA = A->b - C->b, bB = B->b - C->b, bC = C->b, gbx = l0x * bA + l1x * bB;
    const uint8_t *io = tj->io;
    int prueba = (io[0x60] >> 2) & 1, ref_a = io[0x340] & 31, mezcla_alfa = (io[0x60] >> 3) & 1;
    int idp = p->id, va = p->alfa * 2 + 1, igual = p->prof_igual;
    const uint16_t *tc = con_tex ? p->tc->c : NULL;
    const uint8_t *ta8 = con_tex ? p->tc->a : NULL;
    uint32_t ti = p->teximage;
    int lw = 3 + ((ti >> 20) & 7), mw = (1 << lw) - 1, mh = (8 << ((ti >> 23) & 7)) - 1;
    int rs = (ti >> 16) & 1, rt = (ti >> 17) & 1, es = (ti >> 18) & 1, et = (ti >> 19) & 1;
    const int sombra = !simple && p->modo == 3;
    static const float cuenta[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    const float32x4_t dz0 = vmulq_n_f32(vld1q_f32(cuenta), iwx), dz1 = vmulq_n_f32(vld1q_f32(cuenta + 4), iwx);
    float bx = (float)xa + 0.5f, b0 = (k0 + k0x * bx) * id, b1 = (k1 + k1x * bx) * id;
    for (int y = y0; y <= y1; y++) {
        float py = (float)y + 0.5f, l0 = b0 + l0y * py, l1 = b1 + l1y * py;
        float base[3] = {l0, l1, 1 - l0 - l1}, lo = 0, hi = (float)(xb - xa);
        int fuera = 0;
        for (int e = 0; e < 3; e++) {
            if (paso[e] > 0) { float c = (eps - base[e]) * ipaso[e]; if (c > lo) lo = c; }
            else if (paso[e] < 0) { float c = (eps - base[e]) * ipaso[e]; if (c < hi) hi = c; }
            else if (base[e] < eps) fuera = 1;
        }
        if (fuera || lo > hi) continue;
        int xi = xa + (int)lo + ((float)(int)lo < lo), xf = xa + (int)hi;
        if (xi > xf) continue;
        l0 += l0x * (float)(xi - xa); l1 += l1x * (float)(xi - xa);
        int i = y * 256 + xi, n = xf - xi + 1;
        float iwf = iwC + l0 * iwA + l1 * iwB, sf = sC + l0 * sA + l1 * sB, tf = tC + l0 * tA + l1 * tB;
        float rf = 0, gf = 0, bf = 0;
        if (!cte) { rf = rC + l0 * rA + l1 * rB; gf = gC + l0 * gA + l1 * gB; bf = bC + l0 * bA + l1 * bB; }
        int persp = con_tex || !cte, listo = 0;  // listo : S, T... valables au début du bloc
        int32_t S = 0, T = 0, Rr = 0, G = 0, Bb = 0;
        while (n > 0) {
            int m = n > 8 ? 8 : n;
            float *zb = (float *)prof_buf + i;
            float zn[8];
            uint32_t ven = pasan(zb, vaddq_f32(vdupq_n_f32(iwf), dz0), vaddq_f32(vdupq_n_f32(iwf), dz1), igual, zn) & ((1u << m) - 1);
            if (mascara) {  // les pixels cachés
                ven = ~ven & ((1u << m) - 1);
                for (int k = i; ven; k++, ven >>= 1) if (ven & 1) sombra_buf[k] = 1;
                i += m; n -= m; iwf += iwx * (float)m;
                continue;
            }
            if (!ven) {  // bloc entièrement caché : rien à calculer
                i += m; n -= m; listo = 0;
                iwf += iwx * (float)m; sf += sx * (float)m; tf += tx * (float)m;
                if (!cte) { rf += rx * (float)m; gf += gx * (float)m; bf += gbx * (float)m; }
                continue;
            }
            int32_t dS = 0, dT = 0, dR = 0, dG = 0, dB = 0;
            if (persp) {
                if (!listo) {
                    float w = 1.0f / (iwf > 1e-9f ? iwf : 1e-9f) * FIJO;
                    S = (int32_t)(sf * w); T = (int32_t)(tf * w);
                    if (!cte) { w *= 2; Rr = (int32_t)(rf * w) + 32768; G = (int32_t)(gf * w) + 32768; Bb = (int32_t)(bf * w) + 32768; }
                }
                int q = n > 8 ? 8 : m - 1;  // le dernier bloc s'arrête sur le dernier pixel, pas au-delà
                if (q > 0) {
                    float fq = (float)q, iq = inv_n[q];
                    iwf += iwx * fq; sf += sx * fq; tf += tx * fq;
                    float w = 1.0f / (iwf > 1e-9f ? iwf : 1e-9f) * FIJO;
                    dS = (int32_t)((sf * w - (float)S) * iq); dT = (int32_t)((tf * w - (float)T) * iq);
                    if (!cte) {
                        rf += rx * fq; gf += gx * fq; bf += gbx * fq; w *= 2;
                        dR = (int32_t)((rf * w + 32768.f - (float)Rr) * iq);
                        dG = (int32_t)((gf * w + 32768.f - (float)G) * iq);
                        dB = (int32_t)((bf * w + 32768.f - (float)Bb) * iq);
                    }
                }
                listo = 1;
            } else iwf += iwx * (float)m;
            uint16_t *cb = color_buf + i; uint8_t *ab = alfa_buf + i, *ib = id_buf + i;
            for (int k = 0; ven; k++, ven >>= 1, S += dS, T += dT, Rr += dR, G += dG, Bb += dB) {
                if (!(ven & 1)) continue;
                if (sombra && (!sombra_buf[i + k] || ib[k] == idp)) continue;
                uint32_t c; int a = 31;
                if (con_tex) {
                    int o = (envuelve(T >> 16, mh, rt, et) << lw) + envuelve(S >> 16, mw, rs, es);
                    a = ta8[o];
                    if (!a) continue;
                    c = tc[o];
                } else c = 0x7FFF;
                if (cte) {
                    if (!con_tex) c = p->plano;
                    else if (!p->blanco) c = p->tab[0][c & 31] | p->tab[1][(c >> 5) & 31] | p->tab[2][c >> 10];
                } else {
                    int vr = Rr >> 16, vg = G >> 16, vb = Bb >> 16;
                    vr = vr < 0 ? 0 : vr > 63 ? 63 : vr; vg = vg < 0 ? 0 : vg > 63 ? 63 : vg; vb = vb < 0 ? 0 : vb > 63 ? 63 : vb;
                    if (con_tex) {
                        int cr = c & 31, cg = (c >> 5) & 31, cz = c >> 10;
                        vr = ((cr * 2 + (cr != 0) + 1) * (vr + 1) - 1) >> 6;
                        vg = ((cg * 2 + (cg != 0) + 1) * (vg + 1) - 1) >> 6;
                        vb = ((cz * 2 + (cz != 0) + 1) * (vb + 1) - 1) >> 6;
                    }
                    c = (uint32_t)(vr >> 1 | (vg >> 1) << 5 | (vb >> 1) << 10);
                }
                if (!simple || a != 31) {
                    a = con_tex ? ((a * 2 + 2) * (va + 1) - 1) >> 7 : va >> 1;
                    if (!a || (prueba && a <= ref_a)) continue;
                    if (p->niebla) {
                        int dn = densidad((uint32_t)(4096.0f / zn[k])), cr = (c & 31) * 2 + 1, cg = ((c >> 5) & 31) * 2 + 1, cz = (c >> 10) * 2 + 1;
                        c = (uint32_t)(((nb_r * dn + cr * (128 - dn)) >> 8) | ((nb_g * dn + cg * (128 - dn)) >> 8) << 5 |
                                       ((nb_b * dn + cz * (128 - dn)) >> 8) << 10);
                    }
                    if (a < 31 && mezcla_alfa) {
                        if (capa_trasl && ib[k] == idp && ab[k] < 31 && ab[k] > 0) continue;
                        if (ab[k]) {
                            uint32_t d0 = cb[k], f = (uint32_t)a + 1, e = 31 - (uint32_t)a;
                            c = (((c & 0x7C1F) * f + (d0 & 0x7C1F) * e) >> 5 & 0x7C1F) | (((c & 0x3E0) * f + (d0 & 0x3E0) * e) >> 5 & 0x3E0);
                            if (ab[k] > a) a = ab[k];
                        }
                        if (p->act_prof_trasl) zb[k] = zn[k];
                    } else zb[k] = zn[k];
                } else zb[k] = zn[k];
                cb[k] = (uint16_t)c; ab[k] = (uint8_t)a; ib[k] = (uint8_t)idp;
            }
            i += m; n -= m;
        }
    }
}

#define V(nom, tex, cte, sim) static __attribute__((noinline)) void nom(const PP *p, const VP *A, const VP *B, const VP *C, \
    int y0, int y1, const Trabajo *tj, int ct) { tri_rapido(p, A, B, C, y0, y1, tj, ct, tex, cte, sim, 0); }
V(tri_tcs, 1, 1, 1) V(tri_tvs, 1, 0, 1) V(tri_pcs, 0, 1, 1) V(tri_pvs, 0, 0, 1)
V(tri_tc, 1, 1, 0) V(tri_tv, 1, 0, 0) V(tri_pc, 0, 1, 0) V(tri_pv, 0, 0, 0)
#undef V
static void tri_mascara(const PP *p, const VP *A, const VP *B, const VP *C, int y0, int y1, const Trabajo *tj, int ct) {
    tri_rapido(p, A, B, C, y0, y1, tj, ct, 0, 1, 1, 1);
}
typedef void (*Tri)(const PP *, const VP *, const VP *, const VP *, int, int, const Trabajo *, int);
static const Tri tris[8] = {tri_pv, tri_pvs, tri_pc, tri_pcs, tri_tv, tri_tvs, tri_tc, tri_tcs};

static void pinta_poli(const PP *p, int yb0, int yb1, const Trabajo *tj, int pasada) {
    if (p->y1 < yb0 || p->y0 > yb1) return;
    Tri f = triangulo;
    if (p->rapido) f = tris[(p->texturas ? 4 : 0) | (p->cte ? 2 : 0) | (p->alfa == 31 && !p->niebla && p->modo == 0)];
    if (p->rapido && p->modo == 3 && p->id == 0) f = tri_mascara;
    for (int j = 1; j + 1 < p->n; j++) f(p, &p->v[0], &p->v[j], &p->v[j + 1], yb0, yb1, tj, pasada);
}
