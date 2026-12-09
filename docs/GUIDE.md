# os64 : un noyau x86_64 minimal en C, démarré par Limine

Ce dossier contient un noyau 64 bits qui démarre dans QEMU (en BIOS **et** en UEFI),
affiche du texte à l'écran et sur le port série, puis prouve qu'il tourne bien en
mode long en lisant les registres du CPU.

![Capture QEMU](capture-qemu.png)

---

## 1. Ce que contient le projet

```
os64/
├── Makefile            Compilation du noyau + construction de l'ISO + lancement QEMU
├── linker.ld           Où le noyau est placé en mémoire virtuelle, et avec quels droits
├── limine.conf         Configuration du bootloader (menu, chemin du noyau)
├── include/limine.h    En-tête officiel du protocole Limine (licence 0BSD)
├── src/
│   ├── kernel.c        Point d'entrée kmain() : requêtes Limine, initialisations, puis le shell
│   ├── shell.c/.h      Le mini-shell : lecture de ligne, découpage en mots, table de commandes
│   ├── demo.c/.h       Les démonstrations (commande `demo`) et les tests `make run TEST=...`
│   ├── boot.h          Infos fournies par Limine, partagées (carte mémoire, framebuffer...)
│   ├── cpu.h           Accès aux registres système : MSR, CR0-CR4, CPUID, arreter()
│   ├── serial.c/.h     Pilote du port série COM1 (notre console de debug)
│   ├── gdt.c/.h        Notre GDT (segments ring 0 / ring 3) et notre TSS (piles d'interruption)
│   ├── idt.c/.h        L'IDT et le gestionnaire C qui affiche un rapport d'exception
│   ├── isr.S           Trampolines assembleur des 32 exceptions (sauvegarde des registres, iretq)
│   ├── pmm.c/.h        Allocateur de pages physiques (bitmap, 1 bit par page de 4 Kio)
│   ├── vmm.c/.h        Nos tables de pages (map/unmap/traduction, droits W^X par section)
│   ├── kheap.c/.h      Le tas du noyau : kmalloc / kfree (blocs avec en-tête et pied)
│   ├── pic.c/.h        PIC 8259 : remappage des IRQ sur 32-47, EOI (+ relais via le LAPIC)
│   ├── pit.c/.h        Timer PIT à 100 Hz, attendre_ms()
│   ├── clavier.c/.h    Clavier PS/2 AZERTY (IRQ 1) et file d'entrée partagée avec le port série
│   ├── tache.c/.h      Ordonnanceur round-robin préemptif : création, dormir, fin de tâche
│   ├── contexte.S      Changement de contexte (bascule de pile) et trampoline des tâches neuves
│   ├── fb.c/.h         Console texte dessinée pixel par pixel dans le framebuffer
│   ├── font8x8.h       Police bitmap 8x8 (domaine public)
│   ├── kprintf.c/.h    Un printf minimal (%s %c %d %u %x %p, préfixe l, largeur %-8s / %5lu)
│   ├── string.c/.h     memcpy, memset, memmove, memcmp, strlen, strcmp
│   └── io.h            outb/inb/outw : instructions IN/OUT en assembleur en ligne
└── docs/GUIDE.md       Ce document
```

Le dossier `limine/` (binaires du bootloader) est téléchargé automatiquement au
premier `make`. Il n'est pas versionné (voir `.gitignore`).

---

## 2. Installation

> **Hypothèse** : je ne connais pas encore ton système. Je couvre Linux et
> Windows via WSL2. Si tu es sur macOS, dis-le moi, c'est faisable aussi.

Ce dont on a besoin :

| Outil | Rôle |
|---|---|
| `clang` + `lld` | Compilateur et éditeur de liens qui savent viser "x86_64 sans OS" |
| `make`, `git` | Construction et téléchargement de Limine |
| `gcc` ou `cc` de l'hôte | Uniquement pour compiler le petit utilitaire `limine` qui s'exécute sur TA machine |
| `xorriso` | Fabrique l'image ISO amorçable |
| `qemu-system-x86_64` | La machine virtuelle |
| `ovmf` (optionnel) | Firmware UEFI pour QEMU, pour `make run-uefi` |

