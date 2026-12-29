	.set noreorder
	.set noat

# Runs compiled units back to back. See "Units" in arm_jit.cpp for the rules.
#
# While units run:
#   $s0  the running CPU's time, relative to the start of the timeslice
#   $s1  an instruction may only start while $s0 < $s1
#   $s2  low word of nds_timer at the start of the timeslice
#   $s3  arm_jit_back, where C++ helpers return with their cycles in $v0
#   $s4  the running CPU's armcpu_t
#   $s5  its ArmRunEnv
#   $a2  address of the next instruction, whenever a unit is left or entered
# 0..47($sp) is scratch space for units.

#define CPU_INSTRUCT_ADR 8
#define CPU_CPSR         80
#define CPU_FREEZE       184

#define ENV_CPU        0
#define ENV_PROC       4
#define ENV_PAGES      8
#define ENV_LAST       12
#define ENV_LAST_MASK  16
#define ENV_LINE       20
#define ENV_STOP       24
#define ENV_RESCHEDULE 28
#define ENV_EXECUTE    32
#define ENV_FREEZE_BUS 36
#define ENV_STEP_ARM   40
#define ENV_STEP_THUMB 44

# What a C++ helper expects: the instruction's address, the last code fetch and the clock.
.macro SYNC
	sw	$a2, CPU_INSTRUCT_ADR($s4)
	lw	$t0, ENV_LAST_MASK($s5)
	lw	$t1, ENV_LAST($s5)
	and	$t0, $t0, $a2
	sw	$t0, 0($t1)
	addu	$t0, $s2, $s0
	lui	$t1, %hi(nds_timer)
	sw	$t0, %lo(nds_timer)($t1)
.endm

# s32 arm_jit_run(fn, s32 self, s32 limit, u32 base, const ArmRunEnv *env)
# PSP GCC passes env in $t0. Returns the CPU's new time.
	.globl arm_jit_run
	.ent arm_jit_run
arm_jit_run:
	addiu	$sp, $sp, -96
	sw	$ra, 92($sp)
	sw	$gp, 88($sp)
	sw	$fp, 84($sp)
	sw	$s5, 68($sp)
	sw	$s4, 64($sp)
	sw	$s3, 60($sp)
	sw	$s2, 56($sp)
	sw	$s1, 52($sp)
	sw	$s0, 48($sp)
	move	$s0, $a1
	move	$s1, $a2
	move	$s2, $a3
	move	$s5, $t0
	lw	$s4, ENV_CPU($s5)
	lui	$s3, %hi(arm_jit_back)
	addiu	$s3, $s3, %lo(arm_jit_back)
	jr	$a0
	lw	$a2, CPU_INSTRUCT_ADR($s4)

	.globl arm_jit_back
arm_jit_back:
	lw	$t0, ENV_PROC($s5)
	sllv	$v0, $v0, $t0
	addu	$s0, $s0, $v0

# Go on at instruct_adr, if the scheduler has nothing to do.
	.globl arm_jit_next
arm_jit_next:
	slt	$t0, $s0, $s1
	beq	$t0, $zero, arm_jit_done
	lw	$t1, ENV_RESCHEDULE($s5)
	lw	$t2, CPU_FREEZE($s4)
	lw	$t3, ENV_STOP($s5)
	lw	$t4, ENV_FREEZE_BUS($s5)
	lbu	$t1, 0($t1)
	and	$t2, $t2, $t3
	lw	$t4, 0($t4)
	or	$t1, $t1, $t2
	lw	$t5, ENV_EXECUTE($s5)
	or	$t1, $t1, $t4
	bne	$t1, $zero, arm_jit_done
	lbu	$t5, 0($t5)
	beq	$t5, $zero, arm_jit_done
	lw	$a2, CPU_INSTRUCT_ADR($s4)
	lw	$t0, CPU_CPSR($s4)
	li	$t2, -4
	li	$t3, -2
	andi	$t0, $t0, 0x20
	movn	$t2, $t3, $t0
	and	$a2, $a2, $t2
	sw	$a2, CPU_INSTRUCT_ADR($s4)
	lw	$t1, ENV_PAGES($s5)
	ext	$t2, $a2, 14, 14
	sll	$t2, $t2, 2
	addu	$t1, $t1, $t2
	lw	$t1, 0($t1)
	ext	$t2, $a2, 1, 13
	sll	$t2, $t2, 2
	addu	$t1, $t1, $t2
	lw	$t9, 0($t1)
	beq	$t9, $zero, arm_jit_done
