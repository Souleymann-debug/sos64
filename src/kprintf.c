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

/* Écrit un entier non signé dans "tampon" (base 10 ou 16), renvoie sa longueur. */
static int formater_nombre(char *tampon, uint64_t n, unsigned base) {
    char envers[21];   /* 2^64 - 1 = 20 chiffres décimaux. */
    int i = 0, len = 0;
    const char *chiffres = "0123456789abcdef";
    do {
        envers[i++] = chiffres[n % base];
        n /= base;
    } while (n != 0);
    while (i > 0) tampon[len++] = envers[--i];   /* Les chiffres sortent à l'envers. */
    return len;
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

        /* Options : "%-8s" (aligné à gauche sur 8), "%5lu" (à droite sur 5). */
        bool a_gauche = false;
        int largeur = 0;
        if (*p == '-') { a_gauche = true; p++; }
        while (*p >= '0' && *p <= '9') largeur = largeur * 10 + (*p++ - '0');
        bool est_long = false;
        while (*p == 'l') { est_long = true; p++; }

        /* On fabrique d'abord le texte, puis on le complète avec des espaces. */
        char tampon[24];
        const char *texte = tampon;
        int len = 0;

        switch (*p) {
        case 's':
            texte = va_arg(args, const char *);
            if (!texte) texte = "(null)";
            while (texte[len]) len++;
            break;
        case 'c':
            tampon[len++] = (char)va_arg(args, int);   /* char est promu en int dans "..." */
            break;
        case 'd': case 'i': {
            int64_t v = est_long ? va_arg(args, int64_t) : va_arg(args, int);
            if (v < 0) {
                tampon[len++] = '-';
                /* Astuce : -(v+1)+1 évite le débordement pour INT64_MIN. */
                len += formater_nombre(tampon + len, (uint64_t)(-(v + 1)) + 1, 10);
            } else {
                len = formater_nombre(tampon, (uint64_t)v, 10);
            }
            break;
        }
        case 'u':
            len = formater_nombre(tampon, est_long ? va_arg(args, uint64_t) : va_arg(args, unsigned), 10);
            break;
        case 'x':
            len = formater_nombre(tampon, est_long ? va_arg(args, uint64_t) : va_arg(args, unsigned), 16);
            break;
        case 'p':
            tampon[0] = '0'; tampon[1] = 'x';
            len = 2 + formater_nombre(tampon + 2, (uint64_t)(uintptr_t)va_arg(args, void *), 16);
            break;
        case '%':
            tampon[len++] = '%';
            break;
        case '\0':
            p--;   /* '%' en fin de chaîne : on s'arrête proprement. */
            continue;
        default:   /* Format inconnu : on l'affiche tel quel pour le repérer. */
            tampon[len++] = '%';
            tampon[len++] = *p;
            break;
        }

        if (!a_gauche) for (int k = len; k < largeur; k++) sortie(' ');
        for (int k = 0; k < len; k++) sortie(texte[k]);
        if (a_gauche)  for (int k = len; k < largeur; k++) sortie(' ');
    }
    va_end(args);
    if (rflags & (1 << 9)) __asm__ volatile ("sti" : : : "memory");
}
