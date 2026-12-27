#include "blockdecoder.h"
#include "jit_cycles.h"

extern "C" int arm_jit_block_continue(u32 cycles);

#include "mips_code_emiter.h"
#include "psp_emit.h"
#include "armcpu.h"
#include "MMU.h"
#include "NDSSystem.h"
#include "utils/bits.h"

#include "Disassembler.h"

#include <functional>
#include <stdio.h>

bool instr_does_prefetch(u32 opcode);

inline void loadReg(psp_gpr_t psp_reg, s8 nds_reg) { if (nds_reg != -1) emit_lw(psp_reg, RCPU, _reg(nds_reg)); }
inline void storeReg(psp_gpr_t psp_reg, s8 nds_reg) { if (nds_reg != -1) emit_sw(psp_reg, RCPU, _reg(nds_reg)); }

#include "psp_sra.h"

block currentBlock;  
reg_allocation reg_alloc;

const char * compiled_functions_hash = 
    ">:1:05:8FDA19B2:C2AF4F28:998B99C6:F0596DB3:2FD2AA9B" //used by yoshi island ingame
    ">:1:07:88DD1AED:096B3BDA:7857790C:6D443C78:A4ADDB58" //a lot used in pokemon diamond 
    ;

//make an array of pointers to functions of type void 
//and pass the opcode to the function
std::function<void(psp_gpr_t psp_reg, opcode &op)> arm_preop[] = {
    [] (psp_gpr_t psp_reg, opcode& op) -> void {    //PRE_OP_LSL_IMM
        //printf("PRE_OP_LSL_IMM %d \n", op.imm);
        loadReg(psp_reg, op.rs2);
        if(op.imm) emit_sll(psp_reg, psp_reg, op.imm);
    },
    [] (psp_gpr_t psp_reg, opcode& op) -> void {    //PRE_OP_LSL_REG
        //printf("PRE_OP_LSL_IMM %d \n", op.imm);
        loadReg(psp_t0, op.rs2>>8);
        emit_andi(psp_t0, psp_t0, 0xFF);
        emit_sltiu(psp_t1,psp_t0, 32);        
        loadReg(psp_reg, op.rs2&0xff);
        emit_sllv(psp_reg, psp_reg, psp_t0);
        emit_movz(psp_reg, psp_zero, psp_t1);

    },
    [] (psp_gpr_t psp_reg, opcode& op) -> void {   //PRE_OP_LSR_IMM
        //printf("PRE_OP_LSR_IMM %d \n", op.imm);
        if(op.imm) {
            loadReg(psp_reg, op.rs2);
            emit_srl(psp_reg, psp_reg, op.imm);
        }
        else {
            emit_move(psp_reg, psp_zero);
        }
    },
    [] (psp_gpr_t psp_reg, opcode& op) -> void {   //PRE_OP_LSR_REG
        //printf("PRE_OP_LSR_IMM %d \n", op.imm);
        loadReg(psp_t0, op.rs2>>8);
        emit_andi(psp_t0, psp_t0, 0xFF);
        emit_sltiu(psp_t1,psp_t0, 32);        
        loadReg(psp_reg, op.rs2&0xff);
        emit_srlv(psp_reg, psp_reg, psp_t0);
        emit_movz(psp_reg, psp_zero, psp_t1);
    },
    [] (psp_gpr_t psp_reg, opcode& op) -> void {   //PRE_OP_ASR_IMM
        //printf("PRE_OP_LSR_IMM %d \n", op.imm);
        loadReg(psp_reg, op.rs2);
        emit_sra(psp_reg,psp_reg,op.imm ? op.imm : 31); 
    },
    [] (psp_gpr_t psp_reg, opcode& op) -> void {   //PRE_OP_ASR_REG
        //printf("PRE_OP_LSR_IMM %d \n", op.imm);
        //TODO
    },
    [] (psp_gpr_t psp_reg, opcode& op) -> void {   //PRE_OP_ROR_IMM
        //TODO
    },

    [] (psp_gpr_t psp_reg, opcode& op) -> void {   //PRE_OP_NONE
        //TODO
    }
};

void emit_li(u32 reg,u32 data,u32 sz=0)
{
	if (is_u16(data) && sz!=2)
	{
		emit_ori(reg,psp_zero,data&0xFFFF);
	}
	else if (is_s16(data) && sz!=2)
	{
		emit_movi(reg, data&0xFFFF);
	}
	else
	{
		emit_lui(reg,data>>16);
		if ((sz==2) || (data&0xFFFF))
		{
			emit_ori(reg,reg,data&0xFFFF);
		}
	}
}

//load upper address
u32 emit_lua(u32 reg,u32 data)
{
    u32 hi = data>>16;
    u32 lo = data&0xFFFF;

    if (lo&0x8000){
        hi++;
        lo = data - (hi<<16);
    }

    emit_lui(reg,u16(hi));
	return lo;
}

uint32 emit_Halfbranch(int cond)
{
	static const uint8 cond_bit[] = {0x40, 0x40, 0x20, 0x20, 0x80, 0x80, 0x10, 0x10};

	if(cond < 8)
	{
      emit_andi(psp_t0, psp_gp, cond_bit[cond]);

      emit_nop();
      emit_nop();
      return emit_getPointAdr() - 8;
	}

   switch (cond){

      case 8:  
      case 9:
         emit_ext(psp_a1,psp_gp,6,5);
         emit_xori(psp_t0,psp_a1,0b01);

         emit_nop();
         emit_nop();
      break;

      case 10:
      case 11:

         emit_ext(psp_a1,psp_gp,7,7);
         emit_ext(psp_at,psp_gp,4,4);

         emit_xor(psp_t0,psp_a1,psp_at);

         emit_nop();
         emit_nop();

      break;

      case 12:
      case 13:

         emit_ext(psp_a1,psp_gp,7,6);
         emit_ext(psp_at,psp_gp,4,3);

         emit_andi(psp_at,psp_at,0b10);
         emit_xor(psp_t0,psp_a1,psp_at);

         emit_nop();
         emit_nop();
      break;

      default:
        return 0;
        //die("emit_Halfbranch: invalid cond\n"); 
   }

   return emit_getPointAdr() - 8;
}

void CompleteCondition(u32 cond, u32 _addr, u32 label){
    if(cond < 8)
	{
      if (cond&1)
         emit_bnelC(psp_t0,psp_zero,label,_addr);
      else
         emit_beqlC(psp_t0,psp_zero,label,_addr);
      return;
   }

   if (cond&1)
      emit_beqlC(psp_t0,psp_zero,label,_addr);
   else
      emit_bnelC(psp_t0,psp_zero,label,_addr);
}

static int prefetch_skip = 1;

void emit_prefetch(const u8 isize, bool saveR15, bool is_ITP){

   int skip = prefetch_skip;

   if (saveR15 || is_ITP){

    emit_addiu(psp_fp, psp_fp, isize * skip);

    if (is_ITP)
        emit_sw(psp_fp, psp_k0, _next_instr);

    emit_addiu(psp_at, psp_fp, isize);
    emit_sw(psp_at, psp_k0, _R15);

    prefetch_skip = 1;
   }else
        prefetch_skip = skip + 1;
} 


void emit_bic(u32 dst,u32 a0, u32 a1)
{
    emit_not(a1, a1);
	emit_and(dst, a0, a1);
}

void emit_bici(u32 dst,u32 a0, u32 a1)
{
	emit_andi(dst, a0, ~a1);
}



#define gen_nativeOP(opType, n_op, n_op_imm, sign) \
template <bool imm, int rev> void arm_##opType(opcode &op){ \
    loadReg(psp_a0, op.rs1); \
    if (imm){ \
        if (!rev && is_##sign##16(op.imm)) \
            emit_##n_op_imm(psp_v0, psp_a0, op.imm); \
        else{ \
            emit_li(psp_a1, op.imm); \
            if (!rev) \
                emit_##n_op(psp_v0, psp_a0, psp_a1); \
            else \
                emit_##n_op(psp_v0, psp_a1, psp_a0); \
        } \
    }else{ \
        arm_preop[op.preOpType](psp_a1 , op); \
        if (!rev) \
                emit_##n_op(psp_v0, psp_a0, psp_a1); \
        else \
            emit_##n_op(psp_v0, psp_a1, psp_a0); \
    } \
    storeReg(psp_v0, op.rd); \
    if (op.rd == 15) \
        emit_sw(psp_v0, RCPU, _next_instr); \
}