# Units take it that the last code fetch was their own first instruction.
	lw	$t4, ENV_LINE($s5)
	beq	$t4, $zero, 2f
	srl	$t2, $a2, 24
	li	$t3, 2
	bne	$t2, $t3, 4f
	lw	$t4, 0($t4)
	andi	$t2, $a2, 0x7E0
	beq	$t4, $t2, 1f
	nop
	b	3f
	nop
4:	sltiu	$t2, $t2, 3
	bne	$t2, $zero, 1f
	nop
2:	lw	$t4, ENV_LAST($s5)
	lw	$t4, 0($t4)
	bne	$t4, $a2, 3f
	nop
1:	jr	$t9
	nop
3:	bne	$t0, $zero, arm_jit_step_t
	nop
	b	arm_jit_step_a
	nop

# Leaves with the next instruction in $a2.
	.globl arm_jit_leave
arm_jit_leave:
	sw	$a2, CPU_INSTRUCT_ADR($s4)
	lw	$t0, ENV_LAST_MASK($s5)
	lw	$t1, ENV_LAST($s5)
	and	$t0, $t0, $a2
	sw	$t0, 0($t1)
arm_jit_done:
# A slow memory access added a large number to the time to end the run (JIT_LINK_STOP).
# The time itself can be a little below zero, so the number is taken off by rounding.
	lui	$t1, 0x8
	slt	$t0, $s0, $t1
	bne	$t0, $zero, 1f
	addu	$t1, $s0, $t1
	srl	$t1, $t1, 20
	sll	$t1, $t1, 20
	subu	$s0, $s0, $t1
1:	move	$v0, $s0
	lw	$s0, 48($sp)
	lw	$s1, 52($sp)
	lw	$s2, 56($sp)
	lw	$s3, 60($sp)
	lw	$s4, 64($sp)
	lw	$s5, 68($sp)
	lw	$fp, 84($sp)
	lw	$gp, 88($sp)
	lw	$ra, 92($sp)
	jr	$ra
	addiu	$sp, $sp, 96
	.end arm_jit_run

# The slot of the instruction at $a2 was just loaded into $t0.
	.globl arm_jit_link
arm_jit_link:
	beq	$t0, $zero, arm_jit_leave
	nop
	jr	$t0
	nop

# A direct branch helper returned: cycles in $v0, the target in $v1, fetch already done.
	.globl arm_jit_dyn
arm_jit_dyn:
	lw	$t0, ENV_PROC($s5)
	move	$a2, $v1
	sllv	$v0, $v0, $t0
	lw	$t1, ENV_PAGES($s5)
	ext	$t2, $a2, 14, 14
	sll	$t2, $t2, 2
	addu	$t1, $t1, $t2
	lw	$t1, 0($t1)
	ext	$t2, $a2, 1, 13
	sll	$t2, $t2, 2
	addu	$t1, $t1, $t2
	lw	$t0, 0($t1)
	addu	$s0, $s0, $v0
	beq	$t0, $zero, arm_jit_leave
	nop
	jr	$t0
	nop

# Go on at $a2, through a slot that has no fixed place yet.
	.globl arm_jit_goto
arm_jit_goto:
	sw	$a2, CPU_INSTRUCT_ADR($s4)
	lw	$t0, ENV_LAST_MASK($s5)
	lw	$t1, ENV_LAST($s5)
	and	$t0, $t0, $a2
	b	arm_jit_next
	sw	$t0, 0($t1)

# Slot entries that run one instruction, at $a2, through a C++ function.
.macro HELPER name, env
	.globl \name
\name:
	slt	$t0, $s0, $s1
	beq	$t0, $zero, arm_jit_leave
	nop
	SYNC
	lw	$t9, \env($s5)
	jr	$t9
	move	$ra, $s3
.endm
	HELPER arm_jit_step_a, ENV_STEP_ARM
	HELPER arm_jit_step_t, ENV_STEP_THUMB

.macro HELPER2 name, function
	.globl \name
\name:
	slt	$t0, $s0, $s1
	beq	$t0, $zero, arm_jit_leave
	nop
	SYNC
	lw	$a3, ENV_PROC($s5)
	j	\function
	move	$ra, $s3
