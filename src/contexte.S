/*
 * contexte.S — Le changement de contexte : LE cœur du multitâche.
 *
 *   void changer_contexte(uint64_t *sauver_rsp, uint64_t nouveau_rsp);
 *                                 %rdi                %rsi
 *
 * Idée clé : l'état d'une tâche suspendue est ENTIÈREMENT sur sa pile.
 * Pour passer de la tâche A à la tâche B, il suffit donc :
 *   1. d'empiler les registres de A sur la pile de A ;
 *   2. de noter où est le sommet de cette pile (RSP) ;
 *   3. de charger le RSP de B ;
 *   4. de dépiler les registres de B, qu'elle avait empilés la dernière
 *      fois qu'elle a appelé cette même fonction ;
 *   5. RET : on "revient" dans B, là où elle s'était arrêtée.
 *
 * On ne sauve QUE les registres "callee-saved" de l'ABI System V
 * (rbx, rbp, r12 à r15) : changer_contexte est appelée comme une fonction
 * C, donc l'appelant a déjà considéré les autres comme écrasés.
 * RIP n'a pas besoin d'être sauvé à part : c'est l'adresse de retour,
 * déjà empilée par le CALL.
 */
.section .text
.global changer_contexte
changer_contexte:
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)      /* *sauver_rsp = RSP de la tâche qui s'en va */
    movq %rsi, %rsp        /* À partir d'ici, on est sur la pile de l'autre tâche ! */
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    ret

/*
 * Première exécution d'une tâche neuve. tache_creer() a préparé sa pile
 * pour que le RET ci-dessus atterrisse ici, avec r12 = fonction et
 * r13 = argument (dépilés comme s'ils avaient été sauvés).
 */
.global tache_trampoline
tache_trampoline:
    sti                    /* On arrive d'un contexte où les interruptions étaient coupées */
    movq %r13, %rdi        /* 1er argument */
    xorl %ebp, %ebp        /* RBP = 0 : la pile d'appels s'arrête ici */
    call *%r12             /* La fonction de la tâche */
    call tache_terminer    /* Si elle revient, la tâche est finie (ne revient jamais) */
    ud2

.section .note.GNU-stack, "", @progbits
