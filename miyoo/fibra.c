// Changement de fibre sans appel système : swapcontext() en fait un ou deux à chaque fois (masque des signaux),
// et le jeu change sans arrêt entre ses deux processeurs et ses fils.
#include <stdint.h>
__attribute__((naked)) void fibra_cambia(void **sp_antes, void *sp_despues) {
    __asm__ volatile(
        "push {r4-r11, lr}\n"
        "vpush {d8-d15}\n"
        "mov r2, sp\n"
        "str r2, [r0]\n"
        "mov sp, r1\n"
        "vpop {d8-d15}\n"
        "pop {r4-r11, pc}\n");
}
// pile neuve : le premier fibra_cambia() entre dans f()
void *fibra_prepara(void *pila, uint32_t bytes, void (*f)(void)) {
    uint32_t *sp = (uint32_t *)(((uintptr_t)pila + bytes) & ~15u);
    *--sp = (uint32_t)(uintptr_t)f;            // pc
    for (int i = 0; i < 8 + 16; i++) *--sp = 0;  // r4-r11, d8-d15
    return sp;
}

// Piles des fibres à des adresses fixes, pour les sauvegardes d'état (estado_miyoo.c)
#include "../runtime/compat.h"
Zona g_zonas[MAX_ZONAS];
int g_nzonas, g_zonas_mal;
void *fibra_zona(uint32_t tam) {
    uint32_t dir = g_nzonas ? g_zonas[g_nzonas - 1].dir + g_zonas[g_nzonas - 1].tam : 0x20000000u;
    static uint32_t tope;  // tout ce qui est en dessous est déjà en place (après la lecture d'un état avec moins de fibres)
    if (g_nzonas < MAX_ZONAS && !g_zonas_mal && dir + tam <= tope) {
        madvise((void *)(uintptr_t)dir, tam, MADV_DONTNEED);
        g_zonas[g_nzonas++] = (Zona){dir, tam};
        return (void *)(uintptr_t)dir;
    }
    if (g_nzonas < MAX_ZONAS && !g_zonas_mal) {
        void *p = mmap((void *)(uintptr_t)dir, tam, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == (void *)(uintptr_t)dir) {
            g_zonas[g_nzonas++] = (Zona){dir, tam};
            tope = dir + tam;
            return p;
        }
        if (p != MAP_FAILED) munmap(p, tam);
    }
    if (!g_zonas_mal) fprintf(stderr, "[estado] pile hors de la zone fixe : pas de sauvegarde d'état\n");
    g_zonas_mal = 1;
    void *p = mmap(NULL, tam, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
CompatFibra *fibra_de_zona(int i) { return (CompatFibra *)(uintptr_t)(g_zonas[i].dir + g_zonas[i].tam - 64); }
