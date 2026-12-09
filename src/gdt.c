/*
 * gdt.c — Notre propre GDT (Global Descriptor Table) et notre TSS.
 *
 * Rappel : en 64 bits, la segmentation est presque morte (base et limite
 * ignorées pour le code et les données). La GDT sert encore à :
 *   1. dire au CPU dans quel ring on tourne (0 = noyau, 3 = utilisateur) ;
 *   2. dire que le code est du 64 bits (bit L) ;
 *   3. pointer vers le TSS, qui indique quelles piles utiliser lors
 *      d'une interruption.
 *
 * Référence : manuel Intel SDM, volume 3A, chapitres 3.4.5 et 7.7.
 */
#include <stdint.h>
#include "gdt.h"

/* ------------------------------------------------------------------------
 * Un descripteur "classique" : 8 octets, avec des champs découpés en
 * morceaux pour des raisons historiques (compatibilité avec le 80286 !).
 * ------------------------------------------------------------------------ */
struct descripteur {
    uint16_t limite_basse;   /* bits 0-15 de la limite (ignorée en 64 bits) */
    uint16_t base_basse;     /* bits 0-15 de la base (ignorée en 64 bits)   */
    uint8_t  base_milieu;    /* bits 16-23 de la base                       */
    uint8_t  acces;          /* octet d'accès, voir ci-dessous              */
    uint8_t  limite_flags;   /* 4 bits de limite (16-19) + 4 bits de flags  */
    uint8_t  base_haute;     /* bits 24-31 de la base                       */
} __attribute__((packed));   /* packed : aucun octet de bourrage ajouté     */

/*
 * L'octet d'accès, bit par bit :
 *   7   P   : présent (doit valoir 1)
 *   6-5 DPL : niveau de privilège du segment (0 = noyau, 3 = utilisateur)
 *   4   S   : 1 = segment de code/données, 0 = segment "système" (TSS...)
 *   3   E   : 1 = exécutable (code), 0 = données
 *   2   DC  : direction/conforming, on laisse à 0
 *   1   RW  : code -> lisible ; données -> modifiable
 *   0   A   : "accédé", le CPU le met à 1 tout seul
 */
#define ACCES_CODE_NOYAU     0x9A  /* 1 00 1 1 0 1 0 */
#define ACCES_DONNEES_NOYAU  0x92  /* 1 00 1 0 0 1 0 */
#define ACCES_CODE_USER      0xFA  /* 1 11 1 1 0 1 0 */
#define ACCES_DONNEES_USER   0xF2  /* 1 11 1 0 0 1 0 */
#define ACCES_TSS            0x89  /* 1 00 0 1001 : présent, système, "TSS 64 bits disponible" */

/*
 * Les 4 flags (nibble haut de limite_flags) :
 *   bit 3 G  : granularité (limite en pages de 4 Kio)
 *   bit 2 DB : 1 = segment 32 bits. DOIT valoir 0 si L = 1.
 *   bit 1 L  : 1 = code 64 bits   <-- LE bit important ici
 *   bit 0    : libre pour l'OS
 */
#define FLAGS_CODE64  0xA   /* G=1, DB=0, L=1 */
#define FLAGS_DONNEES 0xC   /* G=1, DB=1 (ignoré en 64 bits, valeur d'usage) */

/* ------------------------------------------------------------------------
 * Le TSS (Task State Segment) 64 bits. À l'origine il servait au
 * "changement de tâche matériel" (abandonné en 64 bits). Aujourd'hui il ne
 * sert plus qu'à stocker des pointeurs de pile :
 *   - rsp0 : pile chargée quand une interruption fait passer de ring 3 à 0 ;
 *   - ist[0..6] : piles "de secours" qu'une entrée de l'IDT peut exiger,
 *     quel que soit le ring. Indispensable pour le double fault : si la pile
 *     courante est corrompue, le gestionnaire doit tourner sur une pile saine.
 * ------------------------------------------------------------------------ */
struct tss {
    uint32_t reserve0;
    uint64_t rsp[3];         /* rsp0, rsp1, rsp2 (on n'utilise que rsp0) */
    uint64_t reserve1;
    uint64_t ist[7];         /* IST1 à IST7 (ist[0] = IST1)              */
    uint64_t reserve2;
    uint16_t reserve3;
    uint16_t iomap_base;     /* Position de la carte des ports d'E/S      */
} __attribute__((packed));

_Static_assert(sizeof(struct descripteur) == 8, "un descripteur fait 8 octets");
_Static_assert(sizeof(struct tss) == 104, "le TSS 64 bits fait 104 octets");

/* Le descripteur de TSS est "étendu" à 16 octets en 64 bits, car la base
 * (l'adresse du TSS) fait 64 bits : il occupe donc DEUX cases de la GDT. */