#define genThumb_nativeOP(opType, n_op, n_op_imm, sign) \
template <bool imm, int rev> void thumb_##opType(opcode &op){ \
    loadReg(psp_a0, op.rs1); \
    if (imm){ \
        if (!rev && is_##sign##16(op.imm)) \
            emit_##n_op_imm(psp_v0, psp_a0, op.imm); \
        else{ \
            emit_li(psp_a1, op.imm); \
            if (!rev) \
                emit_##n_op(psp_v0, psp_a0, psp_a1); \
            else \
                emit_##n_op(psp_v0, psp_a1, psp_a0); \
        } \
    }else{ \
        arm_preop[op.preOpType](psp_a1 , op); \
        if (!rev) \
                emit_##n_op(psp_v0, psp_a0, psp_a1); \
        else \
            emit_##n_op(psp_v0, psp_a1, psp_a0); \
    } \
    storeReg(psp_v0, op.rd); \
    if (op.rd == 15) \
        emit_sw(psp_v0, RCPU, _next_instr); \
}

gen_nativeOP(and, and, andi, u);
gen_nativeOP(or, or, ori, u);
gen_nativeOP(xor, xor, xori, u);
gen_nativeOP(add, addu, addiu, s);
gen_nativeOP(sub, subu, subiu, s);
gen_nativeOP(bic, bic, bici, u);

//Do you want speed? call this function if you want to see some black magic :D

void block::optimize_basicblock(){
    opcode *prev_op = 0;


    //opcode &last_op = opcodes.back();

    for(opcode& op : opcodes){

        if (prev_op && prev_op->_op == OP_ITP && op.condition == -1 && op._op == OP_ITP) op.extra_flags |= EXTFL_SKIPSAVEFLAG;
        if (prev_op && prev_op->_op == OP_ITP && prev_op->condition == -1) prev_op->extra_flags |= EXTFL_SKIPLOADFLAG;

        // combine branches (slows down the emulator for some strange reason)
        /*if (prev_op && op.op_pc != last_op.op_pc){
            //skip only the ops that doesn't change the flags
            if (( prev_op->_op <= OP_MVN) && prev_op->condition == op.condition && op.condition != -1){
                if (prev_op->extra_flags & EXTFL_SAVECOND) prev_op->extra_flags ^= EXTFL_SAVECOND;
                if (prev_op->extra_flags & EXTFL_RELOADPC) prev_op->extra_flags ^= EXTFL_RELOADPC;
                op.extra_flags |= EXTFL_MERGECOND;
                op.extra_flags |= EXTFL_RELOADPC;
            }
        }*/

        //check for useless operation
        /*if (op.preOpType == PRE_OP_IMM && (op._op == OP_ORR || op._op == OP_EOR || op._op == OP_SUB) && (op.imm == 0)) {
            //printf("Translated to move - OP: %x\n", op._op);
            op._op = OP_MOV;
            op.preOpType = PRE_OP_NONE;
        }else if (op._op == OP_AND && op.preOpType == PRE_OP_IMM && (op.imm == 0)) {
            //printf("Translated AND to mov0\n");
            op._op = OP_MOV;
            op.imm = 0;
            op.preOpType = PRE_OP_IMM;
        }else if (op._op == OP_RSB && (op.imm == 0)) {
            //printf("Translated RSB to neg\n");
            op._op = OP_NEG; 
        }else if (op.preOpType == PRE_OP_LSR_IMM && (op.imm == 0)) {
            //printf("Translated PRE_OP_LSR_IMM OP to MOV\n");
            op._op = OP_MOV;
            op.preOpType = PRE_OP_NONE;
        }else if (op._op == OP_MOV && op.rs1 == op.rd && op.preOpType == PRE_OP_NONE) {
            op._op = OP_NOP;
            op.rd = 0;
        }*/ 

        prev_op = &op;
    }

}

void block::optimize_basicblockThumb(){
    opcode *prev_op = 0;
    opcode *prev_ITP = 0;

    for(opcode& op : opcodes){

        if (prev_ITP && op._op == OP_ITP) op.extra_flags |= EXTFL_SKIPSAVEFLAG;

        if (op._op == OP_ITP){
            prev_op = 0;
            prev_ITP = &op;
            continue;
        }

        prev_ITP = 0;
        prev_op = &op;
    }
}

extern "C" void set_sub_flags();
extern "C" void set_and_flags();
extern "C" void set_add_flags();
extern "C" void set_op_logic_flags();

template<int PROCNUM>
static u32 FASTCALL thumb_read32_rot(u32 addr)
{
	u32 value = _MMU_read32<PROCNUM>(addr & 0xFFFFFFFC);
	u32 rot = (addr & 3) << 3;
	return rot ? ((value >> rot) | (value << (32 - rot))) : value;
}

// Returns the carry bit after a logic shifter. oldc is preserved when the shift leaves C unchanged.
static u32 FASTCALL arm_logic_carry(u32 rm, u32 amount, u32 packed)
{
	u32 preop = packed & 0xFF;
	u32 oldc = (packed >> 8) & 1;
	switch (preop) {
	case PRE_OP_LSL_IMM:
	case PRE_OP_LSL_REG:
		if (amount == 0) return oldc;
		if (amount < 32) return (rm >> (32 - amount)) & 1;
		if (amount == 32) return rm & 1;
		return 0;
	case PRE_OP_LSR_IMM:
		if (amount == 0) amount = 32;
		// fallthrough
	case PRE_OP_LSR_REG:
		if (amount == 0) return oldc;
		if (amount <= 32) return (rm >> (amount - 1)) & 1;
		return 0;
	case PRE_OP_ASR_IMM:
		if (amount == 0) amount = 32;
		// fallthrough
	case PRE_OP_ASR_REG:
		if (amount == 0) return oldc;
		if (amount >= 32) return rm >> 31;
		return (rm >> (amount - 1)) & 1;
	default:
		return oldc;
	}
}

static void emit_logic_carry(opcode &op, bool inverted_imm)
{
	if (op.preOpType == PRE_OP_IMM) {
		if (op.rs2 == 0 || op.rs2 == (uint32_t)-1)
			return;
		u32 shifter = inverted_imm ? ~op.imm : op.imm;
		emit_li(psp_t0, shifter >> 31);
		emit_ins(psp_gp, psp_t0, 5, 5);
		return;
	}

	if (op.preOpType == PRE_OP_NONE)
		return;

	u32 rm = op.rs2 & 0xFF;
	loadReg(psp_a0, rm);
	if (op.preOpType == PRE_OP_LSL_REG || op.preOpType == PRE_OP_LSR_REG || op.preOpType == PRE_OP_ASR_REG) {
		loadReg(psp_a1, op.rs2 >> 8);
		emit_andi(psp_a1, psp_a1, 0xFF);
	} else {
		emit_li(psp_a1, op.imm);
	}
	emit_srl(psp_a2, psp_gp, 5);
	emit_andi(psp_a2, psp_a2, 1);
	emit_sll(psp_a2, psp_a2, 8);
	emit_ori(psp_a2, psp_a2, op.preOpType);
	emit_jal(arm_logic_carry);
	emit_nop();
	emit_ins(psp_gp, psp_v0, 5, 5);
}

template<int PROCNUM>
static u32 FASTCALL thumb_read32_aligned(u32 addr)
{
	return _MMU_read32<PROCNUM>(addr & 0xFFFFFFFC);
}

template<int PROCNUM>
static void FASTCALL thumb_write32(u32 addr, u32 value)
{
	_MMU_write32<PROCNUM>(addr & 0xFFFFFFFC, value);
}

template<int PROCNUM>
static u32 FASTCALL thumb_read16(u32 addr)
{
	return _MMU_read16<PROCNUM>(addr & 0xFFFFFFFE);
}

