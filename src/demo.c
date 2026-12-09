/*
 * demo.c — Démonstrations et tests de chaque brique du noyau.
 *
 * Les démos se lancent depuis le shell ("demo pmm", "demo taches"...).
 * Les tests destructifs (exceptions volontaires) se choisissent à la
 * compilation : make run TEST=pf (voir declencher_test plus bas).
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "demo.h"
#include "kprintf.h"
#include "pmm.h"
#include "vmm.h"
#include "kheap.h"
#include "pit.h"
#include "tache.h"

/* Petite démonstration (et vérification) de l'allocateur physique. */
void demo_pmm(void) {
    uint64_t libres_avant = pmm_pages_libres();
    uint64_t a = pmm_alloc(), b = pmm_alloc(), c = pmm_alloc();
    kprintf("pmm_alloc x3 : 0x%lx 0x%lx 0x%lx\n", a, b, c);

    /* On écrit dans la page b à travers la HHDM, puis on relit. */
    uint64_t *v = phys_vers_virt(b);
    for (int i = 0; i < 512; i++) v[i] = 0x0123456789abcdefull + i;   /* 512 x 8 = 4096 */
    bool ok = true;
    for (int i = 0; i < 512; i++) ok = ok && (v[i] == 0x0123456789abcdefull + i);
    kprintf("Ecriture/lecture de la page 0x%lx via %p : %s\n", b, (void *)v, ok ? "OK" : "ECHEC");

    pmm_free(b);
    uint64_t d = pmm_alloc();
    kprintf("Apres pmm_free(b), pmm_alloc -> 0x%lx (%s)\n", d, d == b ? "page reutilisee" : "autre page");

    pmm_free(a);
    pmm_free(c);
    pmm_free(d);
    pmm_free(d);   /* Volontaire : doit être détecté. */
    kprintf("Pages libres : %lu avant, %lu apres (%s)\n", libres_avant, pmm_pages_libres(),
            libres_avant == pmm_pages_libres() ? "aucune fuite" : "FUITE !");
}

/* Démonstration du VMM : on fabrique une adresse virtuelle de toutes pièces. */
#define ADRESSE_DEMO 0xffffc00000000000ul   /* Zone libre de la moitié haute */
void demo_vmm(void) {
    uint64_t phys = pmm_alloc();
    vmm_map(ADRESSE_DEMO, phys, PTE_ECRITURE | PTE_NX);
    kprintf("vmm_map 0x%lx -> phys 0x%lx, traduction : 0x%lx\n",
            ADRESSE_DEMO, phys, vmm_traduire(ADRESSE_DEMO));

    /* La même page physique est maintenant visible à DEUX adresses
     * virtuelles : la nôtre et celle de la HHDM. On écrit par l'une... */
    volatile uint64_t *ici = (volatile uint64_t *)ADRESSE_DEMO;
    volatile uint64_t *via_hhdm = phys_vers_virt(phys);
    *ici = 0xC0FFEE;
    /* ...et on relit par l'autre. */
    kprintf("Ecrit 0x%lx a 0x%lx, relu 0x%lx via la HHDM (%p)\n",
            (uint64_t)0xC0FFEE, ADRESSE_DEMO, *via_hhdm, (void *)via_hhdm);

    pmm_free(vmm_unmap(ADRESSE_DEMO));
    kprintf("Apres vmm_unmap, traduction : 0x%lx (non mappee)\n", vmm_traduire(ADRESSE_DEMO));
}

/* Démonstration du tas : allocations de tailles variées, réutilisation, fusion. */
void demo_kheap(void) {
    char *a = kmalloc(10);
    uint64_t *b = kmalloc(100 * sizeof(uint64_t));
    char *c = kmalloc(5000);
    kprintf("kmalloc(10)=%p  kmalloc(800)=%p  kmalloc(5000)=%p\n", a, (void *)b, c);

    for (int i = 0; i < 100; i++) b[i] = (uint64_t)i * i;
    kprintf("b[99] = %lu (attendu 9801)\n", b[99]);

    kfree(b);                    /* Libère le bloc du milieu...              */
    char *d = kmalloc(200);      /* ...qui est réutilisé par un plus petit.  */
    kprintf("Apres kfree(b), kmalloc(200)=%p (%s)\n", d,
            (void *)d == (void *)b ? "meme place que b" : "ailleurs");
    kheap_stats();

    kfree(a);
    kfree(c);
    kfree(d);
    kfree(d);                    /* Volontaire : doit être détecté. */
    kheap_stats();               /* Tout doit être refusionné en un seul bloc libre. */
    kprintf("Verification du tas : %s\n", kheap_verifier() ? "OK" : "CORROMPU");
}