.endm
	HELPER2 arm_jit_inner, arm_jit_group_inner
	HELPER2 arm_jit_inner_again, arm_jit_group_inner_again

# Not enough time for the whole segment at $a2. $ra: its ShortSegment, see arm_jit.cpp.
	.globl arm_jit_short
arm_jit_short:
	slt	$t0, $s0, $s1
	beq	$t0, $zero, arm_jit_leave
	lhu	$t0, 4($ra)
	lw	$t1, CPU_CPSR($s4)
	addiu	$t0, $t0, -1
	beq	$t0, $zero, 1f
	andi	$t1, $t1, 0x20
	bne	$t1, $zero, arm_jit_step_t
	sh	$t0, 4($ra)
	b	arm_jit_step_a
	nop
1:	move	$a0, $ra
	sw	$a2, CPU_INSTRUCT_ADR($s4)
	jal	arm_jit_make_short
	move	$a1, $a2
	jr	$v0
	lw	$a2, CPU_INSTRUCT_ADR($s4)

# Called by a unit before it hands the instruction at $a2 to C++. Leaves it in $a1 too.
	.globl arm_jit_sync_cpu
arm_jit_sync_cpu:
	SYNC
	jr	$ra
	move	$a1, $a2

# ARM9 fetches code from main memory at $a2. Cost in $v0. This is
# CacheController::Cached() for arm9codeCache. Changes only $t0-$t4 and $v0.
	.globl arm_jit_fetch9
arm_jit_fetch9:
	lui	$t4, %hi(MMU_timing_storage)
	addiu	$t4, $t4, %lo(MMU_timing_storage)
	andi	$t0, $a2, 0x7E0
	lw	$t1, 0($t4)
	beq	$t0, $t1, 1f
	li	$v0, 1
	ext	$t1, $a2, 5, 6
	sll	$t2, $t1, 2
	addu	$t1, $t1, $t2
	sll	$t1, $t1, 2
	addu	$t1, $t1, $t4		# m_blocks[i] is at 4($t1)
	sw	$t0, 0($t4)
	move	$t0, $a2
	ins	$t0, $zero, 0, 11
	lw	$t2, 4($t1)
	lw	$t3, 8($t1)
	beq	$t2, $t0, 1f
	lw	$t2, 12($t1)
	beq	$t3, $t0, 1f
	lw	$t3, 16($t1)
	beq	$t2, $t0, 1f
	nop
	beq	$t3, $t0, 1f
	lw	$t2, 20($t1)		# nextWay
	sll	$t3, $t2, 2
	addu	$t3, $t3, $t1
	sw	$t0, 4($t3)
	addiu	$t2, $t2, 1
	andi	$t2, $t2, 3
	sw	$t2, 20($t1)
	li	$v0, 52
1:	jr	$ra
	nop

# A short backward branch at $a1 was taken to $a2. $a0 is its entry in the idle loop
# skipper's table: { u32 pc; u16 wait; }. This is the common way out of idle_skip_enter().
	.globl arm_jit_idle
arm_jit_idle:
	lw	$t0, 0($a0)
	lhu	$t1, 4($a0)
	bne	$t0, $a1, 1f
	nop
	beq	$t1, $zero, 1f
	addiu	$t1, $t1, -1
	jr	$ra
	sh	$t1, 4($a0)
1:	SYNC
	jal	idle_skip_enter_c
	lw	$a0, ENV_PROC($s5)
	b	arm_jit_next
	nop

# Loads and stores of units: the common cases of linked_read<> and linked_write<>
# (blockdecoder.cpp) with the same result and the same timing state. Anything else goes to
# the C++ function in arm_mem_slow[] with the arguments untouched, so before that jump
# only $t0-$t9 and $v0 may change and nothing may be stored.
#   $a0 address, $a1 value, $a2 instruction's address, $a3 clock
# A load returns the value in $v0 and the cost in $v1, a store the cost in $v0.
# Offsets into MMU_storage and MMU_timing_storage are checked in blockdecoder.cpp.

#define DTCM_REGION  5394716
#define ARM9_DTCM    32768
#define MAIN_MEM     49152
#define ARM7_ERAM    5165148
#define SWIRAM       5361936
#define WRAMCNT      5394934
#define DCACHE       1284
#define DFETCH9      1932
#define DFETCH7      1940
#define JIT_MEM      _ZN10JIT_struct7JIT_MEME