template<int PROCNUM>
static void FASTCALL thumb_write16(u32 addr, u32 value)
{
	_MMU_write16<PROCNUM>(addr & 0xFFFFFFFE, (u16)value);
}

template<int PROCNUM>
static u32 FASTCALL thumb_read8(u32 addr)
{
	return _MMU_read08<PROCNUM>(addr);
}

template<int PROCNUM>
static void FASTCALL thumb_write8(u32 addr, u32 value)
{
	_MMU_write08<PROCNUM>(addr, (u8)value);
}

static u32 emit_fwd_bne(psp_gpr_t rs, psp_gpr_t rt)
{
	u32 site = emit_getPointAdr();
	emit_bne(rs, rt, emit_getCurrAdr() + 8);
	emit_nop();
	return site;
}

static u32 emit_fwd_beq(psp_gpr_t rs, psp_gpr_t rt)
{
	u32 site = emit_getPointAdr();
	emit_beq(rs, rt, emit_getCurrAdr() + 8);
	emit_nop();
	return site;
}

static void emit_patch_branch(u32 site, u32 target)
{
	psp_insn_t insn;
	insn.word = *(u32 *)&CodeCache[site];
	insn.itype.imm = (u16)(((target - (((u32)&CodeCache[site]) + 4)) >> 2));
	insert_instruction2(insn, site);
}

static void emit_b_fwd_patch(u32 site)
{
	emit_patch_branch(site, emit_getCurrAdr());
}

// Address is in a0. On a DTCM or main-RAM hit, leave the host pointer in t1.
// Misses branch to the collected slow sites.
template<int PROCNUM>
static void emit_map_data_ptr(u32 mask, u32 *slow, int &nslow, u32 *dtcm, int &ndtcm)
{
	if (PROCNUM == 0) {
		emit_li(psp_t0, (u32)&MMU.DTCMRegion, 2);
		emit_lw(psp_t1, psp_t0, 0);
		emit_li(psp_t0, 0xFFFFC000, 2);
		emit_and(psp_t0, psp_a0, psp_t0);
		dtcm[ndtcm++] = emit_fwd_beq(psp_t0, psp_t1);
	}

	emit_srl(psp_t0, psp_a0, 24);
	emit_andi(psp_t0, psp_t0, 0x0F);
	emit_li(psp_t1, 2);
	slow[nslow++] = emit_fwd_bne(psp_t0, psp_t1);

	emit_li(psp_t0, mask, 2);
	emit_and(psp_t0, psp_a0, psp_t0);
	u32 main_lo = emit_lua(psp_t1, (u32)MMU.MAIN_MEM);
	emit_addu(psp_t1, psp_t1, psp_t0);
	if (main_lo)
		emit_addiu(psp_t1, psp_t1, main_lo);
}

template<int PROCNUM>
static void emit_map_dtcm_ptr(u32 mask)
{
	emit_li(psp_t0, mask);
	emit_and(psp_t0, psp_a0, psp_t0);
	u32 dtcm_lo = emit_lua(psp_t1, (u32)MMU.ARM9_DTCM);
	emit_addu(psp_t1, psp_t1, psp_t0);
	if (dtcm_lo)
		emit_addiu(psp_t1, psp_t1, dtcm_lo);
}

static void emit_invalidate_main(u32 mask, int words)
{
	emit_li(psp_t0, mask, 2);
	emit_and(psp_t0, psp_a0, psp_t0);
	emit_srl(psp_t0, psp_t0, 1);
	emit_sll(psp_t0, psp_t0, 2);
	u32 jit_lo = emit_lua(psp_v0, (u32)JIT.MAIN_MEM);
	emit_addu(psp_v0, psp_v0, psp_t0);
	if (jit_lo)
		emit_addiu(psp_v0, psp_v0, jit_lo);
	emit_lw(psp_t0, psp_v0, 0);
	u32 skip0 = emit_fwd_beq(psp_t0, psp_zero);
	emit_sw(psp_zero, psp_v0, 0);
	emit_b_fwd_patch(skip0);
	if (words > 1) {
		emit_lw(psp_t0, psp_v0, 4);
		u32 skip1 = emit_fwd_beq(psp_t0, psp_zero);
		emit_sw(psp_zero, psp_v0, 4);
		emit_b_fwd_patch(skip1);
	}
}

static void emit_rotate_loaded32()
{
	emit_andi(psp_t0, psp_a0, 3);
	u32 aligned = emit_fwd_beq(psp_t0, psp_zero);
	emit_sll(psp_t0, psp_t0, 3);
	emit_move(psp_t1, psp_v0);
	emit_srlv(psp_v0, psp_v0, psp_t0);
	emit_li(psp_a3, 32);
	emit_subu(psp_a3, psp_a3, psp_t0);
	emit_sllv(psp_t1, psp_t1, psp_a3);
	emit_or(psp_v0, psp_v0, psp_t1);
	emit_b_fwd_patch(aligned);
}

template<int PROCNUM, typename SlowFn>
static void emit_jit_read(int size, bool rotate, SlowFn slow_fn)
{
	u32 slow[6];
	u32 done[4];
	u32 dtcm[2];
	int nslow = 0, ndone = 0, ndtcm = 0;
	u32 mask = size == 4 ? 0x3FFC : size == 2 ? 0x3FFE : 0x3FFF;
	u32 main_mask = size == 4 ? _MMU_MAIN_MEM_MASK32 : size == 2 ? _MMU_MAIN_MEM_MASK16 : _MMU_MAIN_MEM_MASK;

	emit_map_data_ptr<PROCNUM>(main_mask, slow, nslow, dtcm, ndtcm);
	if (size == 4)
		emit_lw(psp_v0, psp_t1, 0);
	else if (size == 2)
		emit_lhu(psp_v0, psp_t1, 0);
	else
		emit_lbu(psp_v0, psp_t1, 0);
	if (rotate)
		emit_rotate_loaded32();
	done[ndone++] = emit_fwd_beq(psp_zero, psp_zero);

	if (PROCNUM == 0) {
		for (int i = 0; i < ndtcm; i++)
			emit_b_fwd_patch(dtcm[i]);
		emit_map_dtcm_ptr<PROCNUM>(mask);
		if (size == 4)
			emit_lw(psp_v0, psp_t1, 0);
		else if (size == 2)
			emit_lhu(psp_v0, psp_t1, 0);
		else
			emit_lbu(psp_v0, psp_t1, 0);
		if (rotate)
			emit_rotate_loaded32();
		done[ndone++] = emit_fwd_beq(psp_zero, psp_zero);
	}

	for (int i = 0; i < nslow; i++)
		emit_b_fwd_patch(slow[i]);
	emit_jal(slow_fn);
	emit_nop();
	emit_li(psp_k0, (u32)&ARMPROC, 2);

	for (int i = 0; i < ndone; i++)
		emit_b_fwd_patch(done[i]);
}

template<int PROCNUM, typename SlowFn>
static void emit_jit_write(int size, SlowFn slow_fn)
{
	u32 slow[6];
	u32 done[4];
	u32 dtcm[2];
	int nslow = 0, ndone = 0, ndtcm = 0;
	u32 mask = size == 4 ? 0x3FFC : size == 2 ? 0x3FFE : 0x3FFF;
	u32 main_mask = size == 4 ? _MMU_MAIN_MEM_MASK32 : size == 2 ? _MMU_MAIN_MEM_MASK16 : _MMU_MAIN_MEM_MASK;

	emit_map_data_ptr<PROCNUM>(main_mask, slow, nslow, dtcm, ndtcm);
	if (size == 4)
		emit_sw(psp_a1, psp_t1, 0);
	else if (size == 2)
		emit_sh(psp_a1, psp_t1, 0);
	else
		emit_sb(psp_a1, psp_t1, 0);
	emit_invalidate_main(main_mask, size == 4 ? 2 : 1);
	done[ndone++] = emit_fwd_beq(psp_zero, psp_zero);

	if (PROCNUM == 0) {
		for (int i = 0; i < ndtcm; i++)
			emit_b_fwd_patch(dtcm[i]);
		emit_map_dtcm_ptr<PROCNUM>(mask);
		if (size == 4)
			emit_sw(psp_a1, psp_t1, 0);
		else if (size == 2)
			emit_sh(psp_a1, psp_t1, 0);
		else
			emit_sb(psp_a1, psp_t1, 0);
		done[ndone++] = emit_fwd_beq(psp_zero, psp_zero);
	}

	for (int i = 0; i < nslow; i++)
		emit_b_fwd_patch(slow[i]);
	if (size == 4) {
		emit_li(psp_t0, 0xFFFFFFFC, 2);
		emit_and(psp_a0, psp_a0, psp_t0);
	} else if (size == 2) {
		emit_li(psp_t0, 0xFFFFFFFE, 2);
		emit_and(psp_a0, psp_a0, psp_t0);
	}
	emit_jal(slow_fn);
	emit_nop();
	emit_li(psp_k0, (u32)&ARMPROC, 2);

	for (int i = 0; i < ndone; i++)
		emit_b_fwd_patch(done[i]);
}