/* Générateur pseudo-aléatoire minuscule (xorshift64), pour les tests. */
__attribute__((unused)) static uint64_t aleatoire(void) {
    static uint64_t etat = 0x9E3779B97F4A7C15ul;
    etat ^= etat << 13;
    etat ^= etat >> 7;
    etat ^= etat << 17;
    return etat;
}

/*
 * Exceptions volontaires, pour voir le gestionnaire en action.
 * Choisies à la compilation : make run TEST=div   (ou pf, ud, gp, pile, pmm, unmap, rodata, nx, kheap, debordement)
 */
void declencher_test(void) {
#if defined(TEST_div)
    kprintf("\nTEST : division par zero...\n");
    volatile int zero = 0;          /* volatile : sinon le compilateur refuse/optimise */
    volatile int r = 42 / zero;
    (void)r;
#elif defined(TEST_pf)
    kprintf("\nTEST : ecriture a une adresse non mappee...\n");
    *(volatile uint64_t *)0xdead0000 = 1;
#elif defined(TEST_ud)
    kprintf("\nTEST : instruction invalide (ud2)...\n");
    __asm__ volatile ("ud2");
#elif defined(TEST_gp)
    kprintf("\nTEST : adresse non canonique...\n");
    /* En x86_64, les bits 48-63 d'une adresse doivent recopier le bit 47.
     * 0x8000000000000000 viole cette règle -> #GP (et non #PF). */
    *(volatile uint64_t *)0x8000000000000000ul = 1;
#elif defined(TEST_pmm)
    /* Épuise TOUTE la RAM libre, vérifie le compte, puis rend tout.
     * On chaîne les pages entre elles (chaque page stocke l'adresse de la
     * précédente) : pas besoin de tableau pour s'en souvenir. */
    kprintf("\nTEST : epuisement complet du PMM...\n");
    uint64_t attendu = pmm_pages_libres(), compte = 0, precedente = 0, p;
    while ((p = pmm_alloc()) != 0) {
        *(uint64_t *)phys_vers_virt(p) = precedente;
        precedente = p;
        compte++;
    }
    kprintf("  %lu pages allouees (attendu %lu) : %s\n", compte, attendu,
            compte == attendu ? "OK" : "ECHEC");
    while (precedente != 0) {
        uint64_t suivante = *(uint64_t *)phys_vers_virt(precedente);
        pmm_free(precedente);
        precedente = suivante;
    }
    kprintf("  Tout libere : %lu pages libres (%s)\n", pmm_pages_libres(),
            pmm_pages_libres() == attendu ? "OK" : "ECHEC");
#elif defined(TEST_unmap)
    kprintf("\nTEST : lecture d'une page apres vmm_unmap...\n");
    uint64_t phys = pmm_alloc();
    vmm_map(ADRESSE_DEMO, phys, PTE_ECRITURE | PTE_NX);
    *(volatile uint64_t *)ADRESSE_DEMO = 1;      /* OK : la page est mappée */
    vmm_unmap(ADRESSE_DEMO);
    (void)*(volatile uint64_t *)ADRESSE_DEMO;    /* Page fault : plus mappée */
#elif defined(TEST_rodata)
    kprintf("\nTEST : ecriture dans une constante (.rodata, lecture seule)...\n");
    static const uint64_t constante = 42;
    *(volatile uint64_t *)&constante = 0;   /* Page présente mais sans PTE_ECRITURE */
#elif defined(TEST_nx)
    kprintf("\nTEST : execution de donnees (page NX)...\n");
    static uint8_t code[] = { 0xC3 };       /* 0xC3 = instruction RET */
    ((void (*)(void))code)();               /* .data est NX : interdit d'exécuter */
#elif defined(TEST_kheap)
    /* Test de stress : 20 000 opérations aléatoires sur 64 emplacements.
     * Chaque bloc est rempli d'un motif qu'on vérifie avant de le libérer :
     * si deux blocs se chevauchaient, le motif serait abîmé. */
    kprintf("\nTEST : stress du tas (20000 operations aleatoires)...\n");
    enum { N = 64 };
    static uint8_t *ptrs[N];
    static uint64_t tailles[N];
    uint64_t erreurs = 0;
    for (int op = 0; op < 20000; op++) {
        int i = (int)(aleatoire() % N);
        if (ptrs[i] == NULL) {
            tailles[i] = 1 + aleatoire() % (aleatoire() % 4 == 0 ? 20000 : 300);
            ptrs[i] = kmalloc(tailles[i]);
            if (ptrs[i] == NULL) { erreurs++; continue; }
            if ((uint64_t)ptrs[i] % 16 != 0) erreurs++;          /* Alignement */
            for (uint64_t k = 0; k < tailles[i]; k++) ptrs[i][k] = (uint8_t)(i + k);
        } else {
            for (uint64_t k = 0; k < tailles[i]; k++)
                if (ptrs[i][k] != (uint8_t)(i + k)) { erreurs++; break; }
            kfree(ptrs[i]);
            ptrs[i] = NULL;
        }
    }
    for (int i = 0; i < N; i++) kfree(ptrs[i]);
    kheap_stats();
    kprintf("  Erreurs : %lu, verification du tas : %s\n", erreurs,
            kheap_verifier() ? "OK" : "CORROMPU");
#elif defined(TEST_debordement)
    kprintf("\nTEST : debordement de tableau dans le tas...\n");
    char *t = kmalloc(16);
    for (int i = 0; i < 40; i++) t[i] = 'X';   /* 40 > 16 : on écrase le bloc suivant */
    kprintf("  Verification du tas : %s\n", kheap_verifier() ? "OK" : "CORROMPU (detecte !)");
#elif defined(TEST_pile)
    kprintf("\nTEST : pile cassee -> double fault...\n");
    /* On fait pointer RSP vers une zone non mappée, puis on empile.
     * 1. le PUSH provoque un #PF ;
     * 2. pour traiter le #PF, le CPU doit empiler... sur la même pile
     *    cassée -> nouveau #PF pendant le traitement du premier ;
     * 3. le CPU déclare un double fault, qui utilise la pile IST1 du TSS
     *    (saine) : le gestionnaire peut quand même s'exécuter.
     * Sans IST, on aurait un 3e défaut -> triple fault -> redémarrage. */
    __asm__ volatile ("movq $0xdead0000, %rsp; pushq %rax");
#endif
}

