/*
 * shell.c — Un mini-shell : lire une ligne, la découper en mots, chercher
 * la commande dans une table, l'exécuter. Recommencer.
 *
 * C'est exactement ce que fait bash, en (beaucoup) plus simple : ici les
 * commandes sont des fonctions du noyau, pas des programmes séparés
 * (il faudra pour ça un système de fichiers et le mode utilisateur).
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "shell.h"
#include "boot.h"
#include "cpu.h"
#include "io.h"
#include "string.h"
#include "kprintf.h"
#include "fb.h"
#include "serial.h"
#include "clavier.h"
#include "pit.h"
#include "pmm.h"
#include "kheap.h"
#include "tache.h"
#include "demo.h"

#define LONGUEUR_MAX 128   /* Caractères par ligne */
#define MOTS_MAX     8     /* Mots par ligne (commande + arguments) */

/* ------------------------------------------------------------------------
 * Lecture d'une ligne, avec écho et retour arrière.
 * ------------------------------------------------------------------------ */
static void lire_ligne(char *tampon, size_t taille) {
    size_t n = 0;
    for (;;) {
        char c;
        /* Rien à lire : on dort jusqu'à la prochaine interruption.
         * "cli" puis test puis "sti; hlt" : aucune touche ne peut arriver
         * entre le test et le hlt sans nous réveiller (sti n'agit qu'après
         * l'instruction suivante). */
        __asm__ volatile ("cli");
        if (entree_vide()) {
            __asm__ volatile ("sti; hlt");
            continue;
        }
        __asm__ volatile ("sti");
        if (!entree_lire(&c)) continue;

        if (c == '\n') {
            kprintf("\n");
            tampon[n] = '\0';
            return;
        }
        if (c == '\b') {
            if (n > 0) { n--; kprintf("\b"); }
            continue;
        }
        if (c < ' ' || c > '~') continue;   /* On ignore les caractères de contrôle */
        if (n + 1 < taille) {
            tampon[n++] = c;
            kprintf("%c", c);
        }
    }
}

/* Découpe la ligne EN PLACE : chaque espace devient un '\0', et mots[i]
 * pointe vers le début du i-ème mot. Aucune copie, aucune allocation. */
static int decouper(char *ligne, char *mots[], int max) {
    int n = 0;
    char *p = ligne;
    while (*p && n < max) {
        while (*p == ' ') *p++ = '\0';   /* Saute (et coupe) les espaces */
        if (!*p) break;
        mots[n++] = p;
        while (*p && *p != ' ') p++;     /* Avance jusqu'à la fin du mot */
    }
    return n;
}

/* ------------------------------------------------------------------------
 * Les commandes. Chacune reçoit argc/argv, comme main() en C.
 * ------------------------------------------------------------------------ */
static void cmd_aide(int argc, char *argv[]);

static void cmd_effacer(int argc, char *argv[]) {
    (void)argc; (void)argv;
    fb_effacer();
    serial_puts("\033[2J\033[H");   /* Code ANSI pour le terminal série (pas pour l'écran !) */
}

static void cmd_echo(int argc, char *argv[]) {
    for (int i = 1; i < argc; i++) kprintf(i > 1 ? " %s" : "%s", argv[i]);
    kprintf("\n");
}

static void cmd_ps(int argc, char *argv[]) {
    (void)argc; (void)argv;
    taches_lister();
}

static void cmd_temps(int argc, char *argv[]) {
    (void)argc; (void)argv;
    uint64_t t = pit_ticks();
    uint64_t s = t / PIT_FREQUENCE;
    kprintf("Allume depuis %luh %lum %lus (%lu tics a %d Hz)\n",
            s / 3600, (s / 60) % 60, s % 60, t, PIT_FREQUENCE);
}