template<int PROCNUM>
static void FASTCALL thumb_push(u32 opcode, u32 withLR)
{
	armcpu_t *cpu = PROCNUM ? &NDS_ARM7 : &NDS_ARM9;
	u32 adr = cpu->R[13] - 4;
	if (withLR) {
		_MMU_write32<PROCNUM>(adr & 0xFFFFFFFC, cpu->R[14]);
		adr -= 4;
	}
	for (int j = 0; j < 8; j++) {
		if ((opcode >> (7 - j)) & 1) {
			_MMU_write32<PROCNUM>(adr & 0xFFFFFFFC, cpu->R[7 - j]);
			adr -= 4;
		}
	}
	cpu->R[13] = adr + 4;
}

template<int PROCNUM>
static void FASTCALL thumb_pop(u32 opcode, u32 popPC)
{
	armcpu_t *cpu = PROCNUM ? &NDS_ARM7 : &NDS_ARM9;
	u32 adr = cpu->R[13];
	for (int j = 0; j < 8; j++) {
		if ((opcode >> j) & 1) {
			cpu->R[j] = _MMU_read32<PROCNUM>(adr & 0xFFFFFFFC);
			adr += 4;
		}
	}
	if (popPC) {
		u32 value = _MMU_read32<PROCNUM>(adr & 0xFFFFFFFC);
		if (PROCNUM == 0)
			cpu->CPSR.bits.T = value & 1;
		cpu->R[15] = value & 0xFFFFFFFE;
		cpu->next_instruction = cpu->R[15];
		adr += 4;
	}
	cpu->R[13] = adr;
}

template<int PROCNUM>
static void FASTCALL thumb_stmia(u32 opcode)
{
	armcpu_t *cpu = PROCNUM ? &NDS_ARM7 : &NDS_ARM9;
	u32 base = (opcode >> 8) & 7;
	u32 adr = cpu->R[base];
	for (int j = 0; j < 8; j++) {
		if ((opcode >> j) & 1) {
			_MMU_write32<PROCNUM>(adr & 0xFFFFFFFC, cpu->R[j]);
			adr += 4;
		}
	}
	cpu->R[base] = adr;
}

template<int PROCNUM>
static void FASTCALL thumb_ldmia(u32 opcode)
{
	armcpu_t *cpu = PROCNUM ? &NDS_ARM7 : &NDS_ARM9;
	u32 base = (opcode >> 8) & 7;
	u32 adr = cpu->R[base];
	for (int j = 0; j < 8; j++) {
		if ((opcode >> j) & 1) {
			cpu->R[j] = _MMU_read32<PROCNUM>(adr & 0xFFFFFFFC);
			adr += 4;
		}
	}
	if (((opcode >> base) & 1) == 0)
		cpu->R[base] = adr;
}

template<int PROCNUM>
static void FASTCALL thumb_branch(u32 opcode, u32 pc)
{
	armcpu_t *cpu = PROCNUM ? &NDS_ARM7 : &NDS_ARM9;
	if ((opcode & 0xF000) == 0xD000) {
		if (!TEST_COND((opcode >> 8) & 0xF, 0, cpu->CPSR))
			return;
		cpu->R[15] = pc + 4 + (((s32)(s8)(opcode & 0xFF)) << 1);
	} else {
		s32 imm = (opcode & 0x7FF) | ((opcode & 0x400) ? 0xFFFFF800 : 0);
		cpu->R[15] = pc + 4 + (imm << 1);
	}
	cpu->next_instruction = cpu->R[15];
}

#define cpu (&ARMPROC)

template<int PROCNUM>
static u16 FASTCALL _LDRH(u32 adr)
{
	return READ16(cpu->mem_if->data, adr);
} 

template<int PROCNUM>
static void FASTCALL _STRH(u32 regs, u32 imm)
{
    u32 adr = (u32)cpu->R[regs>>8] + imm;
    u32 data = (u32)cpu->R[regs&0xFF];
	WRITE16(cpu->mem_if->data, adr, data);
}

int intr_instr = 0;

bool flag_loaded = false;
bool use_flags = false;
bool islast_op = false;

void load_flags(){
    if (use_flags && !flag_loaded){
        emit_lbu(psp_gp, RCPU, _flags+3);
        flag_loaded = true;
    }
}

void store_flags(){
    if (use_flags && flag_loaded){
        emit_sb(psp_gp, RCPU, _flags+3);
        flag_loaded = false;
    }
}

