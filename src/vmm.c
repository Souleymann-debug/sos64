/*
 * vmm.c — Nos propres tables de pages x86_64 (pagination à 4 niveaux).
 *
 * Une adresse virtuelle de 48 bits est découpée ainsi :
 *
 *   63      48 47    39 38    30 29    21 20    12 11         0
 *  [ signe   ][ PML4  ][ PDPT  ][  PD   ][  PT   ][ décalage  ]
 *               9 bits   9 bits   9 bits   9 bits    12 bits
 *
 * Chaque groupe de 9 bits est un indice (0 à 511) dans une table de 512
 * entrées de 8 octets (= exactement une page de 4 Kio). Le CPU part de la
 * PML4 (adresse physique dans CR3), lit l'entrée, qui donne l'adresse
 * physique de la table suivante, et ainsi de suite jusqu'à la PT, dont
 * l'entrée donne enfin la page physique. Les 12 derniers bits = position
 * dans la page.
 *
 * Les bits 48-63 doivent recopier le bit 47 (adresse "canonique"), d'où
 * les deux moitiés : 0x0000... (basse, pour les programmes) et 0xffff...
 * (haute, pour le noyau).
 */
#include <stddef.h>
#include "vmm.h"
#include "pmm.h"
#include "string.h"
#include "kprintf.h"

/* Bits 12 à 51 d'une entrée = adresse physique de la table/page suivante. */
#define PTE_ADRESSE 0x000ffffffffff000ul

/* Adresses fournies par le script de linker (linker.ld). On ne lit pas
 * leur valeur : c'est leur ADRESSE (&debut_text) qui nous intéresse. */
extern char debut_requetes[], fin_requetes[];
extern char debut_text[], fin_text[];
extern char debut_rodata[], fin_rodata[];
extern char debut_data[], fin_data[];

static uint64_t *pml4 = NULL;     /* Notre PML4, adresse virtuelle (HHDM) */
static uint64_t pml4_phys = 0;    /* ... et physique (pour CR3)          */
static uint64_t nb_tables = 0;    /* Pages consommées par les tables     */

static inline uint64_t indice(uint64_t virt, int niveau) {
    /* niveau 3 = PML4, 2 = PDPT, 1 = PD, 0 = PT */
    return (virt >> (12 + 9 * niveau)) & 0x1FF;
}

static inline void invalider_tlb(uint64_t virt) {
    /* Le TLB est un cache des traductions virtuel -> physique dans le CPU.
     * Après avoir modifié une entrée, il faut lui dire d'oublier l'ancienne. */
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
}

/*
 * Renvoie la table du niveau inférieur pointée par table[i].
 * Si elle n'existe pas et que "creer" est vrai, on la crée avec une page
 * neuve du PMM, remplie de zéros (= 512 entrées "non présentes").
 */
static uint64_t *table_suivante(uint64_t *table, uint64_t i, bool creer) {
    if (table[i] & PTE_PRESENT) {
        return phys_vers_virt(table[i] & PTE_ADRESSE);
    }
    if (!creer) return NULL;

    uint64_t nouvelle = pmm_alloc();
    if (nouvelle == 0) return NULL;
    nb_tables++;
    memset(phys_vers_virt(nouvelle), 0, TAILLE_PAGE);
    /* Les niveaux intermédiaires sont permissifs (écriture autorisée) :
     * c'est l'entrée FINALE (dans la PT) qui fixe les vrais droits.
     * Le CPU applique le plus restrictif de tous les niveaux traversés. */
    table[i] = nouvelle | PTE_PRESENT | PTE_ECRITURE;
    return phys_vers_virt(nouvelle);
}

/* Descend jusqu'à la PT et renvoie un pointeur vers l'entrée finale. */
static uint64_t *trouver_entree(uint64_t virt, bool creer) {
    uint64_t *table = pml4;
    for (int niveau = 3; niveau > 0; niveau--) {
        table = table_suivante(table, indice(virt, niveau), creer);
        if (table == NULL) return NULL;
    }
    return &table[indice(virt, 0)];
}

bool vmm_map(uint64_t virt, uint64_t phys, uint64_t drapeaux) {
    uint64_t *entree = trouver_entree(virt, true);
    if (entree == NULL) return false;        /* Plus de mémoire pour les tables */
    if (*entree & PTE_PRESENT) return false; /* Déjà mappée : probablement un bug */
    *entree = (phys & PTE_ADRESSE) | drapeaux | PTE_PRESENT;
    invalider_tlb(virt);
    return true;
}

uint64_t vmm_unmap(uint64_t virt) {
    uint64_t *entree = trouver_entree(virt, false);
    if (entree == NULL || !(*entree & PTE_PRESENT)) return 0;
    uint64_t phys = *entree & PTE_ADRESSE;
    *entree = 0;
    invalider_tlb(virt);
    return phys;
}

uint64_t vmm_traduire(uint64_t virt) {
    uint64_t *entree = trouver_entree(virt, false);
    if (entree == NULL || !(*entree & PTE_PRESENT)) return 0;
    return (*entree & PTE_ADRESSE) | (virt & 0xFFF);
}

