# =============================================================================
#  Makefile de "os64" — noyau x86_64 minimal démarré par Limine.
#
#  Cibles principales :
#    make            -> compile le noyau et construit l'image ISO amorçable
#    make run        -> lance l'ISO dans QEMU (BIOS)
#    make run-uefi   -> lance l'ISO dans QEMU (UEFI, nécessite OVMF)
#    make clean      -> supprime les fichiers compilés
#    make distclean  -> clean + supprime Limine téléchargé
#
#  Choix du compilateur :
#    make                      -> Clang (cross-compilateur "intégré", recommandé)
#    make TOOLCHAIN=gcc        -> GCC cross-compilateur x86_64-elf-gcc
# =============================================================================

# --- Version de Limine (épinglée : une mise à jour doit être un choix conscient)
LIMINE_VERSION := v11.4.1

# --- Chaîne de compilation ---------------------------------------------------
TOOLCHAIN ?= llvm
ifeq ($(TOOLCHAIN),llvm)
    # Clang est un cross-compilateur par nature : --target suffit pour
    # produire du code "x86_64 sans OS" (pas de Linux, pas de libc).
    CC := clang --target=x86_64-unknown-none-elf
    LD := ld.lld
else
    # GCC doit être COMPILÉ spécialement pour la cible x86_64-elf
    # (voir docs/GUIDE.md). Le gcc de ta distribution vise Linux, pas ton OS.
    CC := x86_64-elf-gcc
    LD := x86_64-elf-ld
endif

# --- Options de compilation (chacune est expliquée dans docs/GUIDE.md) --------
CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra \
    -ffreestanding \
    -fno-stack-protector \
    -fno-stack-check \
    -fno-PIC \
    -fno-asynchronous-unwind-tables \
    -fno-omit-frame-pointer \
    -m64 -march=x86-64 \
    -mno-80387 -mno-mmx -mno-sse -mno-sse2 \
    -mno-red-zone \
    -mcmodel=kernel \
    -Iinclude -Isrc \
    -MMD -MP

LDFLAGS := -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 -T linker.ld

# --- Fichiers ----------------------------------------------------------------
SRCS := $(wildcard src/*.c)
OBJS := $(patsubst src/%.c,build/%.o,$(SRCS))
KERNEL := build/kernel.elf
ISO := os64.iso

.PHONY: all run run-uefi clean distclean
all: $(ISO)

# Compilation de chaque .c en .o
build/%.o: src/%.c Makefile
	@mkdir -p build
	$(CC) $(CFLAGS) -c $< -o $@

# Édition de liens : tous les .o -> un seul ELF, placé selon linker.ld
$(KERNEL): $(OBJS) linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@

# Téléchargement des binaires de Limine (une seule fois)
limine/limine:
	rm -rf limine
	git clone --depth=1 --branch=$(LIMINE_VERSION)-binary \
		https://github.com/limine-bootloader/limine.git limine
	$(MAKE) -C limine CC=cc

# Construction de l'ISO "hybride" : elle démarre en BIOS ET en UEFI.
$(ISO): $(KERNEL) limine.conf limine/limine
	rm -rf build/iso_root
	mkdir -p build/iso_root/boot/limine build/iso_root/EFI/BOOT
	cp $(KERNEL) build/iso_root/boot/kernel.elf
	cp limine.conf build/iso_root/boot/limine/
	cp limine/limine-bios.sys limine/limine-bios-cd.bin limine/limine-uefi-cd.bin \
		build/iso_root/boot/limine/
	cp limine/BOOTX64.EFI build/iso_root/EFI/BOOT/
	xorriso -as mkisofs -R -r -J \
		-b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table \
		-hfsplus -apm-block-size 2048 \
		--efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		build/iso_root -o $@ 2>/dev/null
	./limine/limine bios-install $@
	@echo "==> $@ prete. Lance-la avec : make run"

# -serial stdio : le port série COM1 s'affiche dans ton terminal.
# -no-reboot -no-shutdown : en cas de "triple fault", QEMU s'arrête au lieu
# de redémarrer en boucle, et on peut lire l'erreur (avec -d int).
# QEMU_EXTRA : options en plus, par ex. sans fenêtre graphique (WSL sans WSLg) :
#   make run QEMU_EXTRA="-display none"
# ou pour déboguer les exceptions / triple faults :
#   make run QEMU_EXTRA="-d int,cpu_reset"
QEMU_EXTRA ?=
QEMU_FLAGS := -M q35 -m 256M -serial stdio -no-reboot -no-shutdown $(QEMU_EXTRA)

run: $(ISO)
	qemu-system-x86_64 $(QEMU_FLAGS) -cdrom $(ISO)

# Chemin du firmware UEFI (paquet "ovmf"). Adapte-le si ta distribution
# l'installe ailleurs : make run-uefi OVMF=/chemin/vers/OVMF_CODE.fd
OVMF ?= /usr/share/OVMF/OVMF_CODE_4M.fd
run-uefi: $(ISO)
	qemu-system-x86_64 $(QEMU_FLAGS) \
		-drive if=pflash,unit=0,format=raw,file=$(OVMF),readonly=on \
		-cdrom $(ISO)

clean:
	rm -rf build $(ISO)

distclean: clean
	rm -rf limine

-include $(OBJS:.o=.d)