static void cmd_mem(int argc, char *argv[]) {
    (void)argc; (void)argv;
    uint64_t libres = pmm_pages_libres(), totales = pmm_pages_totales();
    kprintf("RAM (PMM) : %lu Mio libres sur %lu Mio (%lu pages de 4 Kio utilisees)\n",
            libres * 4 / 1024, totales * 4 / 1024, totales - libres);
    kheap_stats();
    kprintf("Coherence du tas : %s\n", kheap_verifier() ? "OK" : "CORROMPU");
}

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

static void cmd_carte(int argc, char *argv[]) {
    (void)argc; (void)argv;
    struct limine_memmap_response *carte = info_carte_memoire;
    uint64_t utilisable = 0;
    kprintf("Carte memoire fournie par Limine (%lu entrees) :\n", carte->entry_count);
    for (uint64_t i = 0; i < carte->entry_count; i++) {
        struct limine_memmap_entry *e = carte->entries[i];
        kprintf("  0x%-11lx - 0x%-11lx %s\n", e->base, e->base + e->length, nom_type_memoire(e->type));
        if (e->type == LIMINE_MEMMAP_USABLE) utilisable += e->length;
    }
    kprintf("Total utilisable : %lu Mio\n", utilisable / (1024 * 1024));
}

static void cmd_cpu(int argc, char *argv[]) {
    (void)argc; (void)argv;
    uint32_t a, b, c, d;

    /* Feuille 0 : le nom du fabricant, en 12 caractères dans EBX, EDX, ECX. */
    char fabricant[13];
    cpuid(0, &a, &b, &c, &d);
    memcpy(fabricant, &b, 4); memcpy(fabricant + 4, &d, 4); memcpy(fabricant + 8, &c, 4);
    fabricant[12] = '\0';

    /* Feuilles 0x80000002 à 4 : le nom commercial, 48 caractères. */
    char modele[49] = "(inconnu)";
    cpuid(0x80000000, &a, &b, &c, &d);
    if (a >= 0x80000004) {
        for (uint32_t i = 0; i < 3; i++) {
            cpuid(0x80000002 + i, &a, &b, &c, &d);
            memcpy(modele + i * 16, &a, 4); memcpy(modele + i * 16 + 4, &b, 4);
            memcpy(modele + i * 16 + 8, &c, 4); memcpy(modele + i * 16 + 12, &d, 4);
        }
        modele[48] = '\0';
    }

    kprintf("Fabricant : %s\nModele    : %s\n", fabricant, modele);
    kprintf("EFER.LMA (mode long) = %lu, CR0.PG (pagination) = %lu, CR0.WP = %lu\n",
            (lire_msr(0xC0000080) >> 10) & 1, (lire_cr0() >> 31) & 1, (lire_cr0() >> 16) & 1);
    kprintf("CR3 (notre PML4) = 0x%lx, EFER.NXE (bit NX) = %lu\n",
            lire_cr3() & ~0xFFFul, (lire_msr(0xC0000080) >> 11) & 1);
    if (info_bootloader) kprintf("Demarre par %s %s\n", info_bootloader->name, info_bootloader->version);
    if (info_framebuffer) kprintf("Ecran : %lux%lu, %u bits/pixel\n",
                                  info_framebuffer->width, info_framebuffer->height, info_framebuffer->bpp);
}

static void cmd_demo(int argc, char *argv[]) {
    const char *quoi = argc > 1 ? argv[1] : "";
    if      (strcmp(quoi, "pmm") == 0)    demo_pmm();
    else if (strcmp(quoi, "vmm") == 0)    demo_vmm();
    else if (strcmp(quoi, "tas") == 0)    demo_kheap();
    else if (strcmp(quoi, "taches") == 0) demo_multitache();
    else if (strcmp(quoi, "int3") == 0) {
        __asm__ volatile ("int3");   /* Le gestionnaire affiche un message et revient */
        kprintf("Retour apres int3 : OK\n");
    } else {
        kprintf("Usage : demo pmm | vmm | tas | taches | int3\n");
    }
}

