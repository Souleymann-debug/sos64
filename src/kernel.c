/*
 * kernel.c — Point d'entrée du noyau.
 *
 * Quand kmain() commence, Limine a DÉJÀ fait tout ceci pour nous :
 *   - passé le CPU en mode long 64 bits (le "long mode") ;
 *   - activé la pagination et mappé notre noyau à 0xffffffff80000000 ;
 *   - mappé TOUTE la mémoire physique à partir d'un décalage (la "HHDM") ;
 *   - installé une GDT valide et une pile (au moins 64 Kio) ;
 *   - désactivé les interruptions (IF=0) ;
 *   - rempli les "réponses" aux "requêtes" déclarées plus bas.
 * Voir docs/GUIDE.md, section "Ce que Limine fait à ta place".
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "limine.h"
#include "serial.h"
#include "fb.h"
#include "kprintf.h"
#include "gdt.h"
#include "idt.h"
#include "pmm.h"
#include "vmm.h"
#include "kheap.h"
#include "pic.h"
#include "pit.h"
#include "clavier.h"
#include "tache.h"

/* ------------------------------------------------------------------------
 * Les requêtes Limine
 * ------------------------------------------------------------------------
 * Le protocole Limine fonctionne par "requêtes" : on place dans le binaire
 * des structures reconnaissables (grâce à des nombres magiques, les "ID").
 * Avant de sauter dans kmain, Limine parcourt notre ELF, les trouve, et
 * remplit leur champ ".response" avec un pointeur vers la réponse.
 *
 *  - "used" : interdit au compilateur de supprimer la variable (personne
 *    ne semble l'écrire, puisque c'est Limine qui le fait "de l'extérieur").
 *  - "volatile" : interdit au compilateur de supposer que .response vaut
 *    toujours NULL (sa valeur initiale).
 *  - "section" : range tout dans .limine_requests (voir linker.ld).
 */
#define REQUETE __attribute__((used, section(".limine_requests"))) static volatile

/* Révision du protocole qu'on demande. Limine met la case [2] à 0 s'il la gère. */
REQUETE uint64_t limine_base_revision[] = LIMINE_BASE_REVISION(6);

REQUETE struct limine_framebuffer_request requete_fb = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID, .revision = 0
};
REQUETE struct limine_bootloader_info_request requete_info = {
    .id = LIMINE_BOOTLOADER_INFO_REQUEST_ID, .revision = 0
};
REQUETE struct limine_memmap_request requete_memmap = {
    .id = LIMINE_MEMMAP_REQUEST_ID, .revision = 0
};
REQUETE struct limine_hhdm_request requete_hhdm = {
    .id = LIMINE_HHDM_REQUEST_ID, .revision = 0
};
REQUETE struct limine_executable_address_request requete_adresse_noyau = {
    .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID, .revision = 0
};

/* Marqueurs de début et de fin : Limine ne cherche les requêtes qu'entre eux. */
__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t marqueur_debut[] = LIMINE_REQUESTS_START_MARKER;
__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t marqueur_fin[] = LIMINE_REQUESTS_END_MARKER;

/* ------------------------------------------------------------------------ */

/* Arrête le CPU pour de bon. HLT attend une interruption ; comme elles sont
 * désactivées, on boucle par sécurité (une NMI peut quand même le réveiller). */