### Linux

**Debian / Ubuntu / Linux Mint**
```bash
sudo apt update
sudo apt install build-essential clang lld make git xorriso qemu-system-x86 ovmf
```

**Fedora**
```bash
sudo dnf install clang lld make git gcc xorriso qemu-system-x86 edk2-ovmf
```

**Arch Linux**
```bash
sudo pacman -S clang lld make git gcc xorriso qemu-desktop edk2-ovmf
```

> **À vérifier** : le chemin du firmware UEFI change selon la distribution.
> Le Makefile utilise par défaut celui d'Ubuntu (`/usr/share/OVMF/OVMF_CODE_4M.fd`).
> Sur Fedora c'est en général `/usr/share/edk2/ovmf/OVMF_CODE.fd`, sur Arch
> `/usr/share/edk2/x64/OVMF_CODE.4m.fd`. Trouve-le avec
> `find /usr/share -iname 'OVMF_CODE*'` puis : `make run-uefi OVMF=/le/chemin`.

### Windows avec WSL2

1. Dans un PowerShell **administrateur** : `wsl --install -d Ubuntu`, puis redémarre.
2. Ouvre "Ubuntu" et installe les paquets de la section Debian/Ubuntu ci-dessus.
3. **Travaille dans le système de fichiers Linux** (`~/os64`), pas dans `/mnt/c/...` :
   les accès à `/mnt/c` sont très lents et les permissions y sont bizarres.
4. Affichage :
   - **Windows 11** : WSLg est intégré, la fenêtre QEMU s'ouvre toute seule avec `make run`.
   - **Windows 10 sans WSLg** : pas de fenêtre possible, utilise
     `make run QEMU_EXTRA="-display none"`. Tu verras tout dans le terminal grâce
     au port série. Pour quitter QEMU : `Ctrl+C`.
   - Alternative : installe QEMU pour Windows et lance l'ISO générée depuis
     Windows (`qemu-system-x86_64 -cdrom \\wsl$\Ubuntu\home\<toi>\os64\os64.iso`).

### Vérifier l'installation
```bash
clang --version && ld.lld --version && xorriso -version | head -1 && qemu-system-x86_64 --version
```

---

## 3. Compiler et lancer

```bash
cd os64
make            # compile le noyau, télécharge Limine (1re fois), crée os64.iso
make run        # démarre en BIOS dans QEMU
make run-uefi   # démarre en UEFI (nécessite OVMF)
make clean      # supprime build/ et l'ISO
```

Tu dois voir dans ton **terminal** (port série) et dans la **fenêtre QEMU** :

```
sos64 - noyau 64 bits

[ok] GDT + TSS
[ok] IDT : 32 exceptions + 16 IRQ
...
[ok] Multitache

Bienvenue dans sos64. Tape 'aide' pour la liste des commandes.
sos64> aide
Commandes disponibles :
  aide        affiche cette liste
  ps          liste les taches
  mem         memoire physique et tas
  ...
```

