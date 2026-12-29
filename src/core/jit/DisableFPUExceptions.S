
	.global _DisableFPUExceptions

    .set push 
    .set noreorder 
_DisableFPUExceptions: 
    cfc1    $2, $31 
    lui     $8, 0x80 
    and     $8, $2, $8     # Mask off all bits except for 23 of FCR 
    ctc1    $8, $31 
    jr      $31 
    nop 
    .set pop 


.global  set_op_logic_flags 		
.set noat 
.set noreorder

set_op_logic_flags:
    # N
    SRL  $8, $2, 31
    INS  $28, $8, 7, 1  

    # Z 
    SLTIU $8, $2, 1
    JR   $31           
    INS  $28, $8, 6, 1 
  

.global  set_sub_flags 		
.set noat  
.set noreorder

set_sub_flags: 

    # $28 = flags (4 = V, 5 = C, 6 = Z, 7 = N)
    # $2 = result, $4 = left, $5 = right
    # ARM C after subtract is set when left >= right.

    # C
    SLTU $8, $4, $5
    XORI $8, $8, 1
    INS  $28, $8, 5, 1   

    # N
    SRL  $12, $2, 31
    INS  $28, $12, 7, 1  

    # Z 
    SLTIU $8, $2, 1
    INS  $28, $8, 6, 1   

    # V
    XOR $10, $4, $5       
    # Overflow when the operands differ in sign and the result left the sign
    # of the left operand.
    XOR $11, $2, $4
    AND $10, $11, $10      
    SRL $8, $10, 31
    JR   $31           
    INS  $28, $8, 4, 1   


.global  set_and_flags 		
.set noat 
.set noreorder

set_and_flags:
    # AND/TST set N and Z from the result. C comes from the shifter; V is unchanged.
    SRL  $8, $2, 31
    INS  $28, $8, 7, 1

    SLTIU $8, $2, 1
    JR $31
    INS  $28, $8, 6, 1


.global  set_add_flags
.set noat
.set noreorder

set_add_flags:
    # $2 = result, $4 = left, $5 = right
    # N
    SRL  $8, $2, 31
    INS  $28, $8, 7, 1

    # Z
    SLTIU $8, $2, 1
    INS  $28, $8, 6, 1

    # C: unsigned overflow, result < left
    SLTU $8, $2, $4
    INS  $28, $8, 5, 1

    # V: same-sign inputs and sign-changing result
    XOR  $10, $4, $2
    XOR  $11, $5, $2
    AND  $10, $10, $11
    SRL  $8, $10, 31
    JR   $31
    INS  $28, $8, 4, 1