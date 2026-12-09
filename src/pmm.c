/*
 * pmm.c — Allocateur de pages physiques à base de bitmap.
 *
 * Principe : un bit par page de 4 Kio de RAM.
 *     bit = 1 -> page occupée (ou inexistante, ou réservée)
 *     bit = 0 -> page libre
 * Pour 256 Mio de RAM : 65 536 pages -> 65 536 bits -> 8 Kio de bitmap.
 * Pour 16 Gio : 512 Kio de bitmap. Le coût en mémoire est faible (1/32768).
 *
 * Avantages : simple, compact, facile à vérifier (double libération).
 * Inconvénient : allouer demande de PARCOURIR le bitmap (O(n) au pire).
 * On limite le coût avec deux astuces :
 *   - on teste 64 pages d'un coup (un uint64_t entier à 0xFFFF... = tout pris) ;
 *   - on reprend la recherche là où la précédente s'est arrêtée ("next fit").
 * Plus tard, une "free list" ou un "buddy allocator" fera mieux, mais
 * le bitmap est le meilleur point de départ pour comprendre.
 */
#include <stdbool.h>
#include "pmm.h"
#include "string.h"
#include "kprintf.h"

uint64_t hhdm = 0;

static uint64_t *bitmap = NULL;   /* Adresse VIRTUELLE du bitmap (via la HHDM) */
static uint64_t nb_pages = 0;     /* Pages couvertes par le bitmap              */
static uint64_t nb_libres = 0;
static uint64_t nb_utilisables = 0;
static uint64_t indice_recherche = 0; /* Où reprendre la recherche (en mots de 64 bits) */

/* --- Manipulation d'un bit. "page" = adresse physique / 4096. --- */
static inline void marquer_occupee(uint64_t page) { bitmap[page / 64] |=  (1ul << (page % 64)); }
static inline void marquer_libre(uint64_t page)   { bitmap[page / 64] &= ~(1ul << (page % 64)); }
static inline bool est_occupee(uint64_t page)     { return bitmap[page / 64] & (1ul << (page % 64)); }

static inline uint64_t arrondi_sup(uint64_t x, uint64_t a) { return (x + a - 1) / a * a; }

void pmm_init(struct limine_memmap_response *carte, uint64_t decalage_hhdm) {
    hhdm = decalage_hhdm;

    /* 1. Quelle est la plus haute adresse de RAM UTILISABLE ? Elle fixe la
     *    taille du bitmap. On ignore les zones réservées situées très haut
     *    (périphériques mappés en mémoire), sinon le bitmap serait énorme. */
    uint64_t adresse_max = 0;
    for (uint64_t i = 0; i < carte->entry_count; i++) {
        struct limine_memmap_entry *e = carte->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->base + e->length > adresse_max) {
            adresse_max = e->base + e->length;
        }
    }
    nb_pages = adresse_max / TAILLE_PAGE;
    /* Taille en octets, arrondie à un multiple de 8 (on lit par uint64_t). */
    uint64_t taille_bitmap = arrondi_sup(nb_pages, 64) / 8;

    /* 2. Où ranger le bitmap ? Problème de la poule et de l'œuf : on n'a
     *    pas encore d'allocateur pour lui trouver de la place ! On prend
     *    donc le début de la première zone utilisable assez grande. */
    uint64_t bitmap_phys = 0;
    for (uint64_t i = 0; i < carte->entry_count; i++) {
        struct limine_memmap_entry *e = carte->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->length >= taille_bitmap && e->base != 0) {
            bitmap_phys = e->base;
            break;
        }
    }
    if (bitmap_phys == 0) {
        kprintf("PMM : aucune zone assez grande pour le bitmap (%lu octets) !\n", taille_bitmap);
        for (;;) __asm__ volatile ("cli; hlt");
    }
    bitmap = phys_vers_virt(bitmap_phys);

    /* 3. Par prudence, TOUT est occupé par défaut... */
    memset(bitmap, 0xFF, taille_bitmap);

    /* 4. ...puis on libère uniquement les zones "utilisables". On n'utilise
     *    PAS encore la mémoire "bootloader récupérable" : elle contient
     *    nos réponses Limine, la pile actuelle et les tables de pages ! */
    for (uint64_t i = 0; i < carte->entry_count; i++) {
        struct limine_memmap_entry *e = carte->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE) continue;
        /* Les zones utilisables sont alignées sur 4 Kio selon la spec Limine. */
        for (uint64_t p = e->base / TAILLE_PAGE; p < (e->base + e->length) / TAILLE_PAGE; p++) {
            marquer_libre(p);
            nb_libres++;
        }
    }
    nb_utilisables = nb_libres;

    /* 5. Le bitmap occupe lui-même des pages : on les réserve. */
    for (uint64_t p = bitmap_phys / TAILLE_PAGE;
         p < (bitmap_phys + arrondi_sup(taille_bitmap, TAILLE_PAGE)) / TAILLE_PAGE; p++) {
        if (!est_occupee(p)) { marquer_occupee(p); nb_libres--; }
    }

    /* 6. La page 0 n'est jamais distribuée : 0 sert de code d'erreur, et
     *    un pointeur nul doit rester invalide. */
    if (!est_occupee(0)) { marquer_occupee(0); nb_libres--; }

    kprintf("PMM : %lu pages libres (%lu Mio), bitmap de %lu octets a 0x%lx\n",
            nb_libres, nb_libres * TAILLE_PAGE / (1024 * 1024), taille_bitmap, bitmap_phys);
}

uint64_t pmm_alloc(void) {
    uint64_t nb_mots = arrondi_sup(nb_pages, 64) / 64;

    /* On parcourt les mots de 64 bits à partir de indice_recherche, en
     * faisant le tour (modulo) si nécessaire. */
    for (uint64_t n = 0; n < nb_mots; n++) {
        uint64_t m = (indice_recherche + n) % nb_mots;
        if (bitmap[m] == ~0ul) continue;   /* 64 pages occupées : on saute d'un coup */

        /* __builtin_ctzll(x) = nombre de zéros à droite = position du 1er bit
         * à 1. Sur ~bitmap[m], ça donne directement le 1er bit LIBRE.
         * Le compilateur le traduit par une seule instruction (bsf/tzcnt). */
        uint64_t bit = (uint64_t)__builtin_ctzll(~bitmap[m]);
        uint64_t page = m * 64 + bit;
        if (page >= nb_pages) continue;    /* Bits de remplissage du dernier mot */

        marquer_occupee(page);
        nb_libres--;
        indice_recherche = m;
        return page * TAILLE_PAGE;
    }
    return 0;   /* Plus de mémoire. */
}

void pmm_free(uint64_t adresse) {
    uint64_t page = adresse / TAILLE_PAGE;
    /* Vérifications : elles ne coûtent presque rien et attrapent des bugs
     * très difficiles à trouver autrement. */
    if (adresse % TAILLE_PAGE != 0 || page == 0 || page >= nb_pages) {
        kprintf("PMM : pmm_free(0x%lx) invalide (non alignee ou hors limites)\n", adresse);
        return;
    }
    if (!est_occupee(page)) {
        kprintf("PMM : double liberation de la page 0x%lx !\n", adresse);
        return;
    }
    marquer_libre(page);
    nb_libres++;
}

uint64_t pmm_pages_libres(void)  { return nb_libres; }
uint64_t pmm_pages_totales(void) { return nb_utilisables; }
