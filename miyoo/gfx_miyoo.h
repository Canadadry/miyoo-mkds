// Agrandissement et rotation par la puce 2D de la console (MI_GFX), inclus par ventana_miyoo.c. Les bibliothèques se
// chargent à l'exécution : sans elles, ou si l'essai du démarrage échoue, on garde pinta() (processeur).
// MKDS_GFX=0 : ne pas s'en servir.
#include <dlfcn.h>
#include <mi_sys.h>
#include <mi_gfx.h>

static struct {
    int vale;
    uint32_t *src; uint32_t src_pa;       // les deux écrans DS (256 x 384), mémoire de la puce, sans cache
    uint64_t resta;                       // adresse physique du processeur - adresse de la puce
    struct { void *va; uint32_t pa; } pag[4]; int npag;
    MI_S32 (*blit)(MI_GFX_Surface_t *, MI_GFX_Rect_t *, MI_GFX_Surface_t *, MI_GFX_Rect_t *, MI_GFX_Opt_t *, MI_U16 *);
    MI_S32 (*espera)(MI_BOOL, MI_U16);
} gfx;

// Adresse physique, vue du processeur, d'un point de la mémoire d'écran. Ce noyau n'a pas /proc/self/pagemap, mais la
// zone de /dev/fb0 dans maps donne l'adresse physique comme décalage, et elle est d'un seul tenant. 0 : hors de l'écran
static uint64_t fisica(const void *p, size_t n) {
    FILE *f = fopen("/proc/self/maps", "r");
    char l[256]; uint64_t r = 0;
    while (f && fgets(l, sizeof l, f)) {
        unsigned long a, b; unsigned long long o;
        if (!strstr(l, "/dev/fb0") || sscanf(l, "%lx-%lx %*s %llx", &a, &b, &o) != 3) continue;
        if ((uintptr_t)p >= a && (uintptr_t)p + n <= b && o >= 0x20000000ull) r = o + ((uintptr_t)p - a);
    }
    if (f) fclose(f);
    return r;
}

static uint32_t gfx_destino(void) {  // l'adresse, pour la puce, de la page de l'écran où l'on dessine
    void *va = pantalla->pixels;
    for (int i = 0; i < gfx.npag; i++) if (gfx.pag[i].va == va) return gfx.pag[i].pa;
    size_t n = (size_t)pantalla->pitch * pantalla->h;
    uint64_t a = fisica(va, n);
    if (!a) return 0;
    if (gfx.npag == 4) gfx.npag = 0;
    gfx.pag[gfx.npag].va = va;
    return gfx.pag[gfx.npag++].pa = (uint32_t)(a - gfx.resta);
}

static int gfx_pinta(int cual, Rect r) {  // cual : 0 écran du haut, 1 celui du bas ; r à l'endroit
    uint32_t d = gfx_destino();
    if (!d) return 0;
    MI_GFX_Surface_t s = {0}, t = {0};
    s.phyAddr = gfx.src_pa; s.eColorFmt = E_MI_GFX_FMT_ARGB8888; s.u32Width = DW; s.u32Height = DH * 2; s.u32Stride = DW * 4;
    t.phyAddr = d; t.eColorFmt = E_MI_GFX_FMT_ARGB8888;
    t.u32Width = (MI_U32)pantalla->w; t.u32Height = (MI_U32)pantalla->h; t.u32Stride = pantalla->pitch;
    MI_GFX_Rect_t rs = {0, cual * DH, DW, DH};
    MI_GFX_Rect_t rd = {gira ? pantalla->w - r.x - r.w : r.x, gira ? pantalla->h - r.y - r.h : r.y, (MI_U32)r.w, (MI_U32)r.h};
    MI_GFX_Opt_t o; memset(&o, 0, sizeof o);
    o.stClipRect = rd;
    o.eSrcDfbBldOp = E_MI_GFX_DFB_BLD_ONE; o.eDstDfbBldOp = E_MI_GFX_DFB_BLD_ZERO;
    o.eRotate = gira ? E_MI_GFX_ROTATE_180 : E_MI_GFX_ROTATE_0;
    MI_U16 f = 0;
    if (gfx.blit(&s, &rs, &t, &rd, &o, &f)) return 0;
    return gfx.espera(FALSE, f) == 0;
}