__attribute__((noreturn)) static void arreter(void) {
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

/* Lit un MSR (Model Specific Register), ici pour prouver qu'on est en 64 bits. */
static uint64_t lire_msr(uint32_t msr) {
    uint32_t bas, haut;
    __asm__ volatile ("rdmsr" : "=a"(bas), "=d"(haut) : "c"(msr));
    return ((uint64_t)haut << 32) | bas;
}

static uint64_t lire_cr0(void) { uint64_t v; __asm__ volatile ("mov %%cr0, %0" : "=r"(v)); return v; }
static uint64_t lire_cr3(void) { uint64_t v; __asm__ volatile ("mov %%cr3, %0" : "=r"(v)); return v; }
static uint64_t lire_cr4(void) { uint64_t v; __asm__ volatile ("mov %%cr4, %0" : "=r"(v)); return v; }

static const char *nom_type_memoire(uint64_t type) {
    switch (type) {
    case LIMINE_MEMMAP_USABLE:                 return "utilisable";
    case LIMINE_MEMMAP_RESERVED:               return "reservee";
    case LIMINE_MEMMAP_ACPI_RECLAIMABLE:       return "ACPI recuperable";
    case LIMINE_MEMMAP_ACPI_NVS:               return "ACPI NVS";
    case LIMINE_MEMMAP_BAD_MEMORY:             return "defectueuse";
    case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE: return "bootloader (recuperable)";
    case LIMINE_MEMMAP_EXECUTABLE_AND_MODULES: return "noyau et modules";
    case LIMINE_MEMMAP_FRAMEBUFFER:            return "framebuffer";
    case LIMINE_MEMMAP_RESERVED_MAPPED:        return "reservee (mappee)";
    default:                                   return "inconnue";
    }
}

/* Petite démonstration (et vérification) de l'allocateur physique. */
static void demo_pmm(void) {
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
static void demo_vmm(void) {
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
static void demo_kheap(void) {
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
static void declencher_test(void) {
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

static void demo_multitache(void) {
    kprintf("\n");
    taches_init();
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

/*
 * La "tâche inactive" (idle) : le CPU dort avec HLT, et chaque interruption
 * (tic du timer, touche...) le réveille. On affiche alors ce qui a été tapé,
 * puis on se rendort. C'est ainsi qu'un noyau ne gaspille pas le processeur.
 */
__attribute__((noreturn)) static void boucle_principale(void) {
    fb_set_couleur(0xFF, 0xD0, 0x60);
    kprintf("\nTape du texte (fenetre QEMU = clavier AZERTY, terminal = port serie) :\n> ");
    fb_set_couleur(0xE0, 0xE0, 0xE0);

    uint64_t derniere_seconde = 0;
    for (;;) {
        char c;
        while (entree_lire(&c)) {
            kprintf("%c", c);
            if (c == '\n') kprintf("> ");
        }
        /* Toutes les 60 s, on prouve que le timer tourne toujours. */
        uint64_t secondes = pit_ticks() / PIT_FREQUENCE;
        if (secondes / 60 != derniere_seconde / 60) {
            kprintf("\n[%lu s depuis l'activation du timer]\n> ", secondes);
        }
        derniere_seconde = secondes;

        /* Piège classique : si une interruption arrive ENTRE le test de la
         * file et le HLT, on dormirait avec un caractère en attente. "sti; hlt"
         * est atomique : STI ne prend effet qu'après l'instruction suivante. */
        __asm__ volatile ("cli");
        if (entree_vide()) {
            __asm__ volatile ("sti; hlt");
        } else {
            __asm__ volatile ("sti");
        }
    }
}

/* Le point d'entrée (voir ENTRY(kmain) dans linker.ld). */
void kmain(void) {
    serial_init();   /* En tout premier : c'est notre filet de sécurité. */

    if (!LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision)) {
        serial_puts("ERREUR : revision du protocole Limine non supportee.\n");
        arreter();
    }

    if (requete_fb.response != NULL && requete_fb.response->framebuffer_count > 0) {
        fb_init(requete_fb.response->framebuffers[0]);
    } else {
        serial_puts("Attention : pas de framebuffer, sortie serie uniquement.\n");
    }

    fb_set_couleur(0x7F, 0xFF, 0x7F);
    kprintf("Bonjour depuis mon noyau 64 bits !\n\n");
    fb_set_couleur(0xE0, 0xE0, 0xE0);

    if (requete_info.response != NULL) {
        kprintf("Demarre par : %s %s\n", requete_info.response->name,
                requete_info.response->version);
    }

    /* Preuves que le CPU est bien en mode long avec pagination. */
    uint64_t efer = lire_msr(0xC0000080);
    kprintf("EFER.LMA (mode long actif)   = %lu\n", (efer >> 10) & 1);
    kprintf("CR0.PG (pagination)          = %lu\n", (lire_cr0() >> 31) & 1);
    kprintf("CR4.PAE (requis en 64 bits)  = %lu\n", (lire_cr4() >> 5) & 1);
    kprintf("CR3 (table PML4, physique)   = 0x%lx\n", lire_cr3() & ~0xFFFul);
    kprintf("Adresse de kmain (virtuelle) = %p\n", (void *)kmain);

    if (requete_hhdm.response != NULL) {
        kprintf("Decalage HHDM                = 0x%lx\n", requete_hhdm.response->offset);
    }

    /* Notre propre GDT remplace celle de Limine. On relit ensuite les
     * registres de segment pour vérifier que le CPU utilise bien la nôtre. */
    uint16_t cs, ss, tr;
    __asm__ volatile ("mov %%cs, %0" : "=r"(cs));
    kprintf("CS avant (GDT de Limine)     = 0x%x\n", cs);
    gdt_init();
    __asm__ volatile ("mov %%cs, %0" : "=r"(cs));
    __asm__ volatile ("mov %%ss, %0" : "=r"(ss));
    __asm__ volatile ("str %0" : "=r"(tr));
    kprintf("GDT chargee : CS=0x%x SS=0x%x TR=0x%x (attendu 0x8 0x10 0x28)\n", cs, ss, tr);

    /* L'IDT : à partir d'ici, une erreur affiche un rapport au lieu de
     * redémarrer la machine (triple fault). */
    idt_init();
    kprintf("IDT chargee : 32 exceptions gerees.\n");
    __asm__ volatile ("int3");   /* Test : le gestionnaire doit revenir ici. */
    kprintf("Retour apres int3 : OK.\n");

    if (requete_fb.response != NULL && requete_fb.response->framebuffer_count > 0) {
        struct limine_framebuffer *fb = requete_fb.response->framebuffers[0];
        kprintf("Framebuffer : %lux%lu, %u bits/pixel, a %p\n",
                fb->width, fb->height, fb->bpp, fb->address);
    }

    if (requete_memmap.response != NULL) {
        uint64_t total_utilisable = 0;
        kprintf("\nCarte memoire (%lu entrees) :\n", requete_memmap.response->entry_count);
        for (uint64_t i = 0; i < requete_memmap.response->entry_count; i++) {
            struct limine_memmap_entry *e = requete_memmap.response->entries[i];
            kprintf("  0x%lx - 0x%lx  %s\n", e->base, e->base + e->length,
                    nom_type_memoire(e->type));
            if (e->type == LIMINE_MEMMAP_USABLE) total_utilisable += e->length;
        }
        kprintf("Memoire utilisable : %lu Mio\n", total_utilisable / (1024 * 1024));
    }

    /* --- Gestionnaire de mémoire physique --- */
    if (requete_memmap.response == NULL || requete_hhdm.response == NULL) {
        kprintf("ERREUR : carte memoire ou HHDM absente, impossible de continuer.\n");
        arreter();
    }
    kprintf("\n");
    pmm_init(requete_memmap.response, requete_hhdm.response->offset);
    demo_pmm();

    /* --- Gestionnaire de mémoire virtuelle : on quitte les tables de Limine --- */
    if (requete_adresse_noyau.response == NULL) {
        kprintf("ERREUR : adresse physique du noyau inconnue.\n");
        arreter();
    }
    kprintf("\nCR3 avant (tables de Limine) = 0x%lx\n", lire_cr3() & ~0xFFFul);
    vmm_init(requete_memmap.response, requete_adresse_noyau.response);
    demo_vmm();

    /* --- Tas du noyau --- */
    kprintf("\n");
    kheap_init();
    demo_kheap();

    /* --- Interruptions matérielles --- */
    kprintf("\n");
    pic_init();                  /* IRQ 0-15 -> vecteurs 32-47, tout masqué   */
    pit_init();                  /* IRQ 0 : timer à 100 Hz                    */
    clavier_init();              /* IRQ 1 : clavier PS/2                      */
    serial_activer_reception();  /* IRQ 4 : caractères reçus sur le port série */
    __asm__ volatile ("sti");    /* "Set Interrupt flag" : on ouvre les vannes ! */
    kprintf("Interruptions activees (PIC, timer %d Hz, clavier, serie).\n", PIT_FREQUENCE);

    uint64_t avant = pit_ticks();
    attendre_ms(1000);
    kprintf("attendre_ms(1000) : %lu tics ecoules (attendu ~%d)\n",
            pit_ticks() - avant, PIT_FREQUENCE);

    declencher_test();

    demo_multitache();
    boucle_principale();
}
