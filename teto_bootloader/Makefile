CC      = aarch64-linux-gnu-gcc
OBJCOPY = aarch64-linux-gnu-objcopy
OBJDUMP = aarch64-linux-gnu-objdump

# Optional appended DTB for ABL. Override: make DTB=/path/to/pipa.dtb
DTB ?= pipa.dtb

CFLAGS = -O2 -Wall -Wextra -ffreestanding -nostdlib -nostartfiles \
         -mgeneral-regs-only -fno-stack-protector -fno-pic -fno-builtin \
         -fno-strict-aliasing \
         -DNDEBUG -static -I. -Ilibfdt -Ilibufdt -Ilibufdt/include
ifeq ($(findstring clang,$(CC)),)
CFLAGS += -fno-tree-loop-distribute-patterns
endif
CFLAGS += $(EXTRA_CFLAGS)
LDFLAGS = -T linker.ld -Wl,--build-id=none -Wl,-n

.PHONY: all clean disasm assets

all: pipa_boot_manager.img teto_bootloader.img

LIBFDT_SRCS = libfdt/fdt.c libfdt/fdt_ro.c libfdt/fdt_rw.c libfdt/fdt_wip.c \
              libfdt/fdt_strerror.c libfdt/fdt_sw.c libfdt/fdt_overlay.c

LIBUFDT_SRCS = libufdt/ufdt_overlay.c libufdt/ufdt_convert.c libufdt/ufdt_node.c \
               libufdt/ufdt_node_pool.c libufdt/ufdt_prop_dict.c \
               libufdt/ufdt_sysdeps_boot.c libufdt/ufdt_qsort.c

SRCS = start.S main.c font.c font_ter232n.c ui.c ui_assets.c keys.c ufs.c gpt.c \
       blk.c f2fs.c ext4.c fat32.c fs.c vol.c inflate.c android_boot.c linux_boot.c \
       boot_state.c minilibc.c boot_cfg.c $(LIBFDT_SRCS) $(LIBUFDT_SRCS)

assets:
	python3 gen_ui_assets.py

pipa_boot_manager.elf: $(SRCS) \
		font_ter232n.h ui.h ui_assets.h keys.h ufs.h gpt.h blk.h f2fs.h ext4.h \
		fat32.h fs.h vol.h inflate.h android_boot.h linux_boot.h boot_state.h \
		minilibc.h boot_cfg.h pipa.h libfdt/libfdt.h libfdt/libfdt_env.h \
		libufdt/include/ufdt_overlay.h linker.ld
	$(CC) $(CFLAGS) $(LDFLAGS) $(SRCS) -o $@

pipa_boot_manager.bin: pipa_boot_manager.elf
	$(OBJCOPY) -O binary $< $@
	@python3 -c "import struct,sys; b=open('pipa_boot_manager.bin','rb').read(64); \
	  sz=struct.unpack_from('<Q',b,16)[0]; fs=__import__('os').path.getsize('pipa_boot_manager.bin'); \
	  print(f'image_size={sz} file={fs}'); \
	  sys.exit(0 if sz==fs else 1)"

pipa_boot_manager.Image.gz-dtb: pipa_boot_manager.bin
	gzip -n -c pipa_boot_manager.bin > pipa_boot_manager.bin.gz
	@if [ -f "$(DTB)" ]; then \
	  cat pipa_boot_manager.bin.gz "$(DTB)" > $@; \
	else \
	  echo "warning: $(DTB) missing; packing gzip without appended DTB"; \
	  cp pipa_boot_manager.bin.gz $@; \
	fi

pipa_boot_manager.img: pipa_boot_manager.Image.gz-dtb pack_bootimg.py
	python3 pack_bootimg.py \
		--kernel pipa_boot_manager.Image.gz-dtb \
		--base 0xa0000000 \
		--kernel_offset 0x00080000 \
		--ramdisk_offset 0x01000000 \
		--second_offset 0x00000000 \
		--tags_offset 0x00000100 \
		--header_version 0 \
		--pagesize 4096 \
		-o $@
	@echo "built $@"

teto_bootloader.img: pipa_boot_manager.img
	cp -f $< $@

disasm: pipa_boot_manager.elf
	$(OBJDUMP) -d $< | head -100

clean:
	rm -f pipa_boot_manager.elf pipa_boot_manager.bin pipa_boot_manager.bin.gz \
		pipa_boot_manager.Image.gz-dtb pipa_boot_manager.img \
		teto_bootloader.img
	rm -rf out
