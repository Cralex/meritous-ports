/* lu.ld - the libultra build's ROM and memory layout.
 *
 *   ROM 0x0000   the header and the boot code (lu_header.s, boot.6102)
 *   ROM 0x1000   the program, loaded at 0x80000400 (lu_entry.s)
 *   then         the game's data (an archive, lu_sys.c), read from the ROM
 *
 * In RAM after the program: its uninitialised data, then the heap up to
 * the framebuffers at the top of memory (lu_video.c). */
OUTPUT_FORMAT("elf32-bigmips")
OUTPUT_ARCH(mips)
ENTRY(lu_entry)

SECTIONS
{
	.boot 0xB0000000 : AT(0)
	{
		KEEP(*lu_header.o(.text))
		KEEP(*boot6102.o(.data))
	}

	.code 0x80000400 : AT(0x1000) SUBALIGN(16)
	{
		_codeStart = .;
		KEEP(*lu_entry.o(.start))
		*(.text .text.*)
		*(.rodata .rodata.* .rdata)
		*(EXCLUDE_FILE(*lu_data.o) .data EXCLUDE_FILE(*lu_data.o) .data.*)
		. = ALIGN(16);
		_gp = . + 0x7FF0;
		*(.sdata .sdata.*)
		*(.lit8)
		*(.lit4)
		. = ALIGN(16);
		_codeEnd = .;
	}
	_codeRomEnd = 0x1000 + SIZEOF(.code);

	.bss (NOLOAD) : SUBALIGN(16)
	{
		_bssStart = .;
		*(.sbss .sbss.*)
		*(.scommon)
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(16);
		_bssEnd = .;
	}
	end = .;

	.dat _codeRomEnd : AT(_codeRomEnd)
	{
		_datRomStart = .;
		KEEP(*lu_data.o(.data))
	}

	/DISCARD/ :
	{
		*(.MIPS.abiflags) *(.reginfo) *(.pdr) *(.comment) *(.gnu.attributes)
		*(.mdebug.*) *(.eh_frame*) *(.note*) *(.gptab*)
	}
}
