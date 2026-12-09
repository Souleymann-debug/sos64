/*
 * idt.c — L'IDT (Interrupt Descriptor Table) et le gestionnaire d'exceptions.
 *
 * L'IDT contient 256 "portes" (gates) de 16 octets. On remplit les 32
 * premières (exceptions du processeur) et les 16 suivantes (interruptions
 * matérielles du PIC). Les autres (appels système...) viendront plus tard.
 *
 * Référence : Intel SDM vol. 3A, chapitre 6 "Interrupt and Exception Handling".
 */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "idt.h"
#include "gdt.h"
#include "kprintf.h"
#include "fb.h"
#include "pic.h"

struct porte_idt {
    uint16_t adresse_basse;   /* bits 0-15 de l'adresse du gestionnaire     */
    uint16_t selecteur;       /* segment de code à utiliser (dans la GDT)   */
    uint8_t  ist;             /* bits 0-2 : pile IST du TSS (0 = aucune)    */
    uint8_t  type_attributs;  /* P | DPL | 0 | type                         */
    uint16_t adresse_milieu;  /* bits 16-31                                 */
    uint32_t adresse_haute;   /* bits 32-63                                 */
    uint32_t reserve;
} __attribute__((packed));

_Static_assert(sizeof(struct porte_idt) == 16, "une porte d'IDT fait 16 octets");

/*
 * type_attributs = 0x8E :
 *   bit 7     P   = 1     présente
 *   bits 6-5  DPL = 00    seul le ring 0 peut déclencher ce vecteur avec "int n"
 *   bits 3-0  type = 1110 "interrupt gate" 64 bits : le CPU désactive les
 *                         interruptions (IF = 0) en entrant dans le gestionnaire.
 *   (1111 serait une "trap gate", qui laisse IF inchangé.)
 */
#define PORTE_INTERRUPTION 0x8E

struct idtr {
    uint16_t limite;
    uint64_t base;
} __attribute__((packed));

static struct porte_idt idt[256];
extern const uint64_t table_isr[48];   /* Définie dans isr.S */
static gestionnaire_irq gestionnaires_irq[16];

static void definir_porte(uint8_t vecteur, uint64_t adresse, uint8_t ist) {
    idt[vecteur] = (struct porte_idt){
        .adresse_basse  = (uint16_t)(adresse & 0xFFFF),
        .selecteur      = SEL_CODE_NOYAU,
        .ist            = ist,
        .type_attributs = PORTE_INTERRUPTION,
        .adresse_milieu = (uint16_t)((adresse >> 16) & 0xFFFF),
        .adresse_haute  = (uint32_t)(adresse >> 32),
        .reserve        = 0,
    };
}

void idt_init(void) {
    for (uint8_t v = 0; v < 48; v++) {
        definir_porte(v, table_isr[v], 0);
    }
    /* Le double fault tourne sur sa propre pile (IST1, préparée dans gdt.c).
     * Si la pile courante est cassée, c'est la seule façon de survivre. */
    definir_porte(8, table_isr[8], IST_DOUBLE_FAULT);

    struct idtr idtr = { .limite = sizeof(idt) - 1, .base = (uint64_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(idtr) : "memory");
}

/* ------------------------------------------------------------------------
 * Le gestionnaire en C, appelé par isr_commun.
 * ------------------------------------------------------------------------ */

static const char *noms_exceptions[32] = {
    "Division par zero (#DE)", "Debug (#DB)", "NMI", "Point d'arret (#BP)",
    "Overflow (#OF)", "Bound range (#BR)", "Instruction invalide (#UD)",
    "Coprocesseur absent (#NM)", "Double fault (#DF)", "Coprocessor overrun",
    "TSS invalide (#TS)", "Segment absent (#NP)", "Erreur de pile (#SS)",
    "General protection (#GP)", "Page fault (#PF)", "Reserve",
    "Erreur x87 (#MF)", "Alignement (#AC)", "Machine check (#MC)",
    "Erreur SIMD (#XM)", "Virtualisation (#VE)", "Control protection (#CP)",
    "Reserve", "Reserve", "Reserve", "Reserve", "Reserve", "Reserve",
    "Reserve", "VMM communication (#VC)", "Securite (#SX)", "Reserve",
};

static uint64_t lire_cr2(void) {
    uint64_t v;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(v));
    return v;
}

/* Le code d'erreur d'un page fault est un ensemble de bits : on le traduit. */
static void expliquer_page_fault(uint64_t code) {
    kprintf("  Adresse fautive (CR2) : 0x%lx\n", lire_cr2());
    kprintf("  Cause : %s, lors d'une %s, en mode %s%s\n",
            (code & 1) ? "violation de droits sur une page presente"
                       : "page non presente",
            (code & 2) ? "ecriture" : "lecture",
            (code & 4) ? "utilisateur" : "noyau",
            (code & 16) ? " (recuperation d'instruction)" : "");
}

