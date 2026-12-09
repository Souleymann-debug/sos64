#pragma once
#include <stdint.h>

/*
 * L'état du CPU au moment de l'exception, tel qu'il est empilé par le CPU
 * puis par isr_commun (isr.S). L'ordre des champs = l'ordre en mémoire,
 * du bas de la pile (dernier push) vers le haut (premier push).
 */
struct cadre_interruption {
    /* Empilés par isr_commun (dans l'ordre inverse des push) */
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    /* Empilés par le trampoline */
    uint64_t vecteur;
    uint64_t code_erreur;
    /* Empilés par le CPU */
    uint64_t rip, cs, rflags, rsp, ss;
};

void idt_init(void);

/* Interruptions matérielles : on enregistre une fonction par IRQ (0 à 15). */
typedef void (*gestionnaire_irq)(struct cadre_interruption *cadre);
void irq_installer(uint8_t irq, gestionnaire_irq fonction);
