// Banc d'essai du rasteriseur : relit les scènes de MKDS_VUELCA_3D, les dessine avec l'ancien et le nouveau code,
// compare les images et mesure le temps sur un seul cœur.   banc3d scene.bin... [-o sortie.ppm]
#include "../runtime/gpu3d.c"
uint8_t *g_tex[4], *g_texpal[6];
volatile uint32_t g_vram_gen = 1;
int video_escala(void) { return 1; }
volatile int g_suavizado;
int gl3d_pinta(const void *l, int n, int t, const uint8_t *io, int w, uint16_t *c, uint8_t *a, int an, int al) { return 0; }
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void lento(void) {
    static PP copia[MAX_POLIS];
    memcpy(copia, pp, sizeof(PP) * npp);
    for (int i = 0; i < npp; i++) pp[i].rapido = 0;
    pinta_banda(0, 191);
    memcpy(pp, copia, sizeof(PP) * npp);
}
int main(int argc, char **argv) {
    static uint8_t tex[0x80000], pal[0x18000]; static uint16_t ref[256 * 192]; static uint8_t refa[256 * 192];
    for (int i = 0; i < 4; i++) g_tex[i] = tex + i * 0x20000;
    for (int i = 0; i < 6; i++) g_texpal[i] = pal + i * 0x4000;
    double sl = 0, sr = 0; int ns = 0;
    for (int k = 1; k < argc; k++) {
        FILE *f = fopen(argv[k], "rb"); if (!f) continue;
        fread(&npp, 4, 1, f); fread(&trabajo, sizeof trabajo, 1, f);
        for (int i = 0; i < npp; i++) fread(&pp[i], PP_VOLCADO, 1, f);
        fread(tex, 1, sizeof tex, f); fread(pal, 1, sizeof pal, f); fread(ref, 2, 256 * 192, f); fread(refa, 1, 256 * 192, f); fclose(f);
        g_vram_gen++; niebla_prepara(trabajo.io);
        double t0 = ms(); prepara_rapido(trabajo.wbuf); double t1 = ms();
        double tl = 1e9, tr = 1e9, tp = 1e9;
        for (int j = 0; j < 2; j++) { double a = ms(); lento(); a = ms() - a; if (a < tl) tl = a; }
        int mal0 = 0; for (int i = 0; i < 256 * 192; i++) mal0 += color_buf[i] != ref[i];
        for (int j = 0; j < 5; j++) {
            double a = ms(); prepara_rapido(trabajo.wbuf); double b = ms(); if (b - a < tp) tp = b - a;
            for (int q = 0; q < 8; q++) pinta_banda(q * 24, q * 24 + 23);
            a = ms() - b; if (a < tr) tr = a;
        }
        int dif = 0, gran = 0, rap = 0; long suma = 0;
        for (int i = 0; i < 256 * 192; i++) { int m = 0; for (int q = 0; q < 15; q += 5) { int e = abs(((color_buf[i] >> q) & 31) - ((ref[i] >> q) & 31)); suma += e; if (e > m) m = e; } dif += m > 0; gran += m > 4; }
        for (int i = 0; i < npp; i++) rap += pp[i].rapido;
        printf("%-24s %4d polys (%4d rapides) ancien %6.1f ms  nouveau %5.1f ms + prep %.2f (1re %.1f)  dif %.1f%% fortes %.2f%% moy %.3f  ref %d\n", argv[k], npp, rap, tl, tr, tp, t1 - t0, dif * 100. / 49152, gran * 100. / 49152, suma / 147456., mal0);
        sl += tl; sr += tr + tp; ns++;
        const char *o = getenv("SORTIE");
        if (o) { char n[300]; snprintf(n, sizeof n, "%s%d.ppm", o, k); FILE *g = fopen(n, "wb"); fprintf(g, "P6 512 192 255\n");
            for (int y = 0; y < 192; y++) for (int x = 0; x < 512; x++) { uint16_t c = x < 256 ? ref[y * 256 + x] : color_buf[y * 256 + x - 256]; uint8_t v[3] = {(c & 31) * 8, ((c >> 5) & 31) * 8, ((c >> 10) & 31) * 8}; fwrite(v, 1, 3, g); } fclose(g); }
    }
    if (ns) printf("MOYENNE ancien %.1f ms, nouveau %.1f ms : x%.1f\n", sl / ns, sr / ns, sl / sr);
    return 0;
}
