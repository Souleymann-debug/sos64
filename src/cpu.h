#pragma once
#include <stdint.h>

/* Petites fonctions d'accès aux registres "système" du CPU. */

/* Lit un MSR (Model Specific Register). */
static inline uint64_t lire_msr(uint32_t msr) {
    uint32_t bas, haut;
    __asm__ volatile ("rdmsr" : "=a"(bas), "=d"(haut) : "c"(msr));
    return ((uint64_t)haut << 32) | bas;
}

static inline uint64_t lire_cr0(void) { uint64_t v; __asm__ volatile ("mov %%cr0, %0" : "=r"(v)); return v; }
static inline uint64_t lire_cr2(void) { uint64_t v; __asm__ volatile ("mov %%cr2, %0" : "=r"(v)); return v; }
static inline uint64_t lire_cr3(void) { uint64_t v; __asm__ volatile ("mov %%cr3, %0" : "=r"(v)); return v; }
static inline uint64_t lire_cr4(void) { uint64_t v; __asm__ volatile ("mov %%cr4, %0" : "=r"(v)); return v; }

/* CPUID : le CPU décrit lui-même ses capacités (fabricant, modèle, options). */
static inline void cpuid(uint32_t feuille, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    __asm__ volatile ("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(feuille), "c"(0));
}

/* Arrête le CPU pour de bon (interruptions coupées). */
__attribute__((noreturn)) static inline void arreter(void) {
    for (;;) __asm__ volatile ("cli; hlt");
}