static void cmd_redemarrer(int argc, char *argv[]) {
    (void)argc; (void)argv;
    kprintf("Redemarrage...\n");
    /* Méthode classique : demander au contrôleur clavier (8042) d'activer
     * la ligne RESET du processeur. Oui, c'est le contrôleur CLAVIER. */
    __asm__ volatile ("cli");
    while (inb(0x64) & 2) {}    /* Attendre que son tampon d'entrée soit vide */
    outb(0x64, 0xFE);
    /* Plan B : un triple fault volontaire (IDT vide + interruption). */
    struct { uint16_t limite; uint64_t base; } __attribute__((packed)) idt_vide = { 0, 0 };
    __asm__ volatile ("lidt %0; int3" : : "m"(idt_vide));
    arreter();
}

static void cmd_eteindre(int argc, char *argv[]) {
    (void)argc; (void)argv;
    kprintf("Extinction...\n");
    /* Le vrai moyen passe par ACPI (lire les tables du firmware), qu'on n'a
     * pas encore. Les machines virtuelles acceptent un raccourci : */
    outw(0x604, 0x2000);    /* QEMU récent */
    outw(0xB004, 0x2000);   /* Anciens QEMU, Bochs */
    outw(0x4004, 0x3400);   /* VirtualBox */
    kprintf("Extinction impossible sur cette machine : le CPU est arrete.\n");
    arreter();
}

/* La table des commandes : ajouter une commande = ajouter une ligne ici. */
struct commande {
    const char *nom;
    void (*fonction)(int argc, char *argv[]);
    const char *aide;
};

static const struct commande commandes[] = {
    { "aide",       cmd_aide,       "affiche cette liste" },
    { "effacer",    cmd_effacer,    "efface l'ecran" },
    { "echo",       cmd_echo,       "affiche ses arguments" },
    { "ps",         cmd_ps,         "liste les taches" },
    { "mem",        cmd_mem,        "memoire physique et tas" },
    { "carte",      cmd_carte,      "carte memoire fournie par Limine" },
    { "cpu",        cmd_cpu,        "processeur et registres de controle" },
    { "temps",      cmd_temps,      "temps depuis le demarrage" },
    { "demo",       cmd_demo,       "demo pmm | vmm | tas | taches | int3" },
    { "redemarrer", cmd_redemarrer, "redemarre la machine" },
    { "eteindre",   cmd_eteindre,   "eteint la machine (QEMU)" },
};
#define NB_COMMANDES (sizeof(commandes) / sizeof(commandes[0]))

static void cmd_aide(int argc, char *argv[]) {
    (void)argc; (void)argv;
    kprintf("Commandes disponibles :\n");
    for (size_t i = 0; i < NB_COMMANDES; i++) {
        kprintf("  %-12s%s\n", commandes[i].nom, commandes[i].aide);
    }
}

void shell_lancer(void) {
    static char ligne[LONGUEUR_MAX];
    char *mots[MOTS_MAX];

    fb_set_couleur(0x7F, 0xFF, 0x7F);
    kprintf("\nBienvenue dans sos64. Tape 'aide' pour la liste des commandes.\n");
    for (;;) {
        fb_set_couleur(0xFF, 0xD0, 0x60);
        kprintf("sos64> ");
        fb_set_couleur(0xE0, 0xE0, 0xE0);

        lire_ligne(ligne, sizeof(ligne));
        int argc = decouper(ligne, mots, MOTS_MAX);
        if (argc == 0) continue;   /* Ligne vide */

        bool trouvee = false;
        for (size_t i = 0; i < NB_COMMANDES; i++) {
            if (strcmp(mots[0], commandes[i].nom) == 0) {
                commandes[i].fonction(argc, mots);
                trouvee = true;
                break;
            }
        }
        if (!trouvee) kprintf("Commande inconnue : %s (tape 'aide')\n", mots[0]);
    }
}
