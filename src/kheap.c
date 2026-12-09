/*
 * kheap.c — Le tas du noyau : une liste implicite de blocs avec "boundary tags".
 *
 * Le tas est une zone de mémoire virtuelle CONTIGUË qui commence à
 * DEBUT_TAS et grandit vers le haut. Elle est entièrement découpée en blocs
 * collés les uns aux autres, libres ou occupés :
 *
 *   DEBUT_TAS                                                     fin_tas
 *   | bloc occupé | bloc libre        | bloc occupé | bloc libre |
 *
 * Chaque bloc :
 *
 *   +-----------------+---------------------------------+---------+
 *   | EN-TÊTE 16 o.   | données de l'utilisateur        | PIED 8 o|
 *   | taille | magie  | (adresse renvoyée par kmalloc)  | taille  |
 *   +-----------------+---------------------------------+---------+
 *
 *  - "taille" = taille TOTALE du bloc (en-tête + données + pied), toujours
 *    un multiple de 16. Ses 4 bits de poids faible valent donc toujours 0 :
 *    on recycle le bit 0 pour dire "occupé".
 *  - L'en-tête permet d'aller au bloc SUIVANT : adresse + taille.
 *  - Le pied (copie de la taille) permet d'aller au bloc PRÉCÉDENT : on lit
 *    les 8 octets juste avant notre en-tête. C'est la technique des
 *    "boundary tags" (Knuth, 1973) : elle permet de fusionner un bloc
 *    libéré avec ses DEUX voisins en temps constant.
 *  - "magie" : une valeur connue. Si elle a changé, quelqu'un a écrit
 *    là où il ne fallait pas (débordement de tableau).
 *
 * Recherche : "first fit" (le premier bloc libre assez grand). Simple, mais
 * en O(nombre de blocs). Une amélioration classique : chaîner uniquement
 * les blocs libres entre eux (liste explicite), ou des listes par taille.
 */
#include <stdint.h>
#include "kheap.h"
#include "pmm.h"
#include "vmm.h"
#include "kprintf.h"

#define DEBUT_TAS      0xffffd00000000000ul  /* Zone libre de la moitié haute */
#define TAILLE_MAX_TAS (1ul << 30)           /* 1 Gio maximum                 */
#define MAGIE          0x5EA5A1AD0C0FFEE5ul
#define MAGIE_MORTE    0xDEADDEADDEADDEADul  /* En-tête absorbé par une fusion */
#define OCCUPE         1ul
#define TAILLE_ENTETE  16
#define TAILLE_PIED    8
#define BLOC_MIN       32                    /* En-tête + pied + 8 octets, arrondi à 16 */
#define AGRANDIR_MIN   (64 * 1024)           /* On agrandit le tas par 64 Kio minimum */

struct entete {
    uint64_t taille_et_etat;   /* taille | OCCUPE */
    uint64_t magie;
};
_Static_assert(sizeof(struct entete) == TAILLE_ENTETE, "en-tete de 16 octets");

static uint64_t fin_tas = DEBUT_TAS;   /* Première adresse APRÈS le tas */

/* --- Petits utilitaires pour lire un bloc --- */
static inline uint64_t taille(struct entete *b) { return b->taille_et_etat & ~0xFul; }
static inline bool est_occupe(struct entete *b) { return b->taille_et_etat & OCCUPE; }
static inline uint64_t *pied(struct entete *b) {
    return (uint64_t *)((uint8_t *)b + taille(b) - TAILLE_PIED);
}
static inline struct entete *suivant(struct entete *b) {
    return (struct entete *)((uint8_t *)b + taille(b));
}
static inline uint64_t arrondi16(uint64_t x) { return (x + 15) & ~15ul; }

/* Écrit l'en-tête ET le pied d'un bloc (ils doivent toujours concorder). */
static void ecrire_bloc(struct entete *b, uint64_t t, bool occupe) {
    b->taille_et_etat = t | (occupe ? OCCUPE : 0);
    b->magie = MAGIE;
    *pied(b) = b->taille_et_etat;
}