.macro SLOW k
	lui	$t9, %hi(arm_mem_slow+4*\k)
	lw	$t9, %lo(arm_mem_slow+4*\k)($t9)
	jr	$t9
	nop
.endm

# $t0 = address aligned to the access
.macro ALIGNED bits
	move	$t0, $a0
	.if \bits
	ins	$t0, $zero, 0, \bits
	.endif
.endm

.macro LOAD size, offset, base
	.if \size == 4
	lw	$v0, \offset(\base)
	.elseif \size == 2
	lhu	$v0, \offset(\base)
	.else
	lbu	$v0, \offset(\base)
	.endif
.endm

.macro STORE size, offset, base
	.if \size == 4
	sw	$a1, \offset(\base)
	.elseif \size == 2
	sh	$a1, \offset(\base)
	.else
	sb	$a1, \offset(\base)
	.endif
.endm

.macro RETURN_LOAD rot
	.if \rot
	sll	$t5, $a0, 3
	jr	$ra
	rotrv	$v0, $v0, $t5
	.else
	jr	$ra
	nop
	.endif
.endm

# $t3 = $a0 & the main memory mask for this size, plus MAIN_MEM
.macro MAIN_PTR size
	.if \size == 4
	lui	$t3, %hi(_MMU_MAIN_MEM_MASK32)
	lw	$t3, %lo(_MMU_MAIN_MEM_MASK32)($t3)
	.elseif \size == 2
	lui	$t3, %hi(_MMU_MAIN_MEM_MASK16)
	lw	$t3, %lo(_MMU_MAIN_MEM_MASK16)($t3)
	.else
	lui	$t3, %hi(_MMU_MAIN_MEM_MASK)
	lw	$t3, %lo(_MMU_MAIN_MEM_MASK)($t3)
	.endif
	and	$t3, $t3, $a0
	lui	$t4, %hi(MMU_storage+MAIN_MEM)
	addu	$t3, $t3, $t4
.endm

# Looks $a0 up in the ARM9 data cache as CacheController::Cached() does, without changing
# anything. $t2 = index, $t4 = MMU_timing_storage. Goes to 1f on a tag hit, to 2f when the
# index is the last one, and falls through on a miss.
.macro DCACHE_FIND
	lui	$t4, %hi(MMU_timing_storage)
	addiu	$t4, $t4, %lo(MMU_timing_storage)
	andi	$t2, $a0, 0x3E0
	lw	$t3, DCACHE($t4)
	beq	$t2, $t3, 2f
	srl	$t6, $t2, 3
	srl	$t7, $t2, 5
	addu	$t6, $t6, $t7
	sll	$t6, $t6, 2		# index * 20
	addu	$t6, $t6, $t4
	lw	$t3, DCACHE+4($t6)
	move	$t5, $a0
	ins	$t5, $zero, 0, 10	# tag
	lw	$t7, DCACHE+8($t6)
	beq	$t3, $t5, 1f
	lw	$t3, DCACHE+12($t6)
	beq	$t7, $t5, 1f
	lw	$t7, DCACHE+16($t6)
	beq	$t3, $t5, 1f
	nop
	beq	$t7, $t5, 1f
	nop
.endm

.macro READ9 name, size, bits, rot, k
	.globl \name
	.ent \name
\name:
	lui	$t1, %hi(MMU_storage+DTCM_REGION)
	lw	$t1, %lo(MMU_storage+DTCM_REGION)($t1)
	ALIGNED	\bits
	move	$t2, $a0
	ins	$t2, $zero, 0, 14
	bne	$t2, $t1, 3f
	andi	$t3, $a0, 0x4000-\size
	lui	$t4, %hi(MMU_storage+ARM9_DTCM)
	addu	$t3, $t3, $t4
	lui	$t4, %hi(MMU_timing_storage+DFETCH9)
	sw	$t0, %lo(MMU_timing_storage+DFETCH9)($t4)
	LOAD	\size, %lo(MMU_storage+ARM9_DTCM), $t3
	li	$v1, 3
	RETURN_LOAD \rot
3:	ext	$t2, $a0, 24, 4
	li	$t3, 2
	bne	$t2, $t3, 4f
	nop
	DCACHE_FIND