/* Mappe une plage [virt, virt + taille) sur [phys, ...), page par page. */
static void mapper_plage(uint64_t virt, uint64_t phys, uint64_t taille, uint64_t drapeaux) {
    for (uint64_t decalage = 0; decalage < taille; decalage += TAILLE_PAGE) {
        if (!vmm_map(virt + decalage, phys + decalage, drapeaux)) {
            kprintf("VMM : echec du mapping de 0x%lx -> 0x%lx\n", virt + decalage, phys + decalage);
            for (;;) __asm__ volatile ("cli; hlt");
        }
    }
}

static inline uint64_t arrondi_inf(uint64_t x) { return x & ~(TAILLE_PAGE - 1); }
static inline uint64_t arrondi_sup(uint64_t x) { return (x + TAILLE_PAGE - 1) & ~(TAILLE_PAGE - 1); }

/* Mappe une section du noyau à son adresse virtuelle de lien. */
static void mapper_section(const char *nom, char *debut, char *fin, uint64_t drapeaux,
                           struct limine_executable_address_response *adr) {
    uint64_t v_debut = arrondi_inf((uint64_t)debut);
    uint64_t v_fin = arrondi_sup((uint64_t)fin);
    /* Le noyau est contigu en mémoire physique : même décalage partout. */
    uint64_t p_debut = v_debut - adr->virtual_base + adr->physical_base;
    mapper_plage(v_debut, p_debut, v_fin - v_debut, drapeaux);
    kprintf("  %s 0x%lx -> phys 0x%lx (%lu pages) %s%s\n", nom, v_debut, p_debut,
            (v_fin - v_debut) / TAILLE_PAGE,
            (drapeaux & PTE_ECRITURE) ? "RW" : "R-",
            (drapeaux & PTE_NX) ? "" : "X");
}

void vmm_init(struct limine_memmap_response *carte,
              struct limine_executable_address_response *adr) {
    /* 1. Une PML4 neuve, vide. */
    pml4_phys = pmm_alloc();
    pml4 = phys_vers_virt(pml4_phys);
    nb_tables = 1;
    memset(pml4, 0, TAILLE_PAGE);

    /* 2. Le noyau, section par section, avec les droits MINIMAUX :
     *    le code est exécutable mais pas modifiable, les données sont
     *    modifiables mais pas exécutables ("W^X" : jamais les deux). */
    kprintf("VMM : construction de nos tables de pages\n");
    mapper_section("requetes", debut_requetes, fin_requetes, PTE_ECRITURE | PTE_NX, adr);
    mapper_section(".text   ", debut_text,     fin_text,     0, adr);
    mapper_section(".rodata ", debut_rodata,   fin_rodata,   PTE_NX, adr);
    mapper_section(".data   ", debut_data,     fin_data,     PTE_ECRITURE | PTE_NX, adr);

    /* 3. La HHDM : on reproduit ce que faisait Limine (base revision 4+),
     *    sinon phys_vers_virt() cesserait de fonctionner, ainsi que la pile
     *    actuelle et les réponses de Limine, qui vivent dans la HHDM ! */
    uint64_t pages_hhdm = 0;
    for (uint64_t i = 0; i < carte->entry_count; i++) {
        struct limine_memmap_entry *e = carte->entries[i];
        uint64_t drapeaux = PTE_ECRITURE | PTE_NX;
        switch (e->type) {
        case LIMINE_MEMMAP_USABLE:
        case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE:
        case LIMINE_MEMMAP_EXECUTABLE_AND_MODULES:
        case LIMINE_MEMMAP_ACPI_RECLAIMABLE:
        case LIMINE_MEMMAP_ACPI_NVS:
        case LIMINE_MEMMAP_RESERVED_MAPPED:
            break;
        case LIMINE_MEMMAP_FRAMEBUFFER:
            drapeaux |= PTE_CACHE_WC;
            break;
        default:
            continue;   /* Réservée, défectueuse : on ne la mappe pas. */
        }
        uint64_t debut = arrondi_inf(e->base);
        uint64_t fin = arrondi_sup(e->base + e->length);
        mapper_plage(debut + hhdm, debut, fin - debut, drapeaux);
        pages_hhdm += (fin - debut) / TAILLE_PAGE;
    }
    kprintf("  HHDM     %lu pages (%lu Mio)\n", pages_hhdm, pages_hhdm * TAILLE_PAGE / (1024 * 1024));

    /* 4. Le grand saut : on charge CR3 avec NOTRE PML4. Si une seule
     *    page utilisée à cet instant (code, pile, framebuffer...) manque,
     *    on obtient immédiatement un page fault, voire un triple fault.
     *    Écrire CR3 vide aussi tout le TLB. */
    __asm__ volatile ("mov %0, %%cr3" : : "r"(pml4_phys) : "memory");

    kprintf("VMM : CR3 = 0x%lx, %lu pages de tables (%lu Kio)\n", pml4_phys,
            nb_tables, nb_tables * 4);
}
