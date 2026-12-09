/*
 * tache.c — L'ordonnanceur (scheduler).
 *
 * Chaque tâche a sa propre PILE. Les tâches sont dans une liste circulaire ;
 * planifier() choisit la suivante prête et appelle changer_contexte().
 *
 * Deux façons de perdre le CPU :
 *   - coopérative : la tâche appelle tache_dormir() ou tache_ceder() ;
 *   - préemptive  : le timer interrompt la tâche et ordonnanceur_tic()
 *     appelle planifier() DEPUIS le gestionnaire d'interruption. La tâche
 *     n'a rien demandé : on lui prend le CPU de force. C'est ce qui empêche
 *     une boucle infinie de bloquer tout le système.
 *
 * Toute manipulation de la liste se fait interruptions COUPÉES : sur un
 * seul cœur, c'est un verrou suffisant (le timer ne peut pas nous
 * interrompre au milieu).
 */
#include <stddef.h>
#include <stdbool.h>
#include "tache.h"
#include "kheap.h"
#include "pit.h"
#include "kprintf.h"
#include "string.h"

#define TAILLE_PILE_TACHE (16 * 1024)

enum etat { PRETE, ENDORMIE, TERMINEE };

struct tache {
    uint64_t rsp;            /* Sommet de pile sauvegardé (DOIT rester en 1er) */
    int id;
    enum etat etat;
    const char *nom;
    uint8_t *pile;           /* Bloc kmalloc de la pile (NULL pour kmain)  */
    uint64_t reveil;         /* Tic auquel se réveiller si ENDORMIE        */
    uint64_t tics_cpu;       /* Statistique : tics passés à tourner        */
    struct tache *suivante;  /* Liste circulaire                           */
};

extern void changer_contexte(uint64_t *sauver_rsp, uint64_t nouveau_rsp);
extern void tache_trampoline(void);

static struct tache tache_principale;   /* kmain, qui existe déjà */
static struct tache *courante = NULL;
static int prochain_id = 0;
static bool actif = false;

/* --- Couper / restaurer les interruptions en gardant l'état d'origine --- */
static inline uint64_t couper_interruptions(void) {
    uint64_t rflags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(rflags) : : "memory");
    return rflags;
}
static inline void restaurer_interruptions(uint64_t rflags) {
    if (rflags & (1 << 9)) __asm__ volatile ("sti" : : : "memory");   /* Bit 9 = IF */
}

void taches_init(void) {
    tache_principale.id = prochain_id++;
    tache_principale.etat = PRETE;
    tache_principale.nom = "kmain";
    tache_principale.suivante = &tache_principale;   /* Liste d'un seul élément */
    courante = &tache_principale;
    actif = true;
}

int tache_creer(const char *nom, fonction_tache f, void *argument) {
    struct tache *t = kmalloc(sizeof(struct tache));
    uint8_t *pile = kmalloc(TAILLE_PILE_TACHE);
    if (t == NULL || pile == NULL) { kfree(t); kfree(pile); return -1; }
    memset(t, 0, sizeof(*t));

    /*
     * On fabrique une pile qui ressemble exactement à celle d'une tâche
     * suspendue dans changer_contexte(). Du haut vers le bas :
     *
     *   [sommet - 8]   adresse de tache_trampoline  <- le RET y sautera
     *   [..]           rbx = 0
     *   [..]           rbp = 0
     *   [..]           r12 = f         (dépilé dans r12)
     *   [..]           r13 = argument  (dépilé dans r13)
     *   [..]           r14 = 0
     *   [sommet - 56]  r15 = 0          <- rsp sauvegardé
     *
     * Après le RET, RSP = sommet (aligné sur 16), comme l'ABI l'exige
     * avant le CALL du trampoline.
     */
    uint64_t *sommet = (uint64_t *)(pile + TAILLE_PILE_TACHE);
    *--sommet = (uint64_t)tache_trampoline;
    *--sommet = 0;                    /* rbx */
    *--sommet = 0;                    /* rbp */
    *--sommet = (uint64_t)f;          /* r12 */
    *--sommet = (uint64_t)argument;   /* r13 */
    *--sommet = 0;                    /* r14 */
    *--sommet = 0;                    /* r15 */

    t->rsp = (uint64_t)sommet;
    t->nom = nom;
    t->pile = pile;
    t->etat = PRETE;

    /* Insertion dans la liste circulaire, juste après la tâche courante. */
    uint64_t f_int = couper_interruptions();
    t->id = prochain_id++;
    t->suivante = courante->suivante;
    courante->suivante = t;
    restaurer_interruptions(f_int);
    return t->id;
}

