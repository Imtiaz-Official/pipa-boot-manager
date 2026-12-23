/*
 * Linked for physical load at 0xa0080000 — where pipa ABL actually places
 * the Image (base 0xa0000000 + kernel_offset 0x80000). Measured via ADRP.
 * image_size in the ARM64 header must equal the on-disk Image size (no stack,
 * no appended DTB) so ABL can find a trailing DTB at _start + image_size.
 */
ENTRY(_start)

PHDRS
{
	text PT_LOAD FLAGS(5); /* read + execute */
	bss  PT_LOAD FLAGS(6); /* read + write */
}

SECTIONS
{
	. = 0xa0080000;

	.text.boot : {
		KEEP(*(.text.boot))
	} :text

	.text : ALIGN(64) {
		*(.text*)
		. = ALIGN(2048);
		KEEP(*(.vectors))
	} :text

	.rodata : ALIGN(64) {
		*(.rodata*)
	} :text

	.data : ALIGN(64) {
		*(.data*)
	} :text

	/* End of the on-disk Image (objcopy stops at the last file byte). */
	_image_end = .;

	.bss (NOLOAD) : ALIGN(4096) {
		__bss_start = .;
		*(.bss*)
		*(COMMON)
		__bss_end = .;
	} :bss

	/* Stack in DRAM above the Image; not part of image_size. */
	. = ALIGN(16);
	. += 0x100000; /* ufdt/libfdt overlay potrzebuje >>64KB */
	__stack_top = .;
	_end = .;

	/DISCARD/ : {
		*(.comment*)
		*(.note*)
		*(.eh_frame*)
	}
}