static void gfx_inicia(void) {
    if (getenv("MKDS_GFX") && !atoi(getenv("MKDS_GFX"))) return;
    void *a = dlopen("libmi_sys.so", RTLD_NOW | RTLD_GLOBAL), *b = dlopen("libmi_gfx.so", RTLD_NOW | RTLD_GLOBAL);
    const char *err = "bibliothèques absentes";
    int bien = 0;
    if (!a || !b) goto no;
    MI_S32 (*ini)(void) = dlsym(a, "MI_SYS_Init"), (*abre)(void) = dlsym(b, "MI_GFX_Open");
    MI_S32 (*aloja)(MI_U8 *, MI_U32, MI_PHY *) = dlsym(a, "MI_SYS_MMA_Alloc");
    MI_S32 (*mapea)(MI_U64, MI_U32, void **, MI_BOOL) = dlsym(a, "MI_SYS_Mmap");
    gfx.blit = dlsym(b, "MI_GFX_BitBlit"); gfx.espera = dlsym(b, "MI_GFX_WaitAllDone");
    if (!ini || !abre || !aloja || !mapea || !gfx.blit || !gfx.espera) goto no;
    ini(); abre();
    MI_PHY pa = 0; void *va = NULL;
    err = "pas de mémoire";
    if (aloja(NULL, DW * DH * 2 * 4, &pa) || mapea(pa, DW * DH * 2 * 4, &va, FALSE) || !va) goto no;
    gfx.src = va; gfx.src_pa = (uint32_t)pa;
    // La puce compte à partir du début de la RAM (0x20000000 pour le processeur)
    gfx.resta = pa < 0x20000000u ? 0x20000000u : 0;
    if (SDL_MUSTLOCK(pantalla)) SDL_LockSurface(pantalla);
    err = "adresse physique inconnue";
    uint32_t dd = gfx_destino();
    if (!dd) goto suelta;
    // Avant d'écrire à cette adresse, la puce y LIT un motif posé par le processeur : si elle est fausse, rien n'est abîmé
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++)
        ((uint32_t *)((uint8_t *)pantalla->pixels + y * pantalla->pitch))[x] = 0xFF000000u | (uint32_t)(x * 0x0F0010 + y * 0x000F00);
    for (int k = 0; k < 256; k++) gfx.src[k / 16 * DW + k % 16] = 0;
    {
        MI_GFX_Surface_t e = {0}, m = {0};
        e.phyAddr = dd; e.eColorFmt = E_MI_GFX_FMT_ARGB8888;
        e.u32Width = (MI_U32)pantalla->w; e.u32Height = (MI_U32)pantalla->h; e.u32Stride = pantalla->pitch;
        m.phyAddr = gfx.src_pa; m.eColorFmt = E_MI_GFX_FMT_ARGB8888; m.u32Width = DW; m.u32Height = DH * 2; m.u32Stride = DW * 4;
        MI_GFX_Rect_t c = {0, 0, 16, 16};
        MI_GFX_Opt_t o; memset(&o, 0, sizeof o);
        o.stClipRect = c; o.eSrcDfbBldOp = E_MI_GFX_DFB_BLD_ONE; o.eDstDfbBldOp = E_MI_GFX_DFB_BLD_ZERO;
        MI_U16 n = 0; int malos = gfx.blit(&e, &c, &m, &c, &o, &n) || gfx.espera(FALSE, n) ? 256 : 0;
        for (int y = 0; y < 16 && malos < 256; y++) for (int x = 0; x < 16; x++)
            if ((gfx.src[y * DW + x] ^ (uint32_t)(x * 0x0F0010 + y * 0x000F00)) & 0xF8F8F8) malos++;
        err = "l'écran n'est pas à l'adresse attendue";
        if (malos) goto suelta;
    }
    // essai : quatre couleurs dans les coins, relues là où elles doivent arriver
    static const uint32_t col[4] = {0xFFF00000, 0xFF00F000, 0xFF0000F0, 0xFFF0F000};
    for (int y = 0; y < DH; y++) for (int x = 0; x < DW; x++) gfx.src[y * DW + x] = col[(x >= DW / 2) + 2 * (y >= DH / 2)];
    Rect r = {0, 0, pantalla->w, pantalla->h};
    err = "l'essai n'est pas arrivé à l'écran";
    bien = gfx_pinta(0, r);
    for (int k = 0; k < 4 && bien; k++) {
        int x = pantalla->w / 4 + (k & 1) * pantalla->w / 2, y = pantalla->h / 4 + (k >> 1) * pantalla->h / 2;
        if (gira) { x = pantalla->w - 1 - x; y = pantalla->h - 1 - y; }
        uint32_t v = ((uint32_t *)((uint8_t *)pantalla->pixels + y * pantalla->pitch))[x];
        for (int c = 0; c < 24; c += 8) if (abs((int)(v >> c & 255) - (int)(col[k] >> c & 255)) > 24) bien = 0;
    }
suelta:
    memset(pantalla->pixels, 0, (size_t)pantalla->pitch * pantalla->h);
    if (SDL_MUSTLOCK(pantalla)) SDL_UnlockSurface(pantalla);
    if (!bien) goto no;
    gfx.vale = 1;
    fprintf(stderr, "[gfx] agrandissement par la puce 2D\n");
    return;
no:
    fprintf(stderr, "[gfx] agrandissement par le processeur (%s)\n", err);
}