Tu peux taper dans la fenêtre QEMU (clavier AZERTY) **ou** dans le terminal
(le port série arrive dans la même file d'entrée).

Testé de mon côté sur Ubuntu 24.04, Clang 18, QEMU 8.2, Limine 11.4.1, en BIOS et en UEFI.

> Pourquoi pas d'accents dans les messages du noyau ? Parce que la police ne
> contient que l'ASCII (0 à 127), et que les chaînes C sont en UTF-8 : "é" fait
> 2 octets qui s'afficheraient comme 2 caractères bizarres. Gérer l'UTF-8 est un
> bon petit exercice pour plus tard.

---

## 4. Pourquoi Limine, et ce qu'il fait à ta place

### Le problème
Un PC x86 démarre aujourd'hui encore comme un 8086 de 1978 (en BIOS) : 16 bits,
1 Mio de mémoire adressable. Pour arriver dans un `kmain()` en C 64 bits, il faut
traverser trois modes du processeur. Écrire tout ça soi-même est formateur, mais
c'est des semaines de travail en assembleur avec un debug très pénible (une erreur =
la machine redémarre sans message). Limine fait ce trajet pour nous, et nous livre
un CPU dans un état propre et **documenté**
([spécification du protocole](https://github.com/limine-bootloader/limine-protocol/blob/trunk/PROTOCOL.md)).

### Le détail de ce que Limine fait

1. **Il est chargé par le firmware.** En BIOS, le firmware lit le premier secteur
   (512 octets, le MBR) et saute dedans en mode réel 16 bits. En UEFI, le firmware
   charge `BOOTX64.EFI` déjà en 64 bits. Limine gère les deux, d'où l'ISO "hybride".
2. **(BIOS) Active la ligne A20**, une bizarrerie historique qui sinon fait
   "boucler" les adresses au-delà de 1 Mio.
3. **Récupère la carte mémoire** auprès du firmware (`int 0x15, E820` en BIOS,
   `GetMemoryMap()` en UEFI). C'est ce que tu vois s'afficher. Sans elle, tu ne
   sais pas quelle RAM tu as le droit d'utiliser.
4. **Choisit un mode vidéo** (VBE en BIOS, GOP en UEFI) et te donne l'adresse du
   framebuffer, sa taille et le format de ses pixels.
5. **Lit ton noyau ELF** sur le disque (il comprend ISO9660 et FAT) et charge chaque
   segment `PT_LOAD` en mémoire physique, avec les droits définis dans `linker.ld`.
6. **Construit les tables de pagination** (PML4 → PDPT → PD → PT, 4 niveaux) :
   - ton noyau à `0xffffffff80000000` (les 2 derniers Gio, le "higher half") ;
   - **toute** la mémoire physique à `0xffff800000000000` + adresse physique : c'est
     la **HHDM** (Higher Half Direct Map). Pour lire l'adresse physique `P`, tu lis
     simplement `P + hhdm_offset`. Extrêmement pratique pour écrire ton gestionnaire
     de mémoire.
7. **Passe en mode protégé puis en mode long** : charge une GDT, active `CR4.PAE`,
   met `EFER.LME = 1`, charge `CR3` avec la PML4, active `CR0.PG`, puis fait un saut
   lointain dans un segment de code 64 bits. C'est exactement ce que prouvent les
   lignes `EFER.LMA`, `CR0.PG` et `CR4.PAE` affichées par le noyau.
8. **Prépare une pile** (au moins 64 Kio), **désactive les interruptions** (`IF = 0`),
   puis **répond aux requêtes** trouvées dans ton binaire et saute sur `kmain`.

### Ce que Limine ne fait PAS (et que tu vas écrire)
- Pas d'**IDT** : la moindre exception (division par zéro, page fault) provoque
  un "triple fault" et QEMU s'arrête. C'est la prochaine étape logique.
- Sa **GDT** est fournie mais elle vit dans la mémoire du bootloader, qui sera
  "récupérable" : il faudra installer la tienne (avec un TSS).
- Pas de **gestion de la mémoire** : allouer, libérer, créer tes propres tables de pages.
- Pas d'**interruptions matérielles** (PIC/APIC, timer, clavier).

### Si un jour tu veux le remplacer
C'est un excellent projet "niveau 2". L'ordre conseillé : 1) d'abord apprendre en
écrivant **ta propre GDT et tes tables de pages** dans ce noyau (tu feras la moitié
du travail d'un bootloader, mais avec un environnement qui marche autour) ;
2) ensuite écrire un petit chargeur **UEFI** (plus simple qu'en BIOS : on est déjà
en 64 bits) ; 3) en dernier, la version BIOS 16 → 32 → 64 bits en assembleur pur.
Grâce à la spécification du protocole Limine, tu peux même écrire un chargeur
compatible et garder ton noyau tel quel.

---

## 5. Le compilateur : pourquoi Clang plutôt qu'un GCC "cross"