4:	SLOW	\k
1:	sw	$t2, DCACHE($t4)
2:	sw	$t0, DFETCH9($t4)
	MAIN_PTR \size
	LOAD	\size, %lo(MMU_storage+MAIN_MEM), $t3
	li	$v1, 3
	RETURN_LOAD \rot
	.end \name
.endm
	READ9 arm_mem_read9_8, 1, 0, 0, 0
	READ9 arm_mem_read9_16, 2, 1, 0, 1
	READ9 arm_mem_read9_32rot, 4, 2, 1, 2
	READ9 arm_mem_read9_32, 4, 2, 0, 3

# Branches to \slow if a write at $a0 touches compiled code, as link_hits_code().
.macro NO_CODE proc, size, slow
	ext	$t2, $a0, 14, 14
	sll	$t2, $t2, 2
	lui	$t3, %hi(JIT_MEM+\proc*0x10000)
	addu	$t3, $t3, $t2
	lw	$t3, %lo(JIT_MEM+\proc*0x10000)($t3)
	beq	$t3, $zero, 9f
	.if \size == 4
	andi	$t2, $a0, 0x3FFC
	.else
	andi	$t2, $a0, 0x3FFE
	.endif
	sll	$t2, $t2, 1
	addu	$t3, $t3, $t2
	lw	$t2, 0($t3)
	.if \size == 4
	lw	$t5, 4($t3)
	or	$t2, $t2, $t5
	.else
	andi	$t5, $a0, 2
	beq	$t5, $zero, 8f
	nop
	lw	$t5, -4($t3)
	or	$t2, $t2, $t5
8:
	.endif
	bne	$t2, $zero, \slow
	nop
9:
.endm

# A miss does not allocate, and costs more unless the address follows the last one.
.macro WRITE9 name, size, bits, m16, k
	.globl \name
	.ent \name
\name:
	lui	$t1, %hi(MMU_storage+DTCM_REGION)
	lw	$t1, %lo(MMU_storage+DTCM_REGION)($t1)
	ALIGNED	\bits
	move	$t2, $a0
	ins	$t2, $zero, 0, 14
	bne	$t2, $t1, 3f
	andi	$t3, $a0, 0x4000-\size
	lui	$t4, %hi(MMU_storage+ARM9_DTCM)
	addu	$t3, $t3, $t4
	lui	$t4, %hi(MMU_timing_storage+DFETCH9)
	sw	$t0, %lo(MMU_timing_storage+DFETCH9)($t4)
	STORE	\size, %lo(MMU_storage+ARM9_DTCM), $t3
	jr	$ra
	li	$v0, 2
3:	ext	$t2, $a0, 24, 4
	li	$t3, 2
	bne	$t2, $t3, 4f
	nop
	NO_CODE	0, \size, 4f
	DCACHE_FIND
	lw	$t7, DFETCH9($t4)
	li	$v0, 2*\m16
	li	$t8, \m16
	addiu	$t7, $t7, \size
	xor	$t7, $t7, $t0
	b	5f
	movz	$v0, $t8, $t7
4:	SLOW	\k
1:	sw	$t2, DCACHE($t4)
2:	li	$v0, 2
5:	sw	$t0, DFETCH9($t4)
	MAIN_PTR \size
	jr	$ra
	STORE	\size, %lo(MMU_storage+MAIN_MEM), $t3
	.end \name
.endm
	WRITE9 arm_mem_write9_8, 1, 0, 2, 8
	WRITE9 arm_mem_write9_16, 2, 1, 2, 9
	WRITE9 arm_mem_write9_32, 4, 2, 4, 10

# $t6 = 1 unless the address follows the last one, which is then replaced
.macro NONSEQ7 size
	lui	$t4, %hi(MMU_timing_storage+DFETCH7)
	lw	$t6, %lo(MMU_timing_storage+DFETCH7)($t4)
	sw	$t0, %lo(MMU_timing_storage+DFETCH7)($t4)
	addiu	$t6, $t6, \size
	xor	$t6, $t6, $t0
	sltu	$t6, $zero, $t6
.endm

# link_sync<1>()
.macro SYNC7
	lui	$t5, %hi(NDS_ARM7+CPU_INSTRUCT_ADR)
	sw	$a2, %lo(NDS_ARM7+CPU_INSTRUCT_ADR)($t5)
	lui	$t5, %hi(nds_timer)
	sw	$a3, %lo(nds_timer)($t5)
.endm

.macro READ7 name, size, bits, rot, m16, k
	.globl \name
	.ent \name