/* --- Démonstration du multitâche --- */

/* Une tâche "polie" : elle travaille un peu puis s'endort (rend le CPU). */
static void tache_compteur(void *argument) {
    uint64_t pause_ms = (uint64_t)argument;
    for (int i = 1; i <= 5; i++) {
        kprintf("[%s] tour %d/5 (tic %lu)\n", tache_nom(), i, pit_ticks());
        tache_dormir(pause_ms);
    }
    kprintf("[%s] termine\n", tache_nom());
}   /* En revenant, la tâche se termine toute seule (voir tache_trampoline) */

/* Une tâche "égoïste" : elle calcule 2 secondes SANS JAMAIS rendre la main.
 * Sans préemption, tout le système serait gelé pendant ce temps. */
static void tache_calcul(void *argument) {
    (void)argument;
    uint64_t fin = pit_ticks() + 2 * PIT_FREQUENCE;
    volatile uint64_t iterations = 0;
    while (pit_ticks() < fin) iterations++;
    kprintf("[calcul] 2 s de calcul sans jamais ceder : %lu iterations\n", (uint64_t)iterations);
}

void demo_multitache(void) {
    tache_creer("lent",   tache_compteur, (void *)500);
    tache_creer("rapide", tache_compteur, (void *)200);
    tache_creer("calcul", tache_calcul, NULL);
    kprintf("Multitache : 3 taches creees, ordonnanceur round-robin a %d Hz\n", PIT_FREQUENCE);
    taches_lister();

    /* kmain est une tâche comme les autres : elle dort pendant que les
     * autres travaillent, et vérifie de temps en temps si elles ont fini. */
    while (taches_actives() > 1) tache_dormir(100);
    tache_ceder();   /* Laisse l'ordonnanceur libérer les piles des tâches finies */
    kprintf("Toutes les taches sont terminees.\n");
    taches_lister();
    kheap_stats();   /* Leurs piles (16 Kio chacune) ont bien été rendues au tas */
}

