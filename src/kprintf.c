/*
 * kprintf.c — Un printf minimal pour le noyau.
 *
 * <stdarg.h> fait partie des en-têtes "freestanding" : il est fourni par le
 * compilateur lui-même (pas par la libc), on a donc le droit de l'utiliser.
 * Idem pour <stdint.h>, <stddef.h>, <stdbool.h>.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include "kprintf.h"
#include "serial.h"
#include "fb.h"

static void sortie(char c) {
    serial_putc(c);
    fb_putc(c);
}

void kputs(const char *s) {
    while (*s) sortie(*s++);
}

/* Affiche un entier non signé dans une base donnée (10 ou 16). */
static void afficher_nombre(uint64_t n, unsigned base) {
    char tampon[21];   /* 2^64 - 1 = 20 chiffres décimaux + '\0'. */
    int i = 0;
    const char *chiffres = "0123456789abcdef";
    do {
        tampon[i++] = chiffres[n % base];
        n /= base;
    } while (n != 0);
    while (i > 0) sortie(tampon[--i]);   /* Les chiffres sortent à l'envers. */
}

void kprintf(const char *fmt, ...) {
    /* "Verrou" : on coupe les interruptions pendant tout l'affichage. Sinon
     * le timer pourrait donner la main à une autre tâche au milieu d'une
     * ligne, et les deux textes (et la position du curseur) se mélangeraient.
     * Suffisant sur un seul cœur ; en multi-cœurs il faudra un vrai spinlock. */
    uint64_t rflags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(rflags) : : "memory");

    va_list args;
    va_start(args, fmt);

    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { sortie(*p); continue; }
        p++;
        bool est_long = false;
        while (*p == 'l') { est_long = true; p++; }

        switch (*p) {
        case 's': {
            const char *s = va_arg(args, const char *);
            kputs(s ? s : "(null)");
            break;
        }
        case 'c':
            sortie((char)va_arg(args, int));   /* char est promu en int dans "..." */
            break;
        case 'd': case 'i': {
            int64_t v = est_long ? va_arg(args, int64_t) : va_arg(args, int);
            if (v < 0) {
                sortie('-');
                /* Astuce : -(v+1)+1 évite le débordement pour INT64_MIN. */
                afficher_nombre((uint64_t)(-(v + 1)) + 1, 10);
            } else {
                afficher_nombre((uint64_t)v, 10);
            }
            break;
        }
        case 'u':
            afficher_nombre(est_long ? va_arg(args, uint64_t) : va_arg(args, unsigned), 10);
            break;
        case 'x':
            afficher_nombre(est_long ? va_arg(args, uint64_t) : va_arg(args, unsigned), 16);
            break;
        case 'p':
            kputs("0x");
            afficher_nombre((uint64_t)(uintptr_t)va_arg(args, void *), 16);
            break;
        case '%':
            sortie('%');
            break;
        case '\0':
            p--;   /* '%' en fin de chaîne : on s'arrête proprement. */
            break;
        default:   /* Format inconnu : on l'affiche tel quel pour le repérer. */
            sortie('%');
            sortie(*p);
            break;
        }
    }
    va_end(args);
    if (rflags & (1 << 9)) __asm__ volatile ("sti" : : : "memory");
}