template<int PROCNUM>
void emitARMOP(opcode& op){
    switch(op._op){
        case OP_ITP:
        {
            if (!(op.extra_flags & EXTFL_SKIPSAVEFLAG)) 
                store_flags();

            emit_li(psp_a0, op.rs1); 

            uint32_t optmizeDelaySlot = emit_SlideDelay();

            emit_jal(arm_instructions_set[PROCNUM][INSTRUCTION_INDEX(op.rs1)]);
            emit_Write32(optmizeDelaySlot);

            if (!(op.extra_flags & EXTFL_SKIPLOADFLAG) && !islast_op)
                load_flags();

            intr_instr++;
        }
        break;
        case OP_AND:
            if (op.preOpType == PRE_OP_IMM)
                arm_and<true, false>(op);
            else 
                arm_and<false, false>(op);
        break;

        case OP_BIC:
            if (op.preOpType == PRE_OP_IMM)
                arm_bic<true, false>(op);
            else 
                arm_bic<false, false>(op);
        break;

        case OP_ORR_S:
        case OP_ORR:
            if (op.preOpType == PRE_OP_IMM)
                arm_or<true, false>(op);
            else 
                arm_or<false, false>(op);

            if (op._op == OP_ORR_S){
                uint32_t optmizeDelaySlot = emit_SlideDelay();
                emit_jal(set_op_logic_flags);
                emit_Write32(optmizeDelaySlot);
                emit_logic_carry(op, false);
            }
        break;
        case OP_EOR_S:
        case OP_EOR:
            if (op.preOpType == PRE_OP_IMM)
                arm_xor<true, false>(op);
            else 
                arm_xor<false, false>(op);

            if (op._op == OP_EOR_S){
                uint32_t optmizeDelaySlot = emit_SlideDelay();
                emit_jal(set_op_logic_flags);
                emit_Write32(optmizeDelaySlot);
                emit_logic_carry(op, false);
            }
        break;

        case OP_ADD_S:
        case OP_ADD:
            if (op.preOpType == PRE_OP_IMM)
                arm_add<true, false>(op);
            else 
                arm_add<false, false>(op);
            
            if (op._op == OP_ADD_S){
                if (op.preOpType == PRE_OP_IMM)
                    emit_li(psp_a1, op.imm);
                uint32_t optmizeDelaySlot = emit_SlideDelay();
                emit_jal(set_add_flags);
                emit_Write32(optmizeDelaySlot);
            }
        break;
        case OP_SUB:
            if (op.preOpType == PRE_OP_IMM)
                arm_sub<true, false>(op);
            else 
                arm_sub<false, false>(op);
        break;

        case OP_STMIA:
        {
            printf("ADDR: 0x%x\n", emit_getCurrAdr());
                    
            u32 off = emit_lua(psp_t1, (u32)MMU.MAIN_MEM);

            loadReg(psp_a0, op.rs2);                    // load dst stack addr
            emit_ext(psp_a0, psp_a0, 21, 2);
            emit_sll(psp_a0, psp_a0, 1);

            emit_addu(psp_a0, psp_t1, psp_a0);          // k0 = mem ptr + dst stack addr

            for(int j = 0; j<16; j++)
                if(BIT_N(op.rs1, j))
                {
                    loadReg(psp_a1, j);                 // load reg val
                    emit_sw(psp_a1, psp_a0, off);       // store a1 to 0(t0)
                    emit_addiu(psp_a0,psp_a0,4);        // add 4 to mem addr
                }
        }
        break;

        case OP_RSB:
            if (op.preOpType == PRE_OP_IMM)
                arm_sub<true, true>(op);
            else 
                arm_sub<false, true>(op);
        break;
        case OP_MUL:
            loadReg(psp_a0, op.rs1);
            
            if (op.rs2 != -1)
                loadReg(psp_a1, op.rs2);
            else
            {
                emit_li(psp_a1, op.imm);
            }

            emit_mult(psp_a0, psp_a1);
            emit_mflo(psp_v0);
            storeReg(psp_v0, op.rd);
        break; 

        case OP_CLZ:
            loadReg(psp_a0, op.rs1);
            emit_clz(psp_v0, psp_a0);
            storeReg(psp_v0, op.rd);
        break;

        case OP_NEG:
            loadReg(psp_a0, op.rs1);
            emit_negu(psp_v0, psp_a0);
            storeReg(psp_v0, op.rd);
        break;

        case OP_STRH:
        case OP_STRB:
        case OP_STR:
        {
           currentBlock.noReadWriteOP = false;
           
           if (op.rd == 15 && op.preOpType == PRE_OP_IMM)
               emit_li(psp_a0, op.op_pc + 8 + op.imm);
           else
               loadReg(psp_a0, op.rd);
           loadReg(psp_a1, op.rs1);

           if (op.rd != 15 && (op.imm != 0 || op.preOpType == PRE_OP_REG_OFF || op.preOpType == PRE_OP_REG_OFF_M
                || op.preOpType == PRE_OP_PRE_P || op.preOpType == PRE_OP_PRE_M
                || op.preOpType == PRE_OP_POST_P || op.preOpType == PRE_OP_POST_M)){

                if (op.preOpType == PRE_OP_IMM)   emit_addiu(psp_a0, psp_a0, op.imm);
                else {
                    if (op.preOpType == PRE_OP_REG_OFF){
                        loadReg(psp_a3, op.rs2);
                        if (op.imm)
                            emit_sll(psp_a3, psp_a3, op.imm);
                        emit_addu(psp_a0, psp_a0, psp_a3);
                    }else if (op.preOpType == PRE_OP_REG_OFF_M){
                        loadReg(psp_a3, op.rs2);
                        if (op.imm)
                            emit_sll(psp_a3, psp_a3, op.imm);
                        emit_subu(psp_a0, psp_a0, psp_a3);
                    }else if (op.preOpType == PRE_OP_PRE_P)   {
                        emit_addiu(psp_a0, psp_a0, op.imm);
                        storeReg(psp_a0, op.rd);
                    }
                    else if (op.preOpType == PRE_OP_PRE_M) {
                        emit_addiu(psp_a0, psp_a0, -op.imm);
                        storeReg(psp_a0, op.rd);
                    }

                    // what if we do it here ?
                    else if (op.preOpType == PRE_OP_POST_P)   {
                        emit_addiu(psp_t0, psp_a0, op.imm);
                        storeReg(psp_t0, op.rd);
                    }
                    else if (op.preOpType == PRE_OP_POST_M) {
                        emit_addiu(psp_t0, psp_a0, -op.imm);
                        storeReg(psp_t0, op.rd);
                    }
                }
           }

            if (op._op == OP_STR) {
                emit_jit_write<PROCNUM>(4, _MMU_write32<PROCNUM>);
            }else if (op._op == OP_STRH) {
                emit_jit_write<PROCNUM>(2, _MMU_write16<PROCNUM>);
            }else{
                emit_jit_write<PROCNUM>(1, thumb_write8<PROCNUM>);
            }

           break;
        }

        case OP_LDRH:
        case OP_LDRB:
        case OP_LDR:
        {
           if (op.rs1 == 15)
               emit_li(psp_a0, op.op_pc + 8);
           else
               loadReg(psp_a0, op.rs1);

            if (op.imm != 0 || op.preOpType == PRE_OP_REG_OFF || op.preOpType == PRE_OP_REG_OFF_M
                || op.preOpType == PRE_OP_PRE_P || op.preOpType == PRE_OP_PRE_M
                || op.preOpType == PRE_OP_POST_P || op.preOpType == PRE_OP_POST_M){

                if (op.preOpType == PRE_OP_IMM)   emit_addiu(psp_a0, psp_a0, op.imm);
                else {
                    if (op.preOpType == PRE_OP_REG_OFF){
                        loadReg(psp_a3, op.rs2);
                        if (op.imm)
                            emit_sll(psp_a3, psp_a3, op.imm);
                        emit_addu(psp_a0, psp_a0, psp_a3);
                    }else if (op.preOpType == PRE_OP_REG_OFF_M){
                        loadReg(psp_a3, op.rs2);
                        if (op.imm)
                            emit_sll(psp_a3, psp_a3, op.imm);
                        emit_subu(psp_a0, psp_a0, psp_a3);
                    }else if (op.preOpType == PRE_OP_PRE_P)   {
                        emit_addiu(psp_a0, psp_a0, op.imm);
                        storeReg(psp_a0, op.rs1);
                    }
                    else if (op.preOpType == PRE_OP_PRE_M) {
                        emit_addiu(psp_a0, psp_a0, -op.imm);
                        storeReg(psp_a0, op.rs1);
                    }

                    // what if we do it here ?
                    else if (op.preOpType == PRE_OP_POST_P)   {
                        emit_addiu(psp_t0, psp_a0, op.imm);
                        storeReg(psp_t0, op.rs1);  
                    }
                    else if (op.preOpType == PRE_OP_POST_M) {
                        emit_addiu(psp_t0, psp_a0, -op.imm);
                        storeReg(psp_t0, op.rs1);
                    }
                }
           }

            if (op._op == OP_LDR) {
                emit_jit_read<PROCNUM>(4, true, thumb_read32_rot<PROCNUM>);
            }else if (op._op == OP_LDRH) {
                emit_jit_read<PROCNUM>(2, false, thumb_read16<PROCNUM>);
            }else{
                emit_jit_read<PROCNUM>(1, false, thumb_read8<PROCNUM>);
            }

            storeReg(psp_v0, op.rd);
           break;
        }

        case OP_SUB_S:
        case OP_CMP:
        {
            if (op._op == OP_CMP) {
                loadReg(psp_a0, op.rs1);
                if (op.preOpType == PRE_OP_IMM)
                    emit_li(psp_a1, op.imm);
                else
                    arm_preop[op.preOpType](psp_a1, op);
                emit_subu(psp_v0, psp_a0, psp_a1);
            } else if (op.preOpType == PRE_OP_IMM){
                arm_sub<true, false>(op);
                emit_li(psp_a1, op.imm);
            }else
                arm_sub<false, false>(op);

            uint32_t optmizeDelaySlot = emit_SlideDelay();
            emit_jal(set_sub_flags);
            emit_Write32(optmizeDelaySlot); 
            
            break;
        }

        case OP_AND_S:
        case OP_TST:
        {
            if (op.preOpType == PRE_OP_IMM){
                arm_and<true, false>(op);
                emit_li(psp_a1, op.imm);
             }else 
                arm_and<false, false>(op);
            
            uint32_t optmizeDelaySlot = emit_SlideDelay();
            emit_jal(set_and_flags);
            emit_Write32(optmizeDelaySlot);
            emit_logic_carry(op, false);

            break;
        }

        case OP_SWI:
        {
           emit_jal(cpu->swi_tab[op.rs1]); 
           emit_nop();
        }
        break;

        case OP_MOV:
        case OP_MVN:
        case OP_MVN_S:
        case OP_MOV_S:


            if (op.imm == 0 && op.preOpType == PRE_OP_IMM){
                storeReg(psp_zero, op.rd);
                
            //is that valid also for mvn_s? not sure
                if (op._op == OP_MOV_S || op._op == OP_MVN_S) {
                    emit_andi(psp_gp, psp_gp, 0x7F);
                    emit_ori(psp_gp, psp_gp, 0x40);
                    emit_logic_carry(op, op._op == OP_MVN_S);
                }
                
                break;
            }

            if (op.preOpType == PRE_OP_IMM){
                emit_li(psp_a1, op.imm);
            }else{
                if (op.preOpType == PRE_OP_NONE){
                    loadReg(psp_a1, op.rs1);
                }else
                    arm_preop[op.preOpType](psp_a1, op);

                if (op._op == OP_MVN_S || op._op == OP_MVN)
                    emit_not(psp_a1, psp_a1);
            }

            storeReg(psp_a1, op.rd);

            if (op.rd == 15)
                emit_sw(psp_a1, RCPU, _next_instr);
            
            if (op._op == OP_MOV_S || op._op == OP_MVN_S){
                emit_jal(set_op_logic_flags);
                emit_move(psp_v0, psp_a1);
                emit_logic_carry(op, op._op == OP_MVN_S);
            }
        break;
    }
}