/* Ajoute au moins "minimum" octets à la fin du tas. Renvoie false si la
 * mémoire physique est épuisée ou si le tas a atteint sa taille maximale. */
static bool agrandir(uint64_t minimum) {
    uint64_t ajout = minimum < AGRANDIR_MIN ? AGRANDIR_MIN : minimum;
    ajout = (ajout + TAILLE_PAGE - 1) & ~(TAILLE_PAGE - 1);
    if (fin_tas + ajout - DEBUT_TAS > TAILLE_MAX_TAS) return false;

    for (uint64_t v = fin_tas; v < fin_tas + ajout; v += TAILLE_PAGE) {
        uint64_t p = pmm_alloc();
        if (p == 0 || !vmm_map(v, p, PTE_ECRITURE | PTE_NX)) {
            /* On rend ce qu'on vient de prendre pour ne rien perdre. */
            if (p != 0) pmm_free(p);
            for (uint64_t w = fin_tas; w < v; w += TAILLE_PAGE) pmm_free(vmm_unmap(w));
            return false;
        }
    }

    /* La nouvelle zone devient un bloc libre... */
    struct entete *nouveau = (struct entete *)fin_tas;
    ecrire_bloc(nouveau, ajout, false);
    fin_tas += ajout;

    /* ...fusionné avec le dernier bloc s'il était libre (on le trouve grâce
     * à son pied, juste avant le nouveau bloc). */
    if ((uint64_t)nouveau > DEBUT_TAS) {
        uint64_t pied_precedent = *((uint64_t *)nouveau - 1);
        if (!(pied_precedent & OCCUPE)) {
            struct entete *precedent = (struct entete *)((uint8_t *)nouveau - (pied_precedent & ~0xFul));
            ecrire_bloc(precedent, taille(precedent) + ajout, false);
        }
    }
    return true;
}

