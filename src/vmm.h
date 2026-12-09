#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "limine.h"

/*
 * VMM = Virtual Memory Manager. Il gère les TABLES DE PAGES, qui disent au
 * CPU : "l'adresse virtuelle V correspond à la page physique P, avec tels
 * droits". Le PMM fournit les pages physiques, le VMM les rend visibles.
 *
 * Drapeaux d'une entrée de table de pages (bits de l'entrée de 64 bits) :
 */
#define PTE_PRESENT  (1ul << 0)   /* La page existe. Sinon : page fault.          */
#define PTE_ECRITURE (1ul << 1)   /* Écriture autorisée (sinon lecture seule).     */
#define PTE_USER     (1ul << 2)   /* Accessible depuis le ring 3.                  */
#define PTE_PWT      (1ul << 3)   /* \                                              */
#define PTE_PCD      (1ul << 4)   /*  > 3 bits qui choisissent le type de cache     */
#define PTE_PAT      (1ul << 7)   /* /  (une case de la table PAT, voir vmm.c)      */
#define PTE_NX       (1ul << 63)  /* No eXecute : interdit d'exécuter du code ici. */

/* PAT[5] = Write-Combining selon la spec Limine : idéal pour le framebuffer
 * (les écritures sont regroupées avant d'être envoyées à la carte graphique). */
#define PTE_CACHE_WC (PTE_PAT | PTE_PWT)

void vmm_init(struct limine_memmap_response *carte,
              struct limine_executable_address_response *adresse_noyau);

/* Associe la page virtuelle "virt" à la page physique "phys" (alignées sur 4 Kio).
 * Renvoie false si la page virtuelle était déjà mappée ou si la mémoire manque. */
bool vmm_map(uint64_t virt, uint64_t phys, uint64_t drapeaux);

/* Retire le mapping de "virt" et renvoie l'adresse physique (0 si rien n'était mappé).
 * Ne libère PAS la page physique : c'est à l'appelant de faire pmm_free(). */
uint64_t vmm_unmap(uint64_t virt);

/* Traduit une adresse virtuelle en adresse physique (0 si non mappée),
 * en parcourant les 4 niveaux de tables exactement comme le fait le CPU. */
uint64_t vmm_traduire(uint64_t virt);