template<int PROCNUM> 
void emitThumbOP(opcode& op){
    switch(op._op) {
        case OP_ITP:
        {
            if (!(op.extra_flags & EXTFL_SKIPSAVEFLAG)) 
                store_flags();


            reg_alloc.dealloc_all();  

            emit_jal(thumb_instructions_set[PROCNUM][op.rs1 >> 6]);

            emit_movi(psp_a0,op.rs1&0xFFFF); 

            intr_instr++;
        }
        break;

        case OP_LSR_0:
        {
            //printf("0x%x\n", emit_getCurrAdr());
            psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);

            if (dst == psp_v0) storeReg(psp_zero, op.rd); else emit_move(dst, psp_zero);

            emit_sra(psp_v0, rs1, 31);
            emit_sll(psp_v0, psp_v0, 2);
            emit_ori(psp_gp, psp_gp, 2);
            emit_ins(psp_gp, psp_v0, _flag_C8, 3);
        }
        break;

        case OP_LSL:
        case OP_LSR:
        case OP_ASR:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            if (rs1 != psp_a0)
                emit_move(psp_a0, rs1);
            if (op._op == OP_LSL) {
                emit_srl(psp_t0, psp_a0, 32 - op.imm);
                emit_sll(psp_v0, psp_a0, op.imm);
            } else if (op._op == OP_LSR) {
                emit_srl(psp_t0, psp_a0, op.imm - 1);
                emit_srl(psp_v0, psp_a0, op.imm);
            } else if (op.imm >= 32) {
                emit_srl(psp_t0, psp_a0, 31);
                emit_sra(psp_v0, psp_a0, 31);
            } else {
                emit_srl(psp_t0, psp_a0, op.imm - 1);
                emit_sra(psp_v0, psp_a0, op.imm);
            }
            emit_andi(psp_t0, psp_t0, 1);
            emit_ins(psp_gp, psp_t0, _flag_C8, 1);
            storeReg(psp_v0, op.rd);
            emit_jal(set_op_logic_flags);
            emit_nop();
        }
        break;

        //TODO ADD reg_alloc.end at the end of the opcde to store the temp reg (in case the static one are full)
        case OP_AND:
        {
            psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);

            emit_and(dst, rs1, rs2);
            emit_jal(set_op_logic_flags);
            if (dst == psp_v0)  storeReg(psp_v0, op.rd); else emit_move(psp_v0, dst);                    
        }
        break;

        case OP_BIC:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);
            emit_not(psp_a1, rs2);
            emit_and(psp_v0, rs1, psp_a1);
            storeReg(psp_v0, op.rd);
            emit_jal(set_op_logic_flags);
            emit_nop();
        }
        break;

        //TODO! check flag for sub/cmp - not all cases are correct!!!! for now seems to work but this must be 
        //                           one of the first thing to be analyzed if some games behaves wrongly!!
        case OP_SUB:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            if (rs1 != psp_a0)
                emit_move(psp_a0, rs1);
            if (op.preOpType == PRE_OP_IMM)
                emit_li(psp_a1, op.imm);
            else {
                psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);
                if (rs2 != psp_a1)
                    emit_move(psp_a1, rs2);
            }
            emit_subu(psp_v0, psp_a0, psp_a1);
            {
                psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);
                if (dst != psp_v0)
                    emit_move(dst, psp_v0);
                storeReg(psp_v0, op.rd);
            }
            emit_jal(set_sub_flags);
            emit_nop();
        }
        break;

        case OP_ADD:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            if (rs1 != psp_a0)
                emit_move(psp_a0, rs1);
            if (op.preOpType == PRE_OP_IMM)
                emit_li(psp_a1, op.imm);
            else {
                psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);
                if (rs2 != psp_a1)
                    emit_move(psp_a1, rs2);
            }
            emit_addu(psp_v0, psp_a0, psp_a1);
            {
                psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);
                if (dst != psp_v0)
                    emit_move(dst, psp_v0);
                storeReg(psp_v0, op.rd);
            }
            if (!(op.extra_flags & EXTFL_NOFLAGS)) {
                emit_jal(set_add_flags);
                emit_nop();
            }
        }
        break;

        case OP_NEG:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a1);
            emit_move(psp_a0, psp_zero);
            if (rs1 != psp_a1)
                emit_move(psp_a1, rs1);
            emit_subu(psp_v0, psp_a0, psp_a1);
            {
                psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);
                if (dst != psp_v0)
                    emit_move(dst, psp_v0);
                storeReg(psp_v0, op.rd);
            }
            emit_jal(set_sub_flags);
            emit_nop();
        }
        break;

        case OP_EOR:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            psp_gpr_t dst = (op.rs1 == op.rd) ? rs1 : reg_alloc.getReg(op.rd, psp_v0, false); 
            psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);

            emit_xor(dst, rs1, rs2);
            
            emit_jal(set_op_logic_flags);
            if (dst == psp_v0)  storeReg(psp_v0, op.rd); else emit_move(psp_v0, dst);            
        }
        break;

        case OP_ORR:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            psp_gpr_t dst = (op.rs1 == op.rd) ? rs1 : reg_alloc.getReg(op.rd, psp_v0, false); 
            psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);

            emit_or(dst, rs1, rs2);
            
            emit_jal(set_op_logic_flags);
            if (dst == psp_v0)  storeReg(psp_v0, op.rd); else emit_move(psp_v0, dst);          
        }
        break;

        case OP_TST:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);

            emit_jal(set_op_logic_flags);
            emit_and(psp_v0, rs1, rs2);          
        }
        break;

        case OP_SWI:
        {
            //uint32_t optmizeDelaySlot = emit_SlideDelay();

            //reg_alloc.dealloc_all();
            reg_alloc.dealloc(0);
            reg_alloc.dealloc(1);
            reg_alloc.dealloc(2);
            reg_alloc.dealloc(3);
            reg_alloc.dealloc(15);

            emit_jal(cpu->swi_tab[op.rs1]);
            emit_nop();
            //emit_Write32(optmizeDelaySlot);
        }
        break;

        case OP_CMP:
        {
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            if (rs1 != psp_a0)
                emit_move(psp_a0, rs1);
            if (op.preOpType == PRE_OP_IMM)
                emit_li(psp_a1, op.imm);
            else {
                psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);
                if (rs2 != psp_a1)
                    emit_move(psp_a1, rs2);
            }
            emit_subu(psp_v0, psp_a0, psp_a1);
            emit_jal(set_sub_flags);
            emit_nop();
        }
        break;
 
        case OP_MUL:
        {
            psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);
            psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);

            emit_mult(rs1, rs2);
            emit_mflo(dst);
            
            emit_jal(set_op_logic_flags);
            if (dst == psp_v0)  storeReg(psp_v0, op.rd); else emit_move(psp_v0, dst);            
        }
        break;

        case OP_MOV:
        {
            psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);

            if (op.preOpType == PRE_OP_IMM){

                if (op.imm == 0){
                    if (dst == psp_v0)  storeReg(psp_zero, op.rd); else emit_move(dst, psp_zero); 
                    emit_andi(psp_gp, psp_gp, 0x7F);
                    emit_ori(psp_gp, psp_gp, 0x40); 
                    break;
                }
                
                emit_li(dst, op.imm);
                if (!(op.extra_flags & EXTFL_NOFLAGS))
                    emit_jal(set_op_logic_flags);
                if (dst == psp_v0)  storeReg(psp_v0, op.rd); else emit_move(psp_v0, dst);
            }else{
                psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_v0);

                if (dst != psp_v0) emit_move(dst, rs1);

                if (op.rd == 15) {
                    emit_sw(rs1, psp_k0, _reg(15));
                    emit_sw(rs1, psp_k0, _next_instr);
                }

                if (!(op.extra_flags & EXTFL_NOFLAGS))
                    emit_jal(set_op_logic_flags);
                if (dst == psp_v0)  storeReg(rs1, op.rd); else emit_move(psp_v0, dst); 
            }
        }
        break;

        case OP_LDR:
        case OP_LDRH:
        case OP_LDRB:
        {
           psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);
           psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);

            if (op.preOpType == PRE_OP_REG_OFF) {
                psp_gpr_t rs2 = reg_alloc.getReg(op.rs2, psp_a1);
                emit_addu(psp_a0, rs1, rs2);
            }
            else if (rs1 != psp_a0 || op.imm != 0)
                emit_addiu(psp_a0, rs1, op.imm);
            else if (rs1 != psp_a0)
                emit_move(psp_a0, rs1);

            if (op._op == OP_LDR) {
                if (op.extra_flags & 128)
                    emit_jit_read<PROCNUM>(4, false, thumb_read32_aligned<PROCNUM>);
                else
                    emit_jit_read<PROCNUM>(4, true, thumb_read32_rot<PROCNUM>);
            } else if (op._op == OP_LDRH) {
                emit_jit_read<PROCNUM>(2, false, thumb_read16<PROCNUM>);
            } else {
                emit_jit_read<PROCNUM>(1, false, thumb_read8<PROCNUM>);
            }

            if (dst == psp_v0)  storeReg(psp_v0, op.rd); else emit_move(dst, psp_v0);
           break;
        }

        case OP_STR:
        case OP_STRH:
        case OP_STRB:
        {
           currentBlock.noReadWriteOP = false;

           psp_gpr_t addrReg = reg_alloc.getReg(op.rd, psp_a0);
           psp_gpr_t valReg = reg_alloc.getReg(op.rs1, psp_a1);

           if (op.preOpType == PRE_OP_REG_OFF) {
                psp_gpr_t offReg = reg_alloc.getReg(op.rs2, psp_a2);
                emit_addu(psp_a0, addrReg, offReg);
            }
            else if (addrReg != psp_a0 || op.imm != 0)
                emit_addiu(psp_a0, addrReg, op.imm);
            else if (addrReg != psp_a0)
                emit_move(psp_a0, addrReg);

            if (valReg != psp_a1)
                emit_move(psp_a1, valReg);

            if (op._op == OP_STR) {
                emit_jit_write<PROCNUM>(4, thumb_write32<PROCNUM>);
            } else if (op._op == OP_STRH) {
                emit_jit_write<PROCNUM>(2, thumb_write16<PROCNUM>);
            } else {
                emit_jit_write<PROCNUM>(1, thumb_write8<PROCNUM>);
            }

           break;
        }

        case OP_PUSH:
        case OP_POP:
        case OP_STMIA:
        case OP_LDMIA:
        case OP_BRANCH:
        {
            if (!(op.extra_flags & EXTFL_SKIPSAVEFLAG))
                store_flags();
            reg_alloc.dealloc_all();
            emit_li(psp_a0, op.rs1 & 0xFFFF);
            if (op._op == OP_PUSH) {
                emit_jal(thumb_push<PROCNUM>);
                emit_li(psp_a1, op.imm);
            } else if (op._op == OP_POP) {
                emit_jal(thumb_pop<PROCNUM>);
                emit_li(psp_a1, op.imm);
            } else if (op._op == OP_STMIA) {
                emit_jal(thumb_stmia<PROCNUM>);
                emit_nop();
            } else if (op._op == OP_LDMIA) {
                emit_jal(thumb_ldmia<PROCNUM>);
                emit_nop();
            } else {
                emit_jal(thumb_branch<PROCNUM>);
                emit_li(psp_a1, op.op_pc);
            }
        }
        break;

        case OP_MVN:
        {
            psp_gpr_t dst = reg_alloc.getReg(op.rd, psp_v0, false);
            psp_gpr_t rs1 = reg_alloc.getReg(op.rs1, psp_a0);

            emit_not(dst, rs1);
            
            emit_jal(set_op_logic_flags);
            if (dst == psp_v0)  storeReg(psp_v0, op.rd); else emit_move(psp_v0, dst);       
        }
        break;


        default:
            printf("Unknown Thumb OP: %d\n", op._op);
            exit(1);
    }
}

