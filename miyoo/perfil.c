// Profileur par échantillonnage (MKDS_PERFIL="fichier:debut_s") : à chaque ms de processeur consommée, note le fil et
// l'adresse en cours. À lire avec miyoo/perfil.py. Rien n'est actif sans la variable.
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unistd.h>
#define N 120000
static struct { uint32_t pc, lr, tid; } *m;
static int n;
extern char __executable_start[];
static char ruta[200];
static void al_tic(int s, siginfo_t *i, void *u) {
    (void)s; (void)i;
    int k = __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED);
    if (k >= N) return;
    ucontext_t *c = u;
    m[k].pc = c->uc_mcontext.arm_pc; m[k].lr = c->uc_mcontext.arm_lr; m[k].tid = (uint32_t)syscall(SYS_gettid);
}
static void guarda(void) {
    struct itimerval z = {{0, 0}, {0, 0}};
    setitimer(ITIMER_PROF, &z, NULL);
    FILE *f = fopen(ruta, "wb");
    if (!f) return;
    int k = n < N ? n : N;
    uint32_t cab[2] = {(uint32_t)(uintptr_t)__executable_start, (uint32_t)k};
    fwrite(cab, 4, 2, f); fwrite(m, sizeof *m, (size_t)k, f); fclose(f);
}
static void *espera(void *p) {
    sleep((unsigned)(intptr_t)p);
    struct sigaction a; memset(&a, 0, sizeof a);
    a.sa_sigaction = al_tic; a.sa_flags = SA_SIGINFO | SA_RESTART; sigaction(SIGPROF, &a, NULL);
    struct itimerval t = {{0, 1000}, {0, 1000}};
    setitimer(ITIMER_PROF, &t, NULL);
    sleep(12);
    guarda();
    return NULL;
}
void perfil_inicia(void) {
    const char *e = getenv("MKDS_PERFIL");
    if (!e) return;
    snprintf(ruta, sizeof ruta, "%s", e);
    char *c = strrchr(ruta, ':'); int d = 0;
    if (c) { *c = 0; d = atoi(c + 1); }
    m = calloc(N, sizeof *m);

    pthread_t t; pthread_create(&t, NULL, espera, (void *)(intptr_t)d);
}