Le `gcc` de ta distribution vise **Linux** : il suppose une libc, un format
d'exécutable Linux, des appels système... Tout cela est faux dans ton noyau. Le
wiki OSDev recommande donc de compiler un **cross-compilateur** `x86_64-elf-gcc`,
qui vise "x86_64, aucun OS".

**Clang, lui, est un cross-compilateur par conception** : `--target=x86_64-unknown-none-elf`
suffit, sans rien recompiler. C'est pour ça que c'est le choix par défaut du Makefile.
Ça t'économise environ 30 minutes de compilation et quelques pièges.

### Si tu préfères GCC (optionnel)
C'est formateur et la plupart des tutoriels OSDev l'utilisent. Résumé :

```bash
sudo apt install build-essential bison flex libgmp3-dev libmpc-dev libmpfr-dev texinfo
export PREFIX="$HOME/opt/cross" TARGET=x86_64-elf PATH="$HOME/opt/cross/bin:$PATH"

# Prends les DERNIÈRES versions stables sur https://ftp.gnu.org/gnu/binutils/ et
# https://ftp.gnu.org/gnu/gcc/ (à la rédaction : GCC 16.2.0 ; vérifie binutils).
BINUTILS=binutils-X.Y ; GCC=gcc-16.2.0
# (télécharge et extrais $BINUTILS.tar.xz et $GCC.tar.xz ici)

mkdir build-binutils && cd build-binutils
../$BINUTILS/configure --target=$TARGET --prefix="$PREFIX" --with-sysroot --disable-nls --disable-werror
make -j$(nproc) && make install && cd ..

mkdir build-gcc && cd build-gcc
../$GCC/configure --target=$TARGET --prefix="$PREFIX" --disable-nls --enable-languages=c --without-headers --disable-hosted-libstdcxx
make -j$(nproc) all-gcc all-target-libgcc && make install-gcc install-target-libgcc
```

Puis `make TOOLCHAIN=gcc`. Ajoute la ligne `export PATH=...` à ton `~/.bashrc`.
Détails : <https://wiki.osdev.org/GCC_Cross-Compiler>.

> Point d'attention : la `libgcc` compilée ainsi utilise la "red zone" (voir plus
> bas). Le wiki OSDev explique comment la recompiler sans (`Libgcc_without_red_zone`).
> On n'en a pas besoin aujourd'hui car notre code n'appelle pas `libgcc`.

---

## 6. Chaque option de compilation, expliquée

| Option | Pourquoi |
|---|---|
| `-ffreestanding` | Il n'y a pas de libc. Seuls les en-têtes "freestanding" fournis par le compilateur (`stdint.h`, `stddef.h`, `stdbool.h`, `stdarg.h`) sont permis. |
| `-fno-stack-protector` | Le "canari" de pile appelle `__stack_chk_fail`, une fonction de la libc qui n'existe pas ici. |
| `-fno-PIC` + `-mcmodel=kernel` | Le noyau a une adresse fixe dans les 2 derniers Gio : le compilateur peut utiliser des adresses 32 bits signées, plus courtes. |
| `-mno-red-zone` | **Critique.** L'ABI x86_64 autorise une fonction à utiliser 128 octets *sous* le pointeur de pile sans le décaler. Le jour où une interruption arrive, le CPU empile ses données exactement là et écrase tes variables. Bug aléatoire, cauchemar à trouver. |
| `-mno-sse -mno-mmx -mno-80387` | On interdit les registres flottants/vectoriels : le noyau devrait les sauvegarder à chaque interruption. On les réactivera plus tard, si besoin, de façon contrôlée. |
| `-fno-asynchronous-unwind-tables` | Pas de tables `.eh_frame` (utiles aux exceptions C++, inutiles ici). |
| `-fno-omit-frame-pointer` | Garde `rbp` : permettra d'afficher une pile d'appels quand le noyau paniquera. |
| `-nostdlib -static` (lien) | Pas de libc, pas de bibliothèque dynamique : un seul binaire autonome. |
| `-z max-page-size=0x1000` | Aligne les segments sur 4 Kio, la taille d'une page x86. |