struct gdt {
    struct descripteur nul;
    struct descripteur code_noyau;
    struct descripteur donnees_noyau;
    struct descripteur donnees_user;
    struct descripteur code_user;
    struct descripteur tss_bas;      /* comme un descripteur normal...       */
    uint32_t tss_base_tres_haute;    /* ...+ bits 32-63 de l'adresse du TSS  */
    uint32_t tss_reserve;
} __attribute__((packed));

/* Ce que l'instruction LGDT attend : taille - 1, puis adresse de la table. */
struct gdtr {
    uint16_t limite;
    uint64_t base;
} __attribute__((packed));

#define TAILLE_PILE (16 * 1024)
static uint8_t pile_ring0[TAILLE_PILE] __attribute__((aligned(16)));
static uint8_t pile_double_fault[TAILLE_PILE] __attribute__((aligned(16)));

static struct tss tss;
static struct gdt gdt;

static struct descripteur faire_descripteur(uint8_t acces, uint8_t flags) {
    /* Base = 0, limite = maximum : de toute façon ignorées en 64 bits. */
    return (struct descripteur){
        .limite_basse = 0xFFFF,
        .base_basse = 0,
        .base_milieu = 0,
        .acces = acces,
        .limite_flags = (uint8_t)((flags << 4) | 0x0F),
        .base_haute = 0,
    };
}

void gdt_init(void) {
    /* --- 1. Remplir le TSS --- */
    /* Les piles x86 descendent : on donne l'adresse de FIN du tableau. */
    tss.rsp[0] = (uint64_t)(pile_ring0 + TAILLE_PILE);
    tss.ist[IST_DOUBLE_FAULT - 1] = (uint64_t)(pile_double_fault + TAILLE_PILE);
    /* iomap_base >= taille du TSS = "pas de carte de ports" : en ring 3,
     * toute instruction IN/OUT sera interdite. C'est ce qu'on veut. */
    tss.iomap_base = sizeof(struct tss);

    /* --- 2. Remplir la GDT --- */
    gdt.nul           = (struct descripteur){0};   /* Obligatoire : l'entrée 0 est toujours nulle. */
    gdt.code_noyau    = faire_descripteur(ACCES_CODE_NOYAU, FLAGS_CODE64);
    gdt.donnees_noyau = faire_descripteur(ACCES_DONNEES_NOYAU, FLAGS_DONNEES);
    gdt.donnees_user  = faire_descripteur(ACCES_DONNEES_USER, FLAGS_DONNEES);
    gdt.code_user     = faire_descripteur(ACCES_CODE_USER, FLAGS_CODE64);

    uint64_t base = (uint64_t)&tss;
    uint32_t limite = sizeof(struct tss) - 1;
    gdt.tss_bas = (struct descripteur){
        .limite_basse = (uint16_t)(limite & 0xFFFF),
        .base_basse   = (uint16_t)(base & 0xFFFF),
        .base_milieu  = (uint8_t)((base >> 16) & 0xFF),
        .acces        = ACCES_TSS,
        .limite_flags = (uint8_t)((limite >> 16) & 0x0F),  /* flags = 0 : limite en octets */
        .base_haute   = (uint8_t)((base >> 24) & 0xFF),
    };
    gdt.tss_base_tres_haute = (uint32_t)(base >> 32);
    gdt.tss_reserve = 0;

    /* --- 3. Charger la GDT dans le CPU --- */
    struct gdtr gdtr = { .limite = sizeof(gdt) - 1, .base = (uint64_t)&gdt };
    __asm__ volatile ("lgdt %0" : : "m"(gdtr) : "memory");

    /*
     * --- 4. Recharger les registres de segment ---
     * LGDT ne change PAS les registres de segment : ils gardent en cache
     * les anciens descripteurs (ceux de Limine). Il faut les recharger.
     *
     * Pour CS, impossible de faire "mov ..., %cs" : seul un saut ou un
     * retour "lointain" (far) peut le changer. Astuce classique : on empile
     * le nouveau CS puis l'adresse de retour, et on exécute LRETQ, qui
     * dépile les deux d'un coup.
     */
    __asm__ volatile (
        "pushq %[code]\n\t"          /* nouveau CS                         */
        "leaq 1f(%%rip), %%rax\n\t"  /* adresse de l'étiquette 1 ci-dessous */
        "pushq %%rax\n\t"            /* adresse de retour                  */
        "lretq\n\t"                  /* "retourne" en 1: avec CS = 0x08    */
        "1:\n\t"
        "movw %[donnees], %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%ss\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        :
        : [code] "i"(SEL_CODE_NOYAU), [donnees] "i"(SEL_DONNEES_NOYAU)
        : "rax", "memory"
    );

    /* --- 5. Charger le TSS (Task Register) --- */
    __asm__ volatile ("ltr %0" : : "r"((uint16_t)SEL_TSS) : "memory");
}