\name:
	ALIGNED	\bits
	ext	$t2, $a0, 24, 4
	li	$t3, 3
	beq	$t2, $t3, 3f
	li	$t3, 2
	bne	$t2, $t3, 4f
	nop
	NONSEQ7	\size
	MAIN_PTR \size
	LOAD	\size, %lo(MMU_storage+MAIN_MEM), $t3
	addiu	$v1, $t6, 3+\m16
	RETURN_LOAD \rot
4:	SLOW	\k
# Bit 23 set: the ARM7's own work RAM. Clear: whatever WRAMCNT maps there.
3:	ext	$t2, $a0, 23, 1
	bne	$t2, $zero, 5f
	andi	$t3, $a0, 0x10000-\size
	lui	$t2, %hi(MMU_storage+WRAMCNT)
	lbu	$t2, %lo(MMU_storage+WRAMCNT)($t2)
	ext	$t4, $a0, 14, 2
	sll	$t4, $t4, 2
	sll	$t2, $t2, 4
	addu	$t2, $t2, $t4
	lui	$t4, %hi(arm_mem_wram)
	addu	$t4, $t4, $t2
	lw	$t4, %lo(arm_mem_wram)($t4)
	andi	$t3, $a0, 0x4000-\size
	b	6f
	addu	$t3, $t3, $t4
5:	lui	$t4, %hi(MMU_storage+ARM7_ERAM)
	addiu	$t4, $t4, %lo(MMU_storage+ARM7_ERAM)
	addu	$t3, $t3, $t4
6:	SYNC7
	NONSEQ7	\size
	LOAD	\size, 0, $t3
	addiu	$v1, $t6, 4
	RETURN_LOAD \rot
	.end \name
.endm
	READ7 arm_mem_read7_8, 1, 0, 0, 1, 4
	READ7 arm_mem_read7_16, 2, 1, 0, 1, 5
	READ7 arm_mem_read7_32rot, 4, 2, 1, 2, 6
	READ7 arm_mem_read7_32, 4, 2, 0, 2, 7

.macro WRITE7 name, size, bits, m16, k
	.globl \name
	.ent \name
\name:
	ALIGNED	\bits
	ext	$t2, $a0, 24, 4
	li	$t3, 3
	beq	$t2, $t3, 3f
	li	$t3, 2
	bne	$t2, $t3, 4f
	nop
	NO_CODE	1, \size, 4f
	NONSEQ7	\size
	MAIN_PTR \size
	addiu	$v0, $t6, 2+\m16
	jr	$ra
	STORE	\size, %lo(MMU_storage+MAIN_MEM), $t3
4:	SLOW	\k
3:	ext	$t2, $a0, 23, 1
	beq	$t2, $zero, 4b
	nop
	NO_CODE	1, \size, 4b
	SYNC7
	NONSEQ7	\size
	andi	$t3, $a0, 0x10000-\size
	lui	$t4, %hi(MMU_storage+ARM7_ERAM)
	addiu	$t4, $t4, %lo(MMU_storage+ARM7_ERAM)
	addu	$t3, $t3, $t4
	STORE	\size, 0, $t3
	jr	$ra
	addiu	$v0, $t6, 3
	.end \name
.endm
	WRITE7 arm_mem_write7_8, 1, 0, 1, 11
	WRITE7 arm_mem_write7_16, 2, 1, 1, 12
	WRITE7 arm_mem_write7_32, 4, 2, 2, 13

# What WRAMCNT maps at 0x03000000 on the ARM7, in 16 KB blocks. See MMU_LCDmap().
	.data
	.align 2
arm_mem_wram:
	.word MMU_storage+ARM7_ERAM, MMU_storage+ARM7_ERAM+0x4000, MMU_storage+ARM7_ERAM+0x8000, MMU_storage+ARM7_ERAM+0xC000
	.word MMU_storage+SWIRAM, MMU_storage+SWIRAM, MMU_storage+SWIRAM, MMU_storage+SWIRAM
	.word MMU_storage+SWIRAM+0x4000, MMU_storage+SWIRAM+0x4000, MMU_storage+SWIRAM+0x4000, MMU_storage+SWIRAM+0x4000
	.word MMU_storage+SWIRAM, MMU_storage+SWIRAM+0x4000, MMU_storage+SWIRAM, MMU_storage+SWIRAM+0x4000
	.text
