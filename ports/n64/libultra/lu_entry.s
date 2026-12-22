# lu_entry.s - where the libultra build starts.  The boot code (IPL3) has
# copied the ROM's first megabyte after its header (from 0x1000) to
# 0x80000400 and jumps here.  This copies any more of the program by DMA,
# clears its uninitialised data, and calls boot() (lu_sys.c) on a stack of
# its own.
	.set noreorder
	.set noat
	.section .start, "ax"
	.globl lu_entry
lu_entry:
	# the rest of the program, past the first megabyte
	la	$t0, _codeRomEnd
	li	$t1, 0x101000
	sltu	$t2, $t1, $t0
	beqz	$t2, 2f
	nop
	lui	$t3, 0xA460		# PI registers
1:	lw	$t2, 0x10($t3)		# wait while the PI is busy
	andi	$t2, $t2, 3
	bnez	$t2, 1b
	nop
	li	$t2, 0x00100400		# RAM: 0x80000400 + 1 MB, physical
	sw	$t2, 0x00($t3)
	li	$t2, 0x10101000		# ROM: 0x1000 + 1 MB
	sw	$t2, 0x04($t3)
	subu	$t2, $t0, $t1
	addiu	$t2, $t2, -1
	sw	$t2, 0x0C($t3)		# length - 1: starts the copy to RAM
1:	lw	$t2, 0x10($t3)
	andi	$t2, $t2, 3
	bnez	$t2, 1b
	nop
2:	# clear .bss
	la	$t0, _bssStart
	la	$t1, _bssEnd
3:	sltu	$t2, $t0, $t1
	beqz	$t2, 4f
	nop
	sw	$zero, 0($t0)
	sw	$zero, 4($t0)
	sw	$zero, 8($t0)
	sw	$zero, 12($t0)
	b	3b
	addiu	$t0, $t0, 16
4:	la	$gp, _gp
	la	$sp, lu_boot_stack + 8192 - 16
	la	$t0, boot
	jr	$t0
	nop
