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
#include "cpu.h"
#include "boot.h"
#include "demo.h"
#include "shell.h"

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

/* Informations de démarrage, partagées avec le reste du noyau (boot.h). */
struct limine_memmap_response *info_carte_memoire;
struct limine_bootloader_info_response *info_bootloader;
struct limine_framebuffer *info_framebuffer;

/* Affiche une ligne "[ok] ..." en vert : le démarrage se lit d'un coup d'oeil. */
static void ok(const char *quoi) {
    fb_set_couleur(0x7F, 0xFF, 0x7F);
    kprintf("[ok] ");
    fb_set_couleur(0xE0, 0xE0, 0xE0);
    kprintf("%s\n", quoi);
}

/* Le point d'entrée (voir ENTRY(kmain) dans linker.ld). */
void kmain(void) {
    serial_init();   /* En tout premier : c'est notre filet de sécurité. */

    if (!LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision)) {
        serial_puts("ERREUR : revision du protocole Limine non supportee.\n");
        arreter();
    }

    if (requete_fb.response != NULL && requete_fb.response->framebuffer_count > 0) {
        info_framebuffer = requete_fb.response->framebuffers[0];
        fb_init(info_framebuffer);
    } else {
        serial_puts("Attention : pas de framebuffer, sortie serie uniquement.\n");
    }
    info_bootloader = requete_info.response;
    info_carte_memoire = requete_memmap.response;

    fb_set_couleur(0x7F, 0xFF, 0x7F);
    kprintf("sos64 - noyau 64 bits\n\n");
    fb_set_couleur(0xE0, 0xE0, 0xE0);

    if (requete_memmap.response == NULL || requete_hhdm.response == NULL
        || requete_adresse_noyau.response == NULL) {
        kprintf("ERREUR : Limine n'a pas fourni carte memoire, HHDM ou adresse du noyau.\n");
        arreter();
    }

    gdt_init();
    ok("GDT + TSS");
    idt_init();
    ok("IDT : 32 exceptions + 16 IRQ");

    pmm_init(requete_memmap.response, requete_hhdm.response->offset);
    ok("Memoire physique (PMM)");
    vmm_init(requete_memmap.response, requete_adresse_noyau.response);
    ok("Memoire virtuelle (VMM, W^X)");
    kheap_init();
    ok("Tas du noyau (kmalloc)");

    pic_init();                  /* IRQ 0-15 -> vecteurs 32-47, tout masqué   */
    pit_init();                  /* IRQ 0 : timer                             */
    clavier_init();              /* IRQ 1 : clavier PS/2                      */
    serial_activer_reception();  /* IRQ 4 : caractères reçus sur le port série */
    __asm__ volatile ("sti");    /* On ouvre les vannes ! */
    ok("Interruptions (PIC, timer, clavier, serie)");

    taches_init();               /* kmain devient la tâche 0 */
    ok("Multitache");

    declencher_test();           /* Ne fait rien sans TEST=... */

    shell_lancer();              /* Ne revient jamais */
}
