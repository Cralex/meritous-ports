# lu_header.s - the ROM's header (64 bytes), followed by the boot code.
# Bytes 0x3B-0x3F follow the "advanced homebrew" header, as ed64romconfig
# writes it for the libdragon ROMs: cartridge ID "ED", and the save type,
# in byte 0x3F's top four bits (n64_save.c reads it): LU_SAVETYPE, set by
# the Makefile (FlashRAM is 5, 32 KB of SRAM 3).
	.section .text
	.word	0x80371240		# PI timing
	.word	0x0000000F		# clock rate
	.word	lu_entry		# where the program goes and starts
	.word	0x0000144C		# libultra 2.0L
	.word	0, 0			# checksums: makemask writes them
	.word	0, 0
	.ascii	"Meritous"		# the name: 20 bytes
	.space	12
	.word	0
	.byte	0, 0, 0
	.ascii	"N"			# a cartridge
	.ascii	"ED"			# the advanced homebrew header
	.byte	0x00			# region: none
#ifndef LU_SAVETYPE
#define LU_SAVETYPE 3
#endif
	.byte	(LU_SAVETYPE << 4) | 2	# the save type; region-free