void kheap_init(void) {
    if (!agrandir(AGRANDIR_MIN)) {
        kprintf("KHEAP : impossible de creer le tas !\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }
    kprintf("KHEAP : tas cree a 0x%lx (%lu Kio)\n", DEBUT_TAS, (fin_tas - DEBUT_TAS) / 1024);
}

static void *kmalloc_interne(size_t demande) {
    if (demande == 0 || demande > TAILLE_MAX_TAS) return NULL;
    uint64_t besoin = arrondi16(demande + TAILLE_ENTETE + TAILLE_PIED);

    for (int essai = 0; essai < 2; essai++) {
        /* First fit : on parcourt tous les blocs, du début à la fin. */
        for (struct entete *b = (struct entete *)DEBUT_TAS; (uint64_t)b < fin_tas; b = suivant(b)) {
            if (est_occupe(b) || taille(b) < besoin) continue;

            /* Trouvé. S'il reste assez de place, on découpe le bloc en deux :
             * [besoin octets, occupé][reste, libre]. Sinon on donne tout
             * (quelques octets perdus : c'est la "fragmentation interne"). */
            uint64_t reste = taille(b) - besoin;
            if (reste >= BLOC_MIN) {
                ecrire_bloc(b, besoin, true);
                ecrire_bloc(suivant(b), reste, false);
            } else {
                ecrire_bloc(b, taille(b), true);
            }
            return (uint8_t *)b + TAILLE_ENTETE;
        }
        /* Rien trouvé : on agrandit le tas et on recommence une fois. */
        if (!agrandir(besoin)) return NULL;
    }
    return NULL;
}

static void kfree_interne(void *ptr) {
    if (ptr == NULL) return;
    struct entete *b = (struct entete *)((uint8_t *)ptr - TAILLE_ENTETE);

    /* Vérifications : un mauvais kfree corrompt le tas en silence, et le
     * crash arrive bien plus tard, loin du vrai coupable. */
    if ((uint64_t)b >= DEBUT_TAS && (uint64_t)b < fin_tas && b->magie == MAGIE_MORTE) {
        kprintf("KHEAP : kfree(%p) : double liberation (bloc deja libere et fusionne) !\n", ptr);
        return;
    }
    if ((uint64_t)b < DEBUT_TAS || (uint64_t)b >= fin_tas || b->magie != MAGIE) {
        kprintf("KHEAP : kfree(%p) : pointeur invalide ou en-tete corrompu !\n", ptr);
        return;
    }
    if (!est_occupe(b)) {
        kprintf("KHEAP : kfree(%p) : double liberation !\n", ptr);
        return;
    }

    uint64_t t = taille(b);

    /* Fusion avec le bloc SUIVANT s'il est libre. */
    struct entete *s = suivant(b);
    if ((uint64_t)s < fin_tas && !est_occupe(s)) {
        t += taille(s);
        s->magie = MAGIE_MORTE;  /* Cet en-tête n'en est plus un : on le marque. */
    }

    /* Fusion avec le bloc PRÉCÉDENT s'il est libre (lu via son pied). */
    if ((uint64_t)b > DEBUT_TAS) {
        uint64_t pied_precedent = *((uint64_t *)b - 1);
        if (!(pied_precedent & OCCUPE)) {
            struct entete *p = (struct entete *)((uint8_t *)b - (pied_precedent & ~0xFul));
            t += taille(p);
            b->magie = MAGIE_MORTE;
            b = p;
        }
    }
    ecrire_bloc(b, t, false);
}

/* Le tas est partagé par toutes les tâches : si le timer changeait de tâche
 * au milieu d'un découpage de bloc, le tas serait corrompu. On coupe donc
 * les interruptions pendant chaque opération (même principe que kprintf). */
static inline uint64_t verrouiller(void) {
    uint64_t rflags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(rflags) : : "memory");
    return rflags;
}
static inline void deverrouiller(uint64_t rflags) {
    if (rflags & (1 << 9)) __asm__ volatile ("sti" : : : "memory");
}

void *kmalloc(size_t taille) {
    uint64_t f = verrouiller();
    void *p = kmalloc_interne(taille);
    deverrouiller(f);
    return p;
}

void kfree(void *ptr) {
    uint64_t f = verrouiller();
    kfree_interne(ptr);
    deverrouiller(f);
}

bool kheap_verifier(void) {
    bool precedent_libre = false;
    for (struct entete *b = (struct entete *)DEBUT_TAS; (uint64_t)b < fin_tas; b = suivant(b)) {
        if (b->magie != MAGIE) {
            kprintf("KHEAP : magie corrompue a %p\n", (void *)b);
            return false;
        }
        if (taille(b) < BLOC_MIN || taille(b) % 16 != 0 || (uint64_t)b + taille(b) > fin_tas) {
            kprintf("KHEAP : taille invalide (%lu) a %p\n", taille(b), (void *)b);
            return false;
        }
        if (*pied(b) != b->taille_et_etat) {
            kprintf("KHEAP : pied different de l'en-tete a %p\n", (void *)b);
            return false;
        }
        if (precedent_libre && !est_occupe(b)) {
            kprintf("KHEAP : deux blocs libres voisins non fusionnes a %p\n", (void *)b);
            return false;
        }
        precedent_libre = !est_occupe(b);
    }
    return true;
}

void kheap_stats(void) {
    uint64_t occupes = 0, libres = 0, octets_occupes = 0, octets_libres = 0;
    for (struct entete *b = (struct entete *)DEBUT_TAS; (uint64_t)b < fin_tas; b = suivant(b)) {
        if (est_occupe(b)) { occupes++; octets_occupes += taille(b); }
        else               { libres++;  octets_libres  += taille(b); }
    }
    kprintf("KHEAP : %lu Kio, %lu blocs occupes (%lu o), %lu blocs libres (%lu o)\n",
            (fin_tas - DEBUT_TAS) / 1024, occupes, octets_occupes, libres, octets_libres);
}