---

## 7. Déboguer

- **Le port série d'abord.** Si l'écran reste noir, regarde le terminal.
- **Une exception** affiche maintenant un rapport (vecteur, registres, adresse fautive).
  Pour savoir quelle ligne de C correspond à `RIP` : `addr2line -f -e build/kernel.elf 0xffffffff80001b9c`.
- **Triple fault** (QEMU s'arrête ou redémarre) : `make run QEMU_EXTRA="-d int,cpu_reset"`
  affiche chaque exception avec l'état des registres. Cherche `v=0e` (page fault),
  `v=0d` (general protection), `v=06` (instruction invalide).
- **GDB** : `make run QEMU_EXTRA="-s -S"` (QEMU attend), puis dans un autre terminal :
  ```
  gdb build/kernel.elf
  (gdb) target remote :1234
  (gdb) break kmain
  (gdb) continue
  ```
- **Désassembler** : `objdump -d build/kernel.elf | less` pour voir ce que le
  compilateur a réellement produit.

---

## 8. Mes hypothèses et limites (à lire)

- **Hypothèse** : machine hôte x86_64 (Linux ou WSL2). Sur un Mac Apple Silicon,
  tout marche mais QEMU émule le x86 (plus lent).
- **Limine 11.4.1 épinglé** (dernière version au 9 décembre 2026). L'API évolue
  entre versions majeures : ne mets pas à jour sans relire le changelog.
- **Framebuffer 32 bits uniquement**, et la fonction `pixel()` suppose 8 bits par
  composante. C'est le cas de QEMU et de quasiment tout le matériel UEFI, mais pas garanti.
- **Seul le premier framebuffer** est utilisé (plusieurs écrans = ignorés).
- **`memmove` octet par octet** : le défilement de l'écran est lent. Normal pour
  l'instant, c'est un bon candidat d'optimisation.
- **Pas testé sur vraie machine.** Pour essayer : `sudo dd if=os64.iso of=/dev/sdX bs=4M`
  sur une clé USB (**attention, efface la clé, vérifie `sdX` trois fois**).

---

## 9. Prochaines étapes, dans l'ordre que je te conseille

1. ~~**GDT + TSS à toi**~~ : fait (`src/gdt.c`).
2. ~~**IDT + gestionnaires d'exceptions**~~ : fait (`src/idt.c`, `src/isr.S`).
   Pour les voir en action : `make run TEST=div` (ou `pf`, `ud`, `gp`, `pile`).
3. ~~**Allocateur de pages physiques**~~ : fait (`src/pmm.c`, bitmap). Test : `make run TEST=pmm`.
4. ~~**Pagination à toi**~~ : fait (`src/vmm.c`). Tests : `make run TEST=unmap` (ou `rodata`, `nx`).
   Reste à faire : récupérer la mémoire « bootloader récupérable » une fois qu'on n'en dépend plus.
5. ~~**Tas du noyau**~~ : fait (`src/kheap.c`). Tests : `make run TEST=kheap` (ou `debordement`).
6. ~~**Interruptions matérielles**~~ : fait avec le PIC 8259, le timer PIT et le clavier PS/2.
   Tape dans la fenêtre QEMU (clavier AZERTY) ou dans le terminal (port série).
7. ~~**Multitâche**~~ : fait (`src/tache.c`, `src/contexte.S`), tâches noyau préemptées à chaque tic.
8. ~~**Mini-shell**~~ : fait (`src/shell.c`). Tape `aide` au démarrage. Les démos d'avant
   sont devenues des commandes : `demo pmm`, `demo vmm`, `demo tas`, `demo taches`, `demo int3`.
   Ajouter une commande = écrire une fonction `cmd_xxx(argc, argv)` et ajouter une ligne
   au tableau `commandes[]`.
9. **APIC** à la place du PIC (indispensable pour le multi-cœurs).
10. **Mode utilisateur (ring 3)** et appels système.
