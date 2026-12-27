	.set noreorder
	.set noat

	.globl arm_jit_call_native
	.ent arm_jit_call_native
arm_jit_call_native:
	addiu	$sp, $sp, -48
	sw	$ra, 44($sp)
	sw	$gp, 40($sp)
	sw	$fp, 36($sp)
	sw	$k0, 32($sp)
	sw	$s0, 28($sp)
	sw	$s1, 24($sp)
	sw	$s2, 20($sp)
	sw	$s3, 16($sp)
	sw	$s4, 12($sp)
	li	$27, 1
	jalr	$a0
	nop
	lw	$s4, 12($sp)
	lw	$s3, 16($sp)
	lw	$s2, 20($sp)
	lw	$s1, 24($sp)
	lw	$s0, 28($sp)
	lw	$k0, 32($sp)
	lw	$fp, 36($sp)
	lw	$gp, 40($sp)
	lw	$ra, 44($sp)
	jr	$ra
	addiu	$sp, $sp, 48
	.end arm_jit_call_native

	.globl arm_jit_catchup
	.ent arm_jit_catchup
# s32 arm_jit_catchup(u32 proc, s32 self, s32 other, s32 s32next, const u64 *timer_base)
# PSP GCC passes timer_base in $t0.
# 16 bytes at 0(sp) are the o32 callee argument home area.
arm_jit_catchup:
	addiu	$sp, $sp, -96
	sw	$ra, 92($sp)
	sw	$gp, 88($sp)
	sw	$fp, 84($sp)
	sw	$s0, 80($sp)
	sw	$s1, 76($sp)
	sw	$s2, 72($sp)
	sw	$s3, 68($sp)
	sw	$s4, 64($sp)
	sw	$s5, 60($sp)
	sw	$s6, 56($sp)
	sw	$s7, 52($sp)
	sw	$s8, 48($sp)
	sw	$k0, 44($sp)
	move	$s0, $a0
	move	$s1, $a1
	move	$s2, $a2
	move	$s3, $a3
	move	$s4, $t0

1:
	jal	arm_jit_lookup
	move	$a0, $s0
	bne	$v0, $zero, 5f
	nop
	jal	arm_jit_compile_proc
	move	$a0, $s0
	b	6f
	nop
5:
	move	$s5, $v0
	jal	arm_jit_is_native
	move	$a0, $s5
	beq	$v0, $zero, 7f
	nop
	jal	arm_jit_call_native
	move	$a0, $s5
	b	6f
	nop
7:
	jalr	$s5
	nop
6:
	lw	$gp, 88($sp)
	lw	$fp, 84($sp)
	lw	$k0, 44($sp)
	beq	$s0, $zero, 3f
	nop
	sll	$v0, $v0, 1
3:
	addu	$s1, $s1, $v0

	move	$a0, $s4
	beq	$s0, $zero, 4f
	nop
	move	$a1, $s2
	jal	arm_jit_publish_timer
	move	$a2, $s1
	b	8f
	nop
4:
	move	$a1, $s1
	jal	arm_jit_publish_timer
	move	$a2, $s2
8:
	lw	$gp, 88($sp)
	move	$a0, $s0
	move	$a1, $s1
	move	$a2, $s2
	jal	arm_jit_catchup_cont
	move	$a3, $s3
	bne	$v0, $zero, 1b
	nop

	move	$v0, $s1
	lw	$k0, 44($sp)
	lw	$s8, 48($sp)
	lw	$s7, 52($sp)
	lw	$s6, 56($sp)
	lw	$s5, 60($sp)
	lw	$s4, 64($sp)
	lw	$s3, 68($sp)
	lw	$s2, 72($sp)
	lw	$s1, 76($sp)
	lw	$s0, 80($sp)
	lw	$fp, 84($sp)
	lw	$gp, 88($sp)
	lw	$ra, 92($sp)
	jr	$ra
	addiu	$sp, $sp, 96
	.end arm_jit_catchup
