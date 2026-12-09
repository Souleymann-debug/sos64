#pragma once
#include <stdint.h>
#include <stddef.h>
#include "limine.h"

/*
 * PMM = Physical Memory Manager, le gestionnaire de mémoire PHYSIQUE.
 * Il distribue la RAM par pages de 4 Kio et répond à une seule question :
 * "quelle page de RAM est libre ?". Il ne s'occupe pas des adresses
 * virtuelles : ce sera le rôle du VMM (pagination), à l'étape suivante.
 */
#define TAILLE_PAGE 4096ul

void pmm_init(struct limine_memmap_response *carte, uint64_t decalage_hhdm);

/* Renvoie l'adresse PHYSIQUE d'une page libre de 4 Kio, ou 0 si la mémoire
 * est épuisée (la page 0 n'est jamais distribuée, 0 peut donc signifier "échec"). */
uint64_t pmm_alloc(void);

/* Rend une page obtenue avec pmm_alloc. */
void pmm_free(uint64_t adresse_physique);

uint64_t pmm_pages_libres(void);
uint64_t pmm_pages_totales(void);

/*
 * Le CPU ne travaille qu'avec des adresses VIRTUELLES (la pagination est
 * active). Pour lire ou écrire une page physique, on passe par la HHDM :
 * Limine a mappé toute la RAM physique à partir de ce décalage.
 */
extern uint64_t hhdm;
static inline void *phys_vers_virt(uint64_t phys) { return (void *)(phys + hhdm); }
static inline uint64_t virt_vers_phys(void *virt) { return (uint64_t)virt - hhdm; }
