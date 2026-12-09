/*
 * isr.S — Les "trampolines" d'interruption (ISR = Interrupt Service Routine).
 *
 * Syntaxe AT&T (celle de GCC/Clang) : "mov source, destination",
 * registres préfixés par %, constantes par $.
 *
 * Pourquoi de l'assembleur ? Quand une exception survient, le CPU empile
 * automatiquement sur la pile :
 *
 *     SS, RSP, RFLAGS, CS, RIP        (toujours, 5 x 8 octets)
 *     code d'erreur                   (SEULEMENT pour certaines exceptions)
 *
 * puis saute à l'adresse indiquée dans l'IDT. Une fonction C ne sait pas
 * gérer ça : elle ne sauvegarde pas tous les registres, et elle se termine
 * par RET alors qu'il faut IRETQ (qui dépile RIP, CS, RFLAGS, RSP, SS).
 *
 * Chaque trampoline :
 *   1. empile un faux code d'erreur (0) si le CPU n'en a pas mis, pour que
 *      la pile ait TOUJOURS la même forme ;
 *   2. empile son numéro de vecteur ;
 *   3. saute dans isr_commun, qui sauvegarde tout et appelle le C.
 */

/* Exception SANS code d'erreur : on en empile un faux. */
.macro ISR_SANS_CODE num
isr\num:
    pushq $0
    pushq $\num
    jmp isr_commun
.endm

/* Exception AVEC code d'erreur : le CPU l'a déjà empilé. */
.macro ISR_AVEC_CODE num
isr\num:
    pushq $\num
    jmp isr_commun
.endm

.section .text

/* Les 32 exceptions du processeur. Celles avec code d'erreur sont
 * listées dans le manuel Intel (SDM vol. 3A, table 6-1) :
 * 8, 10, 11, 12, 13, 14, 17, 21, 29, 30. */
ISR_SANS_CODE 0     /* #DE Division par zéro               */
ISR_SANS_CODE 1     /* #DB Debug                           */
ISR_SANS_CODE 2     /*     NMI                             */
ISR_SANS_CODE 3     /* #BP Point d'arrêt (instruction int3) */
ISR_SANS_CODE 4     /* #OF Overflow                        */
ISR_SANS_CODE 5     /* #BR Bound range                     */
ISR_SANS_CODE 6     /* #UD Instruction invalide            */
ISR_SANS_CODE 7     /* #NM Coprocesseur absent             */
ISR_AVEC_CODE 8     /* #DF Double fault                    */
ISR_SANS_CODE 9     /*     (obsolète)                      */
ISR_AVEC_CODE 10    /* #TS TSS invalide                    */
ISR_AVEC_CODE 11    /* #NP Segment absent                  */
ISR_AVEC_CODE 12    /* #SS Erreur de segment de pile       */
ISR_AVEC_CODE 13    /* #GP General protection              */
ISR_AVEC_CODE 14    /* #PF Page fault                      */
ISR_SANS_CODE 15    /*     (réservé)                       */
ISR_SANS_CODE 16    /* #MF Erreur flottante x87            */
ISR_AVEC_CODE 17    /* #AC Alignement                      */
ISR_SANS_CODE 18    /* #MC Machine check                   */
ISR_SANS_CODE 19    /* #XM Erreur flottante SIMD           */
ISR_SANS_CODE 20    /* #VE Virtualisation                  */
ISR_AVEC_CODE 21    /* #CP Control protection              */
ISR_SANS_CODE 22
ISR_SANS_CODE 23
ISR_SANS_CODE 24
ISR_SANS_CODE 25
ISR_SANS_CODE 26
ISR_SANS_CODE 27
ISR_SANS_CODE 28
ISR_AVEC_CODE 29    /* #VC                                 */
ISR_AVEC_CODE 30    /* #SX Sécurité                        */
ISR_SANS_CODE 31

/* Les 16 interruptions MATÉRIELLES (IRQ 0 à 15), que le PIC envoie sur les
 * vecteurs 32 à 47 après remappage (voir pic.c). Aucune n'a de code d'erreur. */
.irp n, 32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
ISR_SANS_CODE \n
.endr

/*
 * Partie commune. À l'entrée, la pile contient (du haut vers le bas) :
 *   vecteur, code d'erreur, RIP, CS, RFLAGS, RSP, SS
 * On y ajoute les 15 registres généraux. L'ordre des push ci-dessous doit
 * correspondre EXACTEMENT (à l'envers) à "struct cadre_interruption" dans
 * idt.h, puisque le C va lire cette zone de pile comme une structure.
 */
isr_commun:
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    /* Alignement : le CPU aligne RSP sur 16 avant d'empiler ses 5 valeurs
     * (40 octets). + code (8) + vecteur (8) + 15 registres (120) = 176,
     * un multiple de 16. RSP est donc aligné sur 16 au moment du CALL,
     * comme l'exige l'ABI System V. */
    movq %rsp, %rdi          /* 1er argument = pointeur vers le cadre */
    cld                      /* L'ABI exige le drapeau de direction à 0 */
    call gestionnaire_interruption

    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    addq $16, %rsp           /* On retire vecteur + code d'erreur */
    iretq                    /* Retour là où l'exception a eu lieu */

/* Table des adresses des 48 trampolines (32 exceptions + 16 IRQ), lue par idt.c. */
.section .rodata
.global table_isr
table_isr:
.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
    .quad isr\n
.endr

/* Indique à l'éditeur de liens que la pile n'a pas besoin d'être exécutable. */
.section .note.GNU-stack, "", @progbits