void print_current_block(uint32_t pc){
    printf("Curr BLOCK: 0x%X\n", pc);
}

//Already compiled and optimized block
std::function<bool(bool)> arm_compiledOP[] = {
    [] (bool PROCNUM) -> bool { 
        emit_lw(psp_a0, psp_k0, 0x18);
        emit_andi(psp_a0, psp_a0, 0x3c);
        emit_lui(psp_a1, 0x620);
        emit_sll(psp_a0, psp_a0, 0xc);
        emit_addu(psp_a0, psp_a0, psp_a1);
        emit_sw(psp_a0, psp_k0, 0x10);

        if (PROCNUM)
            currentBlock.emitArmBranch<1>();
        else
            currentBlock.emitArmBranch<0>();

        return true;
    }, 
    [] (bool PROCNUM) -> bool { 


        if (PROCNUM)
            emit_jal(_LDRH<1>);
        else
            emit_jal(_LDRH<0>);

        emit_lw(psp_a0, psp_k0, 0x38);

        emit_andi(psp_v0, psp_v0, 0x4000);

        emit_srl(psp_t0, psp_v0, 31);
        emit_ins(psp_gp, psp_t0, _flag_N8, _flag_N8);

        emit_slti(psp_t0, psp_v0, 0x4000);
        emit_ins(psp_gp, psp_t0, _flag_V8, _flag_V8);

        emit_sltiu(psp_t0, psp_v0, 1);
        emit_ins(psp_gp, psp_t0, _flag_Z8, _flag_Z8);

        emit_bnel(psp_t0, psp_zero, emit_getCurrAdr() + 44);
        {
            emit_sw(psp_v0, psp_k0, 0x10);  //emit_nop();

            if (PROCNUM)
                emit_jal(_LDRH<1>);
            else
                emit_jal(_LDRH<0>);

            emit_lw(psp_a0, psp_k0, 0x38);

            emit_ori(psp_v0, psp_v0, 0xc000);

            emit_sw(psp_v0, psp_k0, 0x10); 

            emit_movi(psp_a0, 0xa00);
            
            if (PROCNUM)
                emit_jal(_STRH<1>);
            else
                emit_jal(_STRH<0>);

            emit_move(psp_a1, psp_zero);

            emit_lw(psp_a0, psp_k0, 0x34);
            emit_sw(psp_a0, psp_k0, 0x14);
        }

        if (PROCNUM)
            currentBlock.emitArmBranch<1>();
        else
            currentBlock.emitArmBranch<0>();

        return false;
    }
};