/*
 * Remonte la pile d'appels grâce à RBP (on compile avec -fno-omit-frame-pointer).
 * Chaque fonction commence par "push %rbp; mov %rsp, %rbp" : [rbp] contient
 * donc le RBP de l'appelant, et [rbp + 8] l'adresse de retour.
 * Pour retrouver le nom de la fonction : addr2line -e build/kernel.elf ADRESSE
 */
static void afficher_pile_appels(uint64_t rbp) {
    kprintf("Pile d'appels (addr2line -e build/kernel.elf <adresse>) :\n");
    for (int i = 0; i < 10 && rbp >= 0xffff800000000000ul && (rbp & 7) == 0; i++) {
        uint64_t *cadre = (uint64_t *)rbp;
        uint64_t retour = cadre[1];
        if (retour == 0) break;
        kprintf("  #%d 0x%lx\n", i, retour);
        rbp = cadre[0];
    }
}

void irq_installer(uint8_t irq, gestionnaire_irq fonction) {
    if (irq < 16) gestionnaires_irq[irq] = fonction;
}

static void gestionnaire_exception(struct cadre_interruption *c);

/*
 * Point d'entrée unique, appelé par isr_commun (isr.S) pour TOUS les vecteurs.
 * On aiguille : 0-31 = exceptions du CPU, 32-47 = interruptions matérielles.
 */
void gestionnaire_interruption(struct cadre_interruption *c) {
    if (c->vecteur < 32) {
        gestionnaire_exception(c);
        return;
    }
    uint8_t irq = (uint8_t)(c->vecteur - 32);

    /* IRQ 7 et 15 peuvent être "fantômes" (spurious) : le PIC les signale
     * mais aucun périphérique ne les a demandées. Il ne faut alors PAS
     * envoyer d'EOI (sauf au maître pour une IRQ 15 fantôme). */
    if (pic_irq_fantome(irq)) return;

    /* "End Of Interrupt" : on prévient le PIC. Sans ça, il n'enverra plus
     * jamais d'interruption de priorité égale ou inférieure.
     * On l'envoie AVANT d'appeler le gestionnaire : celui du timer peut
     * changer de tâche, et la nouvelle tâche ne repassera peut-être jamais
     * par ici. Sans danger : les interruptions restent coupées (IF = 0)
     * jusqu'au IRETQ, le PIC ne peut donc pas nous ré-interrompre. */
    pic_eoi(irq);

    if (gestionnaires_irq[irq] != NULL) gestionnaires_irq[irq](c);
}

static void gestionnaire_exception(struct cadre_interruption *c) {
    /* Cas particulier : int3 n'est pas une erreur. C'est un point d'arrêt
     * volontaire, on peut reprendre l'exécution juste après. */
    if (c->vecteur == 3) {
        kprintf("[int3] point d'arret a RIP=0x%lx, on continue.\n", c->rip);
        return;   /* -> isr_commun -> iretq -> retour dans le code interrompu */
    }

    fb_set_couleur(0xFF, 0x50, 0x50);
    kprintf("\n*** EXCEPTION %lu : %s ***\n", c->vecteur,
            c->vecteur < 32 ? noms_exceptions[c->vecteur] : "inconnue");
    fb_set_couleur(0xE0, 0xE0, 0xE0);

    kprintf("  Code d'erreur : 0x%lx\n", c->code_erreur);
    if (c->vecteur == 14) expliquer_page_fault(c->code_erreur);

    kprintf("  RIP=0x%lx  CS=0x%lx  RFLAGS=0x%lx\n", c->rip, c->cs, c->rflags);
    kprintf("  RSP=0x%lx  SS=0x%lx\n", c->rsp, c->ss);
    kprintf("  RAX=0x%lx RBX=0x%lx RCX=0x%lx RDX=0x%lx\n", c->rax, c->rbx, c->rcx, c->rdx);
    kprintf("  RSI=0x%lx RDI=0x%lx RBP=0x%lx\n", c->rsi, c->rdi, c->rbp);
    kprintf("  R8=0x%lx R9=0x%lx R10=0x%lx R11=0x%lx\n", c->r8, c->r9, c->r10, c->r11);
    kprintf("  R12=0x%lx R13=0x%lx R14=0x%lx R15=0x%lx\n", c->r12, c->r13, c->r14, c->r15);

    /* Pour un double fault, la pile d'origine est probablement inutilisable. */
    if (c->vecteur != 8) afficher_pile_appels(c->rbp);

    kprintf("Systeme arrete.\n");
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