/* Libère les tâches terminées (sauf la courante : on est sur sa pile !). */
static void nettoyer(void) {
    struct tache *p = courante;
    while (p->suivante != courante) {
        struct tache *t = p->suivante;
        if (t->etat == TERMINEE) {
            p->suivante = t->suivante;
            kfree(t->pile);
            kfree(t);
        } else {
            p = t;
        }
    }
}

/* Choisit la prochaine tâche et bascule. Interruptions COUPÉES obligatoire. */
static void planifier(void) {
    uint64_t maintenant = pit_ticks();
    nettoyer();

    /* On fait le tour de la liste à partir de la tâche suivante. */
    struct tache *t = courante->suivante;
    for (;;) {
        if (t->etat == ENDORMIE && maintenant >= t->reveil) t->etat = PRETE;
        if (t->etat == PRETE) break;
        if (t == courante) break;   /* Fait le tour sans rien trouver */
        t = t->suivante;
    }

    /* Personne d'autre n'est prêt : on reste sur la tâche courante.
     * (Si elle dort, c'est l'appelant qui attendra, voir tache_dormir.) */
    if (t->etat != PRETE || t == courante) return;

    struct tache *ancienne = courante;
    courante = t;
    changer_contexte(&ancienne->rsp, t->rsp);
    /* On revient ICI quand quelqu'un rebasculera sur "ancienne". */
}

void ordonnanceur_tic(void) {
    if (!actif) return;
    courante->tics_cpu++;
    planifier();   /* Préemption : appelé depuis l'IRQ du timer, IF déjà à 0 */
}

void tache_ceder(void) {
    uint64_t f = couper_interruptions();
    planifier();
    restaurer_interruptions(f);
}

void tache_dormir(uint64_t ms) {
    uint64_t f = couper_interruptions();
    courante->reveil = pit_ticks() + (ms * PIT_FREQUENCE + 999) / 1000;
    courante->etat = ENDORMIE;
    planifier();
    /* Si personne d'autre n'était prêt, planifier() est revenu tout de
     * suite : on attend alors les interruptions jusqu'à notre réveil.
     * "sti; hlt" est atomique : aucun tic ne peut se glisser entre les deux. */
    while (courante->etat == ENDORMIE) {
        __asm__ volatile ("sti; hlt; cli" : : : "memory");
        planifier();
    }
    restaurer_interruptions(f);
}

void tache_terminer(void) {
    couper_interruptions();
    courante->etat = TERMINEE;
    for (;;) {
        planifier();   /* Dès qu'une autre tâche est prête, on ne revient plus jamais */
        __asm__ volatile ("sti; hlt; cli" : : : "memory");
    }
}

int taches_actives(void) {
    uint64_t f = couper_interruptions();
    int n = 0;
    struct tache *t = courante;
    do {
        if (t->etat != TERMINEE) n++;
        t = t->suivante;
    } while (t != courante);
    restaurer_interruptions(f);
    return n;
}

const char *tache_nom(void) {
    return courante ? courante->nom : "?";
}

void taches_lister(void) {
    static const char *noms_etats[] = { "prete", "endormie", "terminee" };
    uint64_t f = couper_interruptions();
    struct tache *t = courante;
    kprintf("  ID  ETAT       TICS CPU  NOM\n");
    do {
        kprintf("  %d   %s   %lu   %s%s\n", t->id, noms_etats[t->etat], t->tics_cpu,
                t->nom, t == courante ? " (courante)" : "");
        t = t->suivante;
    } while (t != courante);
    restaurer_interruptions(f);
}