template<int PROCNUM>
bool block::emitThumbBlock(){

    use_flags = true;

    //printf("0x%X\n", emit_getCurrAdr()); 

   /* printf("---------------------------------\n");

    printf("BLOCK %s INFO: N ops: %d \n", block_hash, opcodes.size());

    for (int i = 1; i <= 16; ++i){
        printf("R%d: used %d times\n", i-1, reg_usage[i]);
    }*/

    char dasmbuf[1024] = {0};


    reg_alloc.reset(); 

    prefetch_skip = 1;

    if (opcodes.size() == 1){
        opcode op = opcodes.front();

        emit_li(psp_fp, op.op_pc + 2);
        emit_sw(psp_fp, psp_k0, _next_instr); 

        emit_addiu(psp_at, psp_fp, 2);
        emit_sw(psp_at, psp_k0, _R15);

        if (op._op != OP_ITP) load_flags();

        emitThumbOP<PROCNUM>(op);

        if (op._op != OP_ITP) store_flags();

        /*if (onlyITP) {
            printf("%s \n",des_thumb_instructions_set[op.rs1 >>6](op.op_pc, op.rs1, dasmbuf));
        }*/
  
        return false;  
    }else
        emit_li(psp_fp, opcodes.front().op_pc);

    opcode last_op = opcodes.back();
    const bool islastITP = last_op._op == OP_ITP;

    for(opcode op : opcodes){

        const u8 isize = /*(op._op == OP_NOP && op.rd == 0) ? 4 :*/ 2;

        if (op._op != OP_ITP) load_flags();

        reg_alloc.alloc_regs(op); 

        if (last_op.op_pc != op.op_pc)
            emit_prefetch(isize, op.rs1 == 15 || op.rs2 == 15, op._op == OP_ITP);
        else
            //Last op has always to save 
            emit_prefetch(isize, true, true);
        
        emitThumbOP<PROCNUM>(op);
    } 
     
    store_flags();
 
    reg_alloc.dealloc_all(); 

    //possible idle loop, do more checks here
    return false;

}


template<int PROCNUM>
bool block::emitArmBlock(){

    uint32_t conditional_label = 0;
    uint32_t jump_sz = 0;

    intr_instr = 0;

    use_flags = uses_flags;

    char * found = block_hash[0] ? strstr(compiled_functions_hash, block_hash) : NULL;

    if (found != NULL) {
        return arm_compiledOP[(found - compiled_functions_hash) / 51](PROCNUM);
    }

   prefetch_skip = 1;

   if (opcodes.size() == 1){
        opcode op = opcodes.front();
        
        emit_li(psp_fp, op.op_pc + 4);
        emit_sw(psp_fp, psp_k0, _next_instr);

        emit_addiu(psp_at, psp_fp, 4);
        emit_sw(psp_at, psp_k0, _R15);
        
        /*if (op.condition != -1 || op._op >= OP_CMP)*/ load_flags();

        conditional(emitARMOP<PROCNUM>(op))

        /*if (op.condition != -1 || op._op >= OP_CMP)*/ store_flags();

        return (intr_instr == 0);
    }else
        emit_li(psp_fp, opcodes.front().op_pc);
    

    opcode last_op = opcodes.back();
    const bool islastITP = last_op._op == OP_ITP;

    for(opcode op : opcodes){ 
 
        //TODO: with nop and skip prefetch, the next_istr and r15 gets a wrong value
        const u8 isize = /*(op._op == OP_NOP && op.rd == 0) ? 8 :*/ 4;

        if (last_op.op_pc != op.op_pc)
            emit_prefetch(isize, op.rs1 == 15 || op.rs2 == 15 || op.rd == 15, op._op == OP_ITP);
        else
            //Last op has always to save 
            emit_prefetch(isize, true, true);

        if (op.condition != -1 || (op._op >= OP_CMP))
            load_flags();


        //if (op.extra_flags & EXTFL_MERGECOND) printf("MERGECOND at 0x%08X\n", emit_getCurrAdr());

        conditional(emitARMOP<PROCNUM>(op))

    }

    store_flags();

    //possible idle loop, do more checks here
    return (intr_instr == 1) && currentBlock.noReadWriteOP && (currentBlock.branch_addr == currentBlock.start_addr);
}


template<int PROCNUM>
void block::emitArmBranch(){
    uint32_t conditional_label = 0;
    uint32_t jump_sz = 0;

    opcode op = opcodes.back();

    emit_li(psp_fp, op.op_pc + 4);
    emit_sw(psp_fp, psp_k0, _next_instr);

    emit_addiu(psp_at, psp_fp, 4);
    emit_sw(psp_at, psp_k0, _R15);

    conditional(emitARMOP<PROCNUM>(op))
}

// define the template 
template<int PROCNUM>
void block::emitBudgetedBlock(bool thumb_block)
{
	const u32 isize = thumb_block ? 2 : 4;
	uint32_t conditional_label = 0;
	uint32_t jump_sz = 0;
	use_flags = thumb_block ? true : uses_flags;
	flag_loaded = false;
	u32 stop_sites[16];
	u32 stop_count = 0;

	for (u32 i = 0; i < opcodes.size(); i++) {
		opcode op = opcodes[i];
		u32 opcode_bits = thumb_block ? _MMU_read16<PROCNUM, MMU_AT_CODE>(op.op_pc) : _MMU_read32<PROCNUM, MMU_AT_CODE>(op.op_pc);

		if (i > 0) {
			emit_lw(psp_at, psp_k0, _instr_adr);
			emit_li(psp_v0, op.op_pc, 2);
			stop_sites[stop_count++] = emit_fwd_bne(psp_at, psp_v0);
		}

		if (arm_jit_cycles_need_live(opcode_bits, thumb_block ? 1 : 0)) {
			emit_li(psp_a0, PROCNUM, 2);
			emit_li(psp_a1, opcode_bits, 2);
			emit_li(psp_a2, op.op_pc, 2);
			emit_li(psp_a3, thumb_block ? 1 : 0, 2);
			emit_jal(arm_jit_precharge);
			emit_nop();
			emit_li(psp_k0, ((u32)&_ARMPROC), 2);
		} else {
			u32 exec = thumb_block ? arm_jit_charge_thumb(PROCNUM, opcode_bits, op.op_pc) : arm_jit_charge_arm(PROCNUM, opcode_bits, op.op_pc);
			emit_li(psp_at, (u32)&arm_jit_saved_execute[PROCNUM], 2);
			emit_li(psp_v0, exec, 2);
			emit_sw(psp_v0, psp_at, 0);
		}

		emit_li(psp_fp, op.op_pc + isize);
		emit_sw(psp_fp, psp_k0, _next_instr);
		emit_addiu(psp_at, psp_fp, isize);
		emit_sw(psp_at, psp_k0, _R15);

		if (op._op != OP_ITP)
			load_flags();
		if (thumb_block)
			emitThumbOP<PROCNUM>(op);
		else
			conditional(emitARMOP<PROCNUM>(op))
		if (op._op != OP_ITP)
			store_flags();

		emit_lw(psp_at, psp_k0, _next_instr);
		emit_sw(psp_at, psp_k0, _instr_adr);

		emit_li(psp_a0, PROCNUM, 2);
		emit_li(psp_a1, thumb_block ? 1 : 0, 2);
		emit_jal(arm_jit_postfinish);
		emit_nop();
		emit_li(psp_k0, ((u32)&_ARMPROC), 2);

		emit_move(psp_a0, psp_v0);
		emit_jal(arm_jit_block_continue);
		emit_nop();
		emit_li(psp_k0, ((u32)&_ARMPROC), 2);
		if (i + 1 < opcodes.size())
			stop_sites[stop_count++] = emit_fwd_beq(psp_v0, psp_zero);
	}

	for (u32 i = 0; i < stop_count; i++)
		emit_b_fwd_patch(stop_sites[i]);
}

template bool block::emitArmBlock<0>();
template bool block::emitArmBlock<1>();
template void block::emitBudgetedBlock<0>(bool);
template void block::emitBudgetedBlock<1>(bool);

template void block::emitArmBranch<0>();
template void block::emitArmBranch<1>();

template bool block::emitThumbBlock<0>();
template bool block::emitThumbBlock<1>();
