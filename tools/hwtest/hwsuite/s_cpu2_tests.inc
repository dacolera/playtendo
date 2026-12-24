// Gerado por gen_cpu2.py: nao editar.
BODY2(c2_nop_32, 32, "", "nop")
BODY2(c2_nop_128, 128, "", "nop")
BODY2(c2_addu_dep_32, 32, "li $t0, 1\nli $t1, 3\n", "addu $t0, $t0, $t1")
BODY2(c2_addu_dep_128, 128, "li $t0, 1\nli $t1, 3\n", "addu $t0, $t0, $t1")
BODY2(c2_lw_free_32, 32, "", "lw $t0, 0(%2)")
BODY2(c2_lw_free_128, 128, "", "lw $t0, 0(%2)")
BODY2(c2_lw_use_rs_32, 32, "", "lw $t0, 0(%2)\naddu $t1, $t0, $t2")
BODY2(c2_lw_use_rs_128, 128, "", "lw $t0, 0(%2)\naddu $t1, $t0, $t2")
BODY2(c2_lw_use_rt_32, 32, "", "lw $t0, 0(%2)\naddu $t1, $t2, $t0")
BODY2(c2_lw_use_rt_128, 128, "", "lw $t0, 0(%2)\naddu $t1, $t2, $t0")
BODY2(c2_lw_nop_use_32, 32, "", "lw $t0, 0(%2)\nnop\naddu $t1, $t0, $t0")
BODY2(c2_lw_nop_use_128, 128, "", "lw $t0, 0(%2)\nnop\naddu $t1, $t0, $t0")
BODY2(c2_lw_sw_data_32, 32, "", "lw $t0, 0(%2)\nsw $t0, 4(%2)")
BODY2(c2_lw_sw_data_128, 128, "", "lw $t0, 0(%2)\nsw $t0, 4(%2)")
BODY2(c2_lw_nop_sw_data_32, 32, "", "lw $t0, 0(%2)\nnop\nsw $t0, 4(%2)")
BODY2(c2_lw_nop_sw_data_128, 128, "", "lw $t0, 0(%2)\nnop\nsw $t0, 4(%2)")
BODY2(c2_lw_base_32, 32, "", "lw $t0, 8(%2)\nlw $t1, 0($t0)")
BODY2(c2_lw_base_128, 128, "", "lw $t0, 8(%2)\nlw $t1, 0($t0)")
BODY2(c2_lw_nop_base_32, 32, "", "lw $t0, 8(%2)\nnop\nlw $t1, 0($t0)")
BODY2(c2_lw_nop_base_128, 128, "", "lw $t0, 8(%2)\nnop\nlw $t1, 0($t0)")
BODY2(c2_lw_branch_32, 32, "", "lw $t0, 0(%2)\nbne $t0, $zero, 1f\nnop\n1:")
BODY2(c2_lw_branch_128, 128, "", "lw $t0, 0(%2)\nbne $t0, $zero, 1f\nnop\n1:")
BODY2(c2_nop_branch_32, 32, "li $t3, 0\n", "nop\nbne $t3, $zero, 1f\nnop\n1:")
BODY2(c2_nop_branch_128, 128, "li $t3, 0\n", "nop\nbne $t3, $zero, 1f\nnop\n1:")
BODY2(c2_lw_other_use_32, 32, "", "lw $t0, 0(%2)\naddu $t1, $t2, $t2")
BODY2(c2_lw_other_use_128, 128, "", "lw $t0, 0(%2)\naddu $t1, $t2, $t2")
BODY2(c2_lbu_use_32, 32, "", "lbu $t0, 0(%2)\naddu $t1, $t0, $t0")
BODY2(c2_lbu_use_128, 128, "", "lbu $t0, 0(%2)\naddu $t1, $t0, $t0")
BODY2(c2_lh_use_32, 32, "", "lh $t0, 0(%2)\naddu $t1, $t0, $t0")
BODY2(c2_lh_use_128, 128, "", "lh $t0, 0(%2)\naddu $t1, $t0, $t0")
BODY2(c2_ld_free_32, 32, "", "ld $t0, 0(%2)")
BODY2(c2_ld_free_128, 128, "", "ld $t0, 0(%2)")
BODY2(c2_ld_use_32, 32, "", "ld $t0, 0(%2)\ndaddu $t1, $t0, $t0")
BODY2(c2_ld_use_128, 128, "", "ld $t0, 0(%2)\ndaddu $t1, $t0, $t0")
BODY2(c2_lwl_lwr_32, 32, "", "lwl $t0, 0(%2)\nlwr $t0, 3(%2)")
BODY2(c2_lwl_lwr_128, 128, "", "lwl $t0, 0(%2)\nlwr $t0, 3(%2)")
BODY2(c2_lwc1_free_32, 32, "", "lwc1 $f4, 0(%2)")
BODY2(c2_lwc1_free_128, 128, "", "lwc1 $f4, 0(%2)")
BODY2(c2_lwc1_mov_32, 32, "", "lwc1 $f4, 0(%2)\nmov.s $f2, $f4")
BODY2(c2_lwc1_mov_128, 128, "", "lwc1 $f4, 0(%2)\nmov.s $f2, $f4")
BODY2(c2_lwc1_add_32, 32, "", "lwc1 $f4, 0(%2)\nadd.s $f2, $f4, %3")
BODY2(c2_lwc1_add_128, 128, "", "lwc1 $f4, 0(%2)\nadd.s $f2, $f4, %3")
BODY2(c2_ldc1_mov_32, 32, "", "ldc1 $f4, 0(%2)\nmov.d $f2, $f4")
BODY2(c2_ldc1_mov_128, 128, "", "ldc1 $f4, 0(%2)\nmov.d $f2, $f4")
BODY2(c2_lwc1_mfc1_32, 32, "", "lwc1 $f4, 0(%2)\nmfc1 $t0, $f4")
BODY2(c2_lwc1_mfc1_128, 128, "", "lwc1 $f4, 0(%2)\nmfc1 $t0, $f4")
BODY2(c2_sw_32, 32, "", "sw $zero, 0(%2)")
BODY2(c2_sw_128, 128, "", "sw $zero, 0(%2)")
BODY2(c2_sd_32, 32, "", "sd $zero, 0(%2)")
BODY2(c2_sd_128, 128, "", "sd $zero, 0(%2)")
BODY2(c2_sb_32, 32, "", "sb $zero, 0(%2)")
BODY2(c2_sb_128, 128, "", "sb $zero, 0(%2)")
BODY2(c2_swc1_32, 32, "", "swc1 %3, 0(%2)")
BODY2(c2_swc1_128, 128, "", "swc1 %3, 0(%2)")
BODY2(c2_sw_lw_32, 32, "", "sw $zero, 0(%2)\nlw $t0, 0(%2)")
BODY2(c2_sw_lw_128, 128, "", "sw $zero, 0(%2)\nlw $t0, 0(%2)")
BODY2(c2_sw_lw_other_32, 32, "", "sw $zero, 0(%2)\nlw $t0, 16(%2)")
BODY2(c2_sw_lw_other_128, 128, "", "sw $zero, 0(%2)\nlw $t0, 16(%2)")
BODY2(c2_sw_nop_32, 32, "", "sw $zero, 0(%2)\nnop")
BODY2(c2_sw_nop_128, 128, "", "sw $zero, 0(%2)\nnop")
BODY2(c2_addu_sw_32, 32, "", "addu $t0, $t1, $t1\nsw $t0, 0(%2)")
BODY2(c2_addu_sw_128, 128, "", "addu $t0, $t1, $t1\nsw $t0, 0(%2)")
BODY2(c2_ulw_free_32, 32, "", "lw $t0, 0(%7)")
BODY2(c2_ulw_free_128, 128, "", "lw $t0, 0(%7)")
BODY2(c2_ulw_use_32, 32, "", "lw $t0, 0(%7)\naddu $t1, $t0, $t0")
BODY2(c2_ulw_use_128, 128, "", "lw $t0, 0(%7)\naddu $t1, $t0, $t0")
BODY2(c2_uld_free_32, 32, "", "ld $t0, 0(%7)")
BODY2(c2_uld_free_128, 128, "", "ld $t0, 0(%7)")
BODY2(c2_uld_use_32, 32, "", "ld $t0, 0(%7)\ndaddu $t1, $t0, $t0")
BODY2(c2_uld_use_128, 128, "", "ld $t0, 0(%7)\ndaddu $t1, $t0, $t0")
BODY2(c2_usw_32, 32, "", "sw $zero, 64(%7)")
BODY2(c2_usw_128, 128, "", "sw $zero, 64(%7)")
BODY2(c2_usd_32, 32, "", "sd $zero, 64(%7)")
BODY2(c2_usd_128, 128, "", "sd $zero, 64(%7)")
BODY2(c2_usw_usw_32, 32, "", "sw $zero, 64(%7)\nsw $zero, 68(%7)")
BODY2(c2_usw_usw_128, 128, "", "sw $zero, 64(%7)\nsw $zero, 68(%7)")
BODY2(c2_usw_n0_ulw_32, 32, "", "sw $zero, 64(%7)\nlw $t0, 0(%7)")
BODY2(c2_usw_n0_ulw_128, 128, "", "sw $zero, 64(%7)\nlw $t0, 0(%7)")
BODY2(c2_usw_n1_ulw_32, 32, "", "sw $zero, 64(%7)\nnop\nlw $t0, 0(%7)")
BODY2(c2_usw_n1_ulw_128, 128, "", "sw $zero, 64(%7)\nnop\nlw $t0, 0(%7)")
BODY2(c2_usw_n2_ulw_32, 32, "", "sw $zero, 64(%7)\nnop\nnop\nlw $t0, 0(%7)")
BODY2(c2_usw_n2_ulw_128, 128, "", "sw $zero, 64(%7)\nnop\nnop\nlw $t0, 0(%7)")
BODY2(c2_usw_n4_ulw_32, 32, "", "sw $zero, 64(%7)\nnop\nnop\nnop\nnop\nlw $t0, 0(%7)")
BODY2(c2_usw_n4_ulw_128, 128, "", "sw $zero, 64(%7)\nnop\nnop\nnop\nnop\nlw $t0, 0(%7)")
BODY2(c2_usw_n8_ulw_32, 32, "", "sw $zero, 64(%7)\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nlw $t0, 0(%7)")
BODY2(c2_usw_n8_ulw_128, 128, "", "sw $zero, 64(%7)\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nlw $t0, 0(%7)")
BODY2(c2_ulw_n0_usw_32, 32, "", "lw $t0, 0(%7)\nsw $zero, 64(%7)")
BODY2(c2_ulw_n0_usw_128, 128, "", "lw $t0, 0(%7)\nsw $zero, 64(%7)")
BODY2(c2_ulw_n1_usw_32, 32, "", "lw $t0, 0(%7)\nnop\nsw $zero, 64(%7)")
BODY2(c2_ulw_n1_usw_128, 128, "", "lw $t0, 0(%7)\nnop\nsw $zero, 64(%7)")
BODY2(c2_ulw_n2_usw_32, 32, "", "lw $t0, 0(%7)\nnop\nnop\nsw $zero, 64(%7)")
BODY2(c2_ulw_n2_usw_128, 128, "", "lw $t0, 0(%7)\nnop\nnop\nsw $zero, 64(%7)")
BODY2(c2_ulw_n4_usw_32, 32, "", "lw $t0, 0(%7)\nnop\nnop\nnop\nnop\nsw $zero, 64(%7)")
BODY2(c2_ulw_n4_usw_128, 128, "", "lw $t0, 0(%7)\nnop\nnop\nnop\nnop\nsw $zero, 64(%7)")
BODY2(c2_ulw_n8_usw_32, 32, "", "lw $t0, 0(%7)\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nsw $zero, 64(%7)")
BODY2(c2_ulw_n8_usw_128, 128, "", "lw $t0, 0(%7)\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nsw $zero, 64(%7)")
BODY2(c2_ulw_usw_data_32, 32, "", "lw $t0, 0(%7)\nsw $t0, 64(%7)")
BODY2(c2_ulw_usw_data_128, 128, "", "lw $t0, 0(%7)\nsw $t0, 64(%7)")
BODY2(c2_uld_usw_usw_32, 32, "", "ld $t0, 0(%7)\ndsrl32 $t1, $t0, 0\nsw $t1, 64(%7)\nsw $t0, 68(%7)")
BODY2(c2_uld_usw_usw_128, 128, "", "ld $t0, 0(%7)\ndsrl32 $t1, $t0, 0\nsw $t1, 64(%7)\nsw $t0, 68(%7)")
BODY2(c2_uld_usd_32, 32, "", "ld $t0, 0(%7)\nsd $t0, 64(%7)")
BODY2(c2_uld_usd_128, 128, "", "ld $t0, 0(%7)\nsd $t0, 64(%7)")
BODY2(c2_ulw_dmem_sw_32, 32, "", "lw $t0, 0(%7)\nsw $t0, 0(%8)")
BODY2(c2_ulw_dmem_sw_128, 128, "", "lw $t0, 0(%7)\nsw $t0, 0(%8)")
BODY2(c2_uld_dmem_sw_sw_32, 32, "", "ld $t0, 0(%7)\ndsrl32 $t1, $t0, 0\nsw $t1, 0(%8)\nsw $t0, 4(%8)")
BODY2(c2_uld_dmem_sw_sw_128, 128, "", "ld $t0, 0(%7)\ndsrl32 $t1, $t0, 0\nsw $t1, 0(%8)\nsw $t0, 4(%8)")
BODY2(c2_dmem_lw_32, 32, "", "lw $t0, 0(%8)")
BODY2(c2_dmem_lw_128, 128, "", "lw $t0, 0(%8)")
BODY2(c2_dmem_lw_use_32, 32, "", "lw $t0, 0(%8)\naddu $t1, $t0, $t0")
BODY2(c2_dmem_lw_use_128, 128, "", "lw $t0, 0(%8)\naddu $t1, $t0, $t0")
BODY2(c2_dmem_sw_32, 32, "", "sw $zero, 0(%8)")
BODY2(c2_dmem_sw_128, 128, "", "sw $zero, 0(%8)")
BODY2(c2_dmem_sw_sw_32, 32, "", "sw $zero, 0(%8)\nsw $zero, 4(%8)")
BODY2(c2_dmem_sw_sw_128, 128, "", "sw $zero, 0(%8)\nsw $zero, 4(%8)")
BODY2(c2_dmem_sw_lw_32, 32, "", "sw $zero, 0(%8)\nlw $t0, 0(%8)")
BODY2(c2_dmem_sw_lw_128, 128, "", "sw $zero, 0(%8)\nlw $t0, 0(%8)")
BODY2(c2_mfc0_same_32, 32, "", "mfc0 $t0, $12")
BODY2(c2_mfc0_same_128, 128, "", "mfc0 $t0, $12")
BODY2(c2_mfc0_alt_32, 32, "", "mfc0 $t0, $12\nmfc0 $t1, $12")
BODY2(c2_mfc0_alt_128, 128, "", "mfc0 $t0, $12\nmfc0 $t1, $12")
BODY2(c2_mfc0_count_32, 32, "", "mfc0 $t0, $9")
BODY2(c2_mfc0_count_128, 128, "", "mfc0 $t0, $9")
BODY2(c2_mfc0_nop_32, 32, "", "mfc0 $t0, $12\nnop")
BODY2(c2_mfc0_nop_128, 128, "", "mfc0 $t0, $12\nnop")
BODY2(c2_mfc0_use_32, 32, "", "mfc0 $t0, $12\naddu $t1, $t0, $t0")
BODY2(c2_mfc0_use_128, 128, "", "mfc0 $t0, $12\naddu $t1, $t0, $t0")
BODY2(c2_mfc0_nop_use_32, 32, "", "mfc0 $t0, $12\nnop\naddu $t1, $t0, $t0")
BODY2(c2_mfc0_nop_use_128, 128, "", "mfc0 $t0, $12\nnop\naddu $t1, $t0, $t0")
BODY2(c2_dmfc0_epc_32, 32, "", "dmfc0 $t0, $14")
BODY2(c2_dmfc0_epc_128, 128, "", "dmfc0 $t0, $14")
BODY2(c2_mtc0_status_32, 32, "mfc0 $t1, $12\n", "mtc0 $t1, $12")
BODY2(c2_mtc0_status_128, 128, "mfc0 $t1, $12\n", "mtc0 $t1, $12")
BODY2(c2_mtc0_nop_32, 32, "mfc0 $t1, $12\n", "mtc0 $t1, $12\nnop")
BODY2(c2_mtc0_nop_128, 128, "mfc0 $t1, $12\n", "mtc0 $t1, $12\nnop")
BODY2(c2_mtc0_mfc0_32, 32, "mfc0 $t1, $12\n", "mtc0 $t1, $12\nmfc0 $t0, $12")
BODY2(c2_mtc0_mfc0_128, 128, "mfc0 $t1, $12\n", "mtc0 $t1, $12\nmfc0 $t0, $12")
BODY2(c2_mtc0_nop_mfc0_32, 32, "mfc0 $t1, $12\n", "mtc0 $t1, $12\nnop\nmfc0 $t0, $12")
BODY2(c2_mtc0_nop_mfc0_128, 128, "mfc0 $t1, $12\n", "mtc0 $t1, $12\nnop\nmfc0 $t0, $12")
BODY2(c2_mtc0_epc_32, 32, "mfc0 $t1, $14\n", "mtc0 $t1, $14")
BODY2(c2_mtc0_epc_128, 128, "mfc0 $t1, $14\n", "mtc0 $t1, $14")
BODY2(c2_beq_taken_32, 32, "", "beq $zero, $zero, 1f\nnop\n1:")
BODY2(c2_beq_taken_128, 128, "", "beq $zero, $zero, 1f\nnop\n1:")
BODY2(c2_beq_not_32, 32, "li $t0, 1\n", "beq $t0, $zero, 1f\nnop\n1:")
BODY2(c2_beq_not_128, 128, "li $t0, 1\n", "beq $t0, $zero, 1f\nnop\n1:")
BODY2(c2_beql_taken_32, 32, "", "beql $zero, $zero, 1f\nnop\n1:")
BODY2(c2_beql_taken_128, 128, "", "beql $zero, $zero, 1f\nnop\n1:")
BODY2(c2_beql_not_32, 32, "li $t0, 1\n", "beql $t0, $zero, 1f\nnop\n1:")
BODY2(c2_beql_not_128, 128, "li $t0, 1\n", "beql $t0, $zero, 1f\nnop\n1:")
BODY2(c2_bal_32, 32, "", "bal 1f\nnop\n1:")
BODY2(c2_bal_128, 128, "", "bal 1f\nnop\n1:")
BODY2(c2_j_32, 32, "", "j 1f\nnop\n1:")
BODY2(c2_j_128, 128, "", "j 1f\nnop\n1:")
BODY2(c2_jal_32, 32, "", "jal 1f\nnop\n1:")
BODY2(c2_jal_128, 128, "", "jal 1f\nnop\n1:")
BODY2(c2_la_only_32, 32, "", "la $t0, 1f\n1:")
BODY2(c2_la_only_128, 128, "", "la $t0, 1f\n1:")
BODY2(c2_la_jr_32, 32, "", "la $t0, 1f\njr $t0\nnop\n1:")
BODY2(c2_la_jr_128, 128, "", "la $t0, 1f\njr $t0\nnop\n1:")
BODY2(c2_la_jalr_32, 32, "", "la $t0, 1f\njalr $t0\nnop\n1:")
BODY2(c2_la_jalr_128, 128, "", "la $t0, 1f\njalr $t0\nnop\n1:")
BODY2(c2_beq_taken_skip_32, 32, "", "beq $zero, $zero, 1f\nnop\nnop\nnop\n1:")
BODY2(c2_beq_taken_skip_128, 128, "", "beq $zero, $zero, 1f\nnop\nnop\nnop\n1:")
BODY2(c2_mult_only_32, 32, "li $t0, 1234567\nli $t1, 678\n", "mult $t0, $t1")
BODY2(c2_mult_only_128, 128, "li $t0, 1234567\nli $t1, 678\n", "mult $t0, $t1")
BODY2(c2_mult_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "mult $t0, $t1\nmflo $t2")
BODY2(c2_mult_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "mult $t0, $t1\nmflo $t2")
BODY2(c2_mult_n2_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "mult $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_mult_n2_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "mult $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_multu_only_32, 32, "li $t0, 1234567\nli $t1, 678\n", "multu $t0, $t1")
BODY2(c2_multu_only_128, 128, "li $t0, 1234567\nli $t1, 678\n", "multu $t0, $t1")
BODY2(c2_multu_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "multu $t0, $t1\nmflo $t2")
BODY2(c2_multu_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "multu $t0, $t1\nmflo $t2")
BODY2(c2_multu_n2_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "multu $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_multu_n2_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "multu $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_dmult_only_32, 32, "li $t0, 1234567\nli $t1, 678\n", "dmult $t0, $t1")
BODY2(c2_dmult_only_128, 128, "li $t0, 1234567\nli $t1, 678\n", "dmult $t0, $t1")
BODY2(c2_dmult_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "dmult $t0, $t1\nmflo $t2")
BODY2(c2_dmult_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "dmult $t0, $t1\nmflo $t2")
BODY2(c2_dmult_n2_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "dmult $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_dmult_n2_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "dmult $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_dmultu_only_32, 32, "li $t0, 1234567\nli $t1, 678\n", "dmultu $t0, $t1")
BODY2(c2_dmultu_only_128, 128, "li $t0, 1234567\nli $t1, 678\n", "dmultu $t0, $t1")
BODY2(c2_dmultu_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "dmultu $t0, $t1\nmflo $t2")
BODY2(c2_dmultu_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "dmultu $t0, $t1\nmflo $t2")
BODY2(c2_dmultu_n2_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "dmultu $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_dmultu_n2_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "dmultu $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_div_only_32, 32, "li $t0, 1234567\nli $t1, 678\n", "div $zero, $t0, $t1")
BODY2(c2_div_only_128, 128, "li $t0, 1234567\nli $t1, 678\n", "div $zero, $t0, $t1")
BODY2(c2_div_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "div $zero, $t0, $t1\nmflo $t2")
BODY2(c2_div_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "div $zero, $t0, $t1\nmflo $t2")
BODY2(c2_div_n2_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "div $zero, $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_div_n2_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "div $zero, $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_divu_only_32, 32, "li $t0, 1234567\nli $t1, 678\n", "divu $zero, $t0, $t1")
BODY2(c2_divu_only_128, 128, "li $t0, 1234567\nli $t1, 678\n", "divu $zero, $t0, $t1")
BODY2(c2_divu_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "divu $zero, $t0, $t1\nmflo $t2")
BODY2(c2_divu_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "divu $zero, $t0, $t1\nmflo $t2")
BODY2(c2_divu_n2_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "divu $zero, $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_divu_n2_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "divu $zero, $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_ddiv_only_32, 32, "li $t0, 1234567\nli $t1, 678\n", "ddiv $zero, $t0, $t1")
BODY2(c2_ddiv_only_128, 128, "li $t0, 1234567\nli $t1, 678\n", "ddiv $zero, $t0, $t1")
BODY2(c2_ddiv_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "ddiv $zero, $t0, $t1\nmflo $t2")
BODY2(c2_ddiv_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "ddiv $zero, $t0, $t1\nmflo $t2")
BODY2(c2_ddiv_n2_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "ddiv $zero, $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_ddiv_n2_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "ddiv $zero, $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_ddivu_only_32, 32, "li $t0, 1234567\nli $t1, 678\n", "ddivu $zero, $t0, $t1")
BODY2(c2_ddivu_only_128, 128, "li $t0, 1234567\nli $t1, 678\n", "ddivu $zero, $t0, $t1")
BODY2(c2_ddivu_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "ddivu $zero, $t0, $t1\nmflo $t2")
BODY2(c2_ddivu_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "ddivu $zero, $t0, $t1\nmflo $t2")
BODY2(c2_ddivu_n2_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "ddivu $zero, $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_ddivu_n2_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "ddivu $zero, $t0, $t1\nnop\nnop\nmflo $t2")
BODY2(c2_mult_n8_mflo_32, 32, "li $t0, 1234567\nli $t1, 678\n", "mult $t0, $t1\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nmflo $t2")
BODY2(c2_mult_n8_mflo_128, 128, "li $t0, 1234567\nli $t1, 678\n", "mult $t0, $t1\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nmflo $t2")
BODY2(c2_mflo_only_32, 32, "", "mflo $t2")
BODY2(c2_mflo_only_128, 128, "", "mflo $t2")
BODY2(c2_mthi_32, 32, "", "mthi $t0")
BODY2(c2_mthi_128, 128, "", "mthi $t0")
BODY2(c2_dsll_32, 32, "li $t0, 1\n", "dsll $t0, $t0, 1")
BODY2(c2_dsll_128, 128, "li $t0, 1\n", "dsll $t0, $t0, 1")
BODY2(c2_dsllv_32, 32, "li $t0, 1\nli $t1, 1\n", "dsllv $t0, $t0, $t1")
BODY2(c2_dsllv_128, 128, "li $t0, 1\nli $t1, 1\n", "dsllv $t0, $t0, $t1")
BODY2(c2_daddu_32, 32, "li $t0, 1\nli $t1, 3\n", "daddu $t0, $t0, $t1")
BODY2(c2_daddu_128, 128, "li $t0, 1\nli $t1, 3\n", "daddu $t0, $t0, $t1")
BODY2(c2_adds_free_32, 32, "", "add.s $f0, %3, %4")
BODY2(c2_adds_free_128, 128, "", "add.s $f0, %3, %4")
BODY2(c2_adds_use_32, 32, "", "add.s $f0, %3, %4\nmov.s $f2, $f0")
BODY2(c2_adds_use_128, 128, "", "add.s $f0, %3, %4\nmov.s $f2, $f0")
BODY2(c2_adds_dep_32, 32, "mov.s $f0, %3\n", "add.s $f0, $f0, %4")
BODY2(c2_adds_dep_128, 128, "mov.s $f0, %3\n", "add.s $f0, $f0, %4")
BODY2(c2_subs_free_32, 32, "", "sub.s $f0, %3, %4")
BODY2(c2_subs_free_128, 128, "", "sub.s $f0, %3, %4")
BODY2(c2_subs_use_32, 32, "", "sub.s $f0, %3, %4\nmov.s $f2, $f0")
BODY2(c2_subs_use_128, 128, "", "sub.s $f0, %3, %4\nmov.s $f2, $f0")
BODY2(c2_subs_dep_32, 32, "mov.s $f0, %3\n", "sub.s $f0, $f0, %4")
BODY2(c2_subs_dep_128, 128, "mov.s $f0, %3\n", "sub.s $f0, $f0, %4")
BODY2(c2_muls_free_32, 32, "", "mul.s $f0, %3, %4")
BODY2(c2_muls_free_128, 128, "", "mul.s $f0, %3, %4")
BODY2(c2_muls_use_32, 32, "", "mul.s $f0, %3, %4\nmov.s $f2, $f0")
BODY2(c2_muls_use_128, 128, "", "mul.s $f0, %3, %4\nmov.s $f2, $f0")
BODY2(c2_muls_dep_32, 32, "mov.s $f0, %3\n", "mul.s $f0, $f0, %4")
BODY2(c2_muls_dep_128, 128, "mov.s $f0, %3\n", "mul.s $f0, $f0, %4")
BODY2(c2_divs_free_32, 32, "", "div.s $f0, %3, %4")
BODY2(c2_divs_free_128, 128, "", "div.s $f0, %3, %4")
BODY2(c2_divs_use_32, 32, "", "div.s $f0, %3, %4\nmov.s $f2, $f0")
BODY2(c2_divs_use_128, 128, "", "div.s $f0, %3, %4\nmov.s $f2, $f0")
BODY2(c2_divs_dep_32, 32, "mov.s $f0, %3\n", "div.s $f0, $f0, %4")
BODY2(c2_divs_dep_128, 128, "mov.s $f0, %3\n", "div.s $f0, $f0, %4")
BODY2(c2_addd_free_32, 32, "", "add.d $f0, %5, %6")
BODY2(c2_addd_free_128, 128, "", "add.d $f0, %5, %6")
BODY2(c2_addd_use_32, 32, "", "add.d $f0, %5, %6\nmov.d $f2, $f0")
BODY2(c2_addd_use_128, 128, "", "add.d $f0, %5, %6\nmov.d $f2, $f0")
BODY2(c2_addd_dep_32, 32, "mov.d $f0, %5\n", "add.d $f0, $f0, %6")
BODY2(c2_addd_dep_128, 128, "mov.d $f0, %5\n", "add.d $f0, $f0, %6")
BODY2(c2_subd_free_32, 32, "", "sub.d $f0, %5, %6")
BODY2(c2_subd_free_128, 128, "", "sub.d $f0, %5, %6")
BODY2(c2_subd_use_32, 32, "", "sub.d $f0, %5, %6\nmov.d $f2, $f0")
BODY2(c2_subd_use_128, 128, "", "sub.d $f0, %5, %6\nmov.d $f2, $f0")
BODY2(c2_subd_dep_32, 32, "mov.d $f0, %5\n", "sub.d $f0, $f0, %6")
BODY2(c2_subd_dep_128, 128, "mov.d $f0, %5\n", "sub.d $f0, $f0, %6")
BODY2(c2_muld_free_32, 32, "", "mul.d $f0, %5, %6")
BODY2(c2_muld_free_128, 128, "", "mul.d $f0, %5, %6")
BODY2(c2_muld_use_32, 32, "", "mul.d $f0, %5, %6\nmov.d $f2, $f0")
BODY2(c2_muld_use_128, 128, "", "mul.d $f0, %5, %6\nmov.d $f2, $f0")
BODY2(c2_muld_dep_32, 32, "mov.d $f0, %5\n", "mul.d $f0, $f0, %6")
BODY2(c2_muld_dep_128, 128, "mov.d $f0, %5\n", "mul.d $f0, $f0, %6")
BODY2(c2_divd_free_32, 32, "", "div.d $f0, %5, %6")
BODY2(c2_divd_free_128, 128, "", "div.d $f0, %5, %6")
BODY2(c2_divd_use_32, 32, "", "div.d $f0, %5, %6\nmov.d $f2, $f0")
BODY2(c2_divd_use_128, 128, "", "div.d $f0, %5, %6\nmov.d $f2, $f0")
BODY2(c2_divd_dep_32, 32, "mov.d $f0, %5\n", "div.d $f0, $f0, %6")
BODY2(c2_divd_dep_128, 128, "mov.d $f0, %5\n", "div.d $f0, $f0, %6")
BODY2(c2_sqrts_free_32, 32, "", "sqrt.s $f0, %3")
BODY2(c2_sqrts_free_128, 128, "", "sqrt.s $f0, %3")
BODY2(c2_sqrts_use_32, 32, "", "sqrt.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_sqrts_use_128, 128, "", "sqrt.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_abss_free_32, 32, "", "abs.s $f0, %3")
BODY2(c2_abss_free_128, 128, "", "abs.s $f0, %3")
BODY2(c2_abss_use_32, 32, "", "abs.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_abss_use_128, 128, "", "abs.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_negs_free_32, 32, "", "neg.s $f0, %3")
BODY2(c2_negs_free_128, 128, "", "neg.s $f0, %3")
BODY2(c2_negs_use_32, 32, "", "neg.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_negs_use_128, 128, "", "neg.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_movs_free_32, 32, "", "mov.s $f0, %3")
BODY2(c2_movs_free_128, 128, "", "mov.s $f0, %3")
BODY2(c2_movs_use_32, 32, "", "mov.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_movs_use_128, 128, "", "mov.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_cvtds_free_32, 32, "", "cvt.d.s $f0, %3")
BODY2(c2_cvtds_free_128, 128, "", "cvt.d.s $f0, %3")
BODY2(c2_cvtds_use_32, 32, "", "cvt.d.s $f0, %3\nmov.d $f2, $f0")
BODY2(c2_cvtds_use_128, 128, "", "cvt.d.s $f0, %3\nmov.d $f2, $f0")
BODY2(c2_cvtws_free_32, 32, "", "cvt.w.s $f0, %3")
BODY2(c2_cvtws_free_128, 128, "", "cvt.w.s $f0, %3")
BODY2(c2_cvtws_use_32, 32, "", "cvt.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_cvtws_use_128, 128, "", "cvt.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_truncws_free_32, 32, "", "trunc.w.s $f0, %3")
BODY2(c2_truncws_free_128, 128, "", "trunc.w.s $f0, %3")
BODY2(c2_truncws_use_32, 32, "", "trunc.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_truncws_use_128, 128, "", "trunc.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_roundws_free_32, 32, "", "round.w.s $f0, %3")
BODY2(c2_roundws_free_128, 128, "", "round.w.s $f0, %3")
BODY2(c2_roundws_use_32, 32, "", "round.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_roundws_use_128, 128, "", "round.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_ceilws_free_32, 32, "", "ceil.w.s $f0, %3")
BODY2(c2_ceilws_free_128, 128, "", "ceil.w.s $f0, %3")
BODY2(c2_ceilws_use_32, 32, "", "ceil.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_ceilws_use_128, 128, "", "ceil.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_floorws_free_32, 32, "", "floor.w.s $f0, %3")
BODY2(c2_floorws_free_128, 128, "", "floor.w.s $f0, %3")
BODY2(c2_floorws_use_32, 32, "", "floor.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_floorws_use_128, 128, "", "floor.w.s $f0, %3\nmov.s $f2, $f0")
BODY2(c2_cvtls_free_32, 32, "", "cvt.l.s $f0, %3")
BODY2(c2_cvtls_free_128, 128, "", "cvt.l.s $f0, %3")
BODY2(c2_cvtls_use_32, 32, "", "cvt.l.s $f0, %3\nmov.d $f2, $f0")
BODY2(c2_cvtls_use_128, 128, "", "cvt.l.s $f0, %3\nmov.d $f2, $f0")
BODY2(c2_truncls_free_32, 32, "", "trunc.l.s $f0, %3")
BODY2(c2_truncls_free_128, 128, "", "trunc.l.s $f0, %3")
BODY2(c2_truncls_use_32, 32, "", "trunc.l.s $f0, %3\nmov.d $f2, $f0")
BODY2(c2_truncls_use_128, 128, "", "trunc.l.s $f0, %3\nmov.d $f2, $f0")
BODY2(c2_sqrtd_free_32, 32, "", "sqrt.d $f0, %5")
BODY2(c2_sqrtd_free_128, 128, "", "sqrt.d $f0, %5")
BODY2(c2_sqrtd_use_32, 32, "", "sqrt.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_sqrtd_use_128, 128, "", "sqrt.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_absd_free_32, 32, "", "abs.d $f0, %5")
BODY2(c2_absd_free_128, 128, "", "abs.d $f0, %5")
BODY2(c2_absd_use_32, 32, "", "abs.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_absd_use_128, 128, "", "abs.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_negd_free_32, 32, "", "neg.d $f0, %5")
BODY2(c2_negd_free_128, 128, "", "neg.d $f0, %5")
BODY2(c2_negd_use_32, 32, "", "neg.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_negd_use_128, 128, "", "neg.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_movd_free_32, 32, "", "mov.d $f0, %5")
BODY2(c2_movd_free_128, 128, "", "mov.d $f0, %5")
BODY2(c2_movd_use_32, 32, "", "mov.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_movd_use_128, 128, "", "mov.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_cvtsd_free_32, 32, "", "cvt.s.d $f0, %5")
BODY2(c2_cvtsd_free_128, 128, "", "cvt.s.d $f0, %5")
BODY2(c2_cvtsd_use_32, 32, "", "cvt.s.d $f0, %5\nmov.s $f2, $f0")
BODY2(c2_cvtsd_use_128, 128, "", "cvt.s.d $f0, %5\nmov.s $f2, $f0")
BODY2(c2_cvtwd_free_32, 32, "", "cvt.w.d $f0, %5")
BODY2(c2_cvtwd_free_128, 128, "", "cvt.w.d $f0, %5")
BODY2(c2_cvtwd_use_32, 32, "", "cvt.w.d $f0, %5\nmov.s $f2, $f0")
BODY2(c2_cvtwd_use_128, 128, "", "cvt.w.d $f0, %5\nmov.s $f2, $f0")
BODY2(c2_truncwd_free_32, 32, "", "trunc.w.d $f0, %5")
BODY2(c2_truncwd_free_128, 128, "", "trunc.w.d $f0, %5")
BODY2(c2_truncwd_use_32, 32, "", "trunc.w.d $f0, %5\nmov.s $f2, $f0")
BODY2(c2_truncwd_use_128, 128, "", "trunc.w.d $f0, %5\nmov.s $f2, $f0")
BODY2(c2_cvtld_free_32, 32, "", "cvt.l.d $f0, %5")
BODY2(c2_cvtld_free_128, 128, "", "cvt.l.d $f0, %5")
BODY2(c2_cvtld_use_32, 32, "", "cvt.l.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_cvtld_use_128, 128, "", "cvt.l.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_truncld_free_32, 32, "", "trunc.l.d $f0, %5")
BODY2(c2_truncld_free_128, 128, "", "trunc.l.d $f0, %5")
BODY2(c2_truncld_use_32, 32, "", "trunc.l.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_truncld_use_128, 128, "", "trunc.l.d $f0, %5\nmov.d $f2, $f0")
BODY2(c2_cvtsw_free_32, 32, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.s.w $f0, $f4")
BODY2(c2_cvtsw_free_128, 128, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.s.w $f0, $f4")
BODY2(c2_cvtsw_use_32, 32, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.s.w $f0, $f4\nmov.s $f2, $f0")
BODY2(c2_cvtsw_use_128, 128, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.s.w $f0, $f4\nmov.s $f2, $f0")
BODY2(c2_cvtdw_free_32, 32, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.d.w $f0, $f4")
BODY2(c2_cvtdw_free_128, 128, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.d.w $f0, $f4")
BODY2(c2_cvtdw_use_32, 32, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.d.w $f0, $f4\nmov.d $f2, $f0")
BODY2(c2_cvtdw_use_128, 128, "li $t0, 7\nmtc1 $t0, $f4\n", "cvt.d.w $f0, $f4\nmov.d $f2, $f0")
BODY2(c2_cvtsl_free_32, 32, "li $t0, 7\ndmtc1 $t0, $f4\n", "cvt.s.l $f0, $f4")
BODY2(c2_cvtsl_free_128, 128, "li $t0, 7\ndmtc1 $t0, $f4\n", "cvt.s.l $f0, $f4")
BODY2(c2_cvtsl_use_32, 32, "li $t0, 7\ndmtc1 $t0, $f4\n", "cvt.s.l $f0, $f4\nmov.s $f2, $f0")
BODY2(c2_cvtsl_use_128, 128, "li $t0, 7\ndmtc1 $t0, $f4\n", "cvt.s.l $f0, $f4\nmov.s $f2, $f0")
BODY2(c2_cvtdl_free_32, 32, "li $t0, 7\ndmtc1 $t0, $f4\n", "cvt.d.l $f0, $f4")
BODY2(c2_cvtdl_free_128, 128, "li $t0, 7\ndmtc1 $t0, $f4\n", "cvt.d.l $f0, $f4")
BODY2(c2_cvtdl_use_32, 32, "li $t0, 7\ndmtc1 $t0, $f4\n", "cvt.d.l $f0, $f4\nmov.d $f2, $f0")
BODY2(c2_cvtdl_use_128, 128, "li $t0, 7\ndmtc1 $t0, $f4\n", "cvt.d.l $f0, $f4\nmov.d $f2, $f0")
BODY2(c2_adds_mfc1_32, 32, "", "add.s $f0, %3, %4\nmfc1 $t0, $f0")
BODY2(c2_adds_mfc1_128, 128, "", "add.s $f0, %3, %4\nmfc1 $t0, $f0")
BODY2(c2_adds_swc1_32, 32, "", "add.s $f0, %3, %4\nswc1 $f0, 0(%2)")
BODY2(c2_adds_swc1_128, 128, "", "add.s $f0, %3, %4\nswc1 $f0, 0(%2)")
BODY2(c2_adds_nop_use_32, 32, "", "add.s $f0, %3, %4\nnop\nmov.s $f2, $f0")
BODY2(c2_adds_nop_use_128, 128, "", "add.s $f0, %3, %4\nnop\nmov.s $f2, $f0")
BODY2(c2_muls_adds_ind_32, 32, "", "mul.s $f0, %3, %4\nadd.s $f2, %3, %4")
BODY2(c2_muls_adds_ind_128, 128, "", "mul.s $f0, %3, %4\nadd.s $f2, %3, %4")
BODY2(c2_muls_adds_dep_32, 32, "", "mul.s $f0, %3, %4\nadd.s $f2, $f0, %4")
BODY2(c2_muls_adds_dep_128, 128, "", "mul.s $f0, %3, %4\nadd.s $f2, $f0, %4")
BODY2(c2_c_eq_s_32, 32, "", "c.eq.s %3, %4")
BODY2(c2_c_eq_s_128, 128, "", "c.eq.s %3, %4")
BODY2(c2_c_eq_s_nop_bc1t_32, 32, "", "c.eq.s %3, %3\nnop\nbc1t 1f\nnop\n1:")
BODY2(c2_c_eq_s_nop_bc1t_128, 128, "", "c.eq.s %3, %3\nnop\nbc1t 1f\nnop\n1:")
BODY2(c2_c_eq_s_nop_bc1f_32, 32, "", "c.eq.s %3, %3\nnop\nbc1f 1f\nnop\n1:")
BODY2(c2_c_eq_s_nop_bc1f_128, 128, "", "c.eq.s %3, %3\nnop\nbc1f 1f\nnop\n1:")
BODY2(c2_c_eq_d_32, 32, "", "c.eq.d %5, %6")
BODY2(c2_c_eq_d_128, 128, "", "c.eq.d %5, %6")
BODY2(c2_mtc1_free_32, 32, "li $t0, 7\n", "mtc1 $t0, $f4")
BODY2(c2_mtc1_free_128, 128, "li $t0, 7\n", "mtc1 $t0, $f4")
BODY2(c2_mtc1_use_32, 32, "li $t0, 7\n", "mtc1 $t0, $f4\nmov.s $f2, $f4")
BODY2(c2_mtc1_use_128, 128, "li $t0, 7\n", "mtc1 $t0, $f4\nmov.s $f2, $f4")
BODY2(c2_mtc1_cvt_32, 32, "li $t0, 7\n", "mtc1 $t0, $f4\ncvt.s.w $f0, $f4")
BODY2(c2_mtc1_cvt_128, 128, "li $t0, 7\n", "mtc1 $t0, $f4\ncvt.s.w $f0, $f4")
BODY2(c2_dmtc1_free_32, 32, "li $t0, 7\n", "dmtc1 $t0, $f4")
BODY2(c2_dmtc1_free_128, 128, "li $t0, 7\n", "dmtc1 $t0, $f4")
BODY2(c2_mfc1_free_32, 32, "", "mfc1 $t0, %3")
BODY2(c2_mfc1_free_128, 128, "", "mfc1 $t0, %3")
BODY2(c2_mfc1_use_32, 32, "", "mfc1 $t0, %3\naddu $t1, $t0, $t0")
BODY2(c2_mfc1_use_128, 128, "", "mfc1 $t0, %3\naddu $t1, $t0, $t0")
BODY2(c2_dmfc1_free_32, 32, "", "dmfc1 $t0, %5")
BODY2(c2_dmfc1_free_128, 128, "", "dmfc1 $t0, %5")
BODY2(c2_cfc1_32, 32, "", "cfc1 $t0, $31")
BODY2(c2_cfc1_128, 128, "", "cfc1 $t0, $31")
BODY2(c2_cfc1_use_32, 32, "", "cfc1 $t0, $31\naddu $t1, $t0, $t0")
BODY2(c2_cfc1_use_128, 128, "", "cfc1 $t0, $31\naddu $t1, $t0, $t0")
BODY2(c2_ctc1_32, 32, "cfc1 $t0, $31\n", "ctc1 $t0, $31")
BODY2(c2_ctc1_128, 128, "cfc1 $t0, $31\n", "ctc1 $t0, $31")
static const c2test_t c2tests[] = {
    {"nop", c2_nop_32, 32, 1},
    {"nop", c2_nop_128, 128, 1},
    {"addu_dep", c2_addu_dep_32, 32, 1},
    {"addu_dep", c2_addu_dep_128, 128, 1},
    {"lw_free", c2_lw_free_32, 32, 1},
    {"lw_free", c2_lw_free_128, 128, 1},
    {"lw_use_rs", c2_lw_use_rs_32, 32, 2},
    {"lw_use_rs", c2_lw_use_rs_128, 128, 2},
    {"lw_use_rt", c2_lw_use_rt_32, 32, 2},
    {"lw_use_rt", c2_lw_use_rt_128, 128, 2},
    {"lw_nop_use", c2_lw_nop_use_32, 32, 3},
    {"lw_nop_use", c2_lw_nop_use_128, 128, 3},
    {"lw_sw_data", c2_lw_sw_data_32, 32, 2},
    {"lw_sw_data", c2_lw_sw_data_128, 128, 2},
    {"lw_nop_sw_data", c2_lw_nop_sw_data_32, 32, 3},
    {"lw_nop_sw_data", c2_lw_nop_sw_data_128, 128, 3},
    {"lw_base", c2_lw_base_32, 32, 2},
    {"lw_base", c2_lw_base_128, 128, 2},
    {"lw_nop_base", c2_lw_nop_base_32, 32, 3},
    {"lw_nop_base", c2_lw_nop_base_128, 128, 3},
    {"lw_branch", c2_lw_branch_32, 32, 3},
    {"lw_branch", c2_lw_branch_128, 128, 3},
    {"nop_branch", c2_nop_branch_32, 32, 3},
    {"nop_branch", c2_nop_branch_128, 128, 3},
    {"lw_other_use", c2_lw_other_use_32, 32, 2},
    {"lw_other_use", c2_lw_other_use_128, 128, 2},
    {"lbu_use", c2_lbu_use_32, 32, 2},
    {"lbu_use", c2_lbu_use_128, 128, 2},
    {"lh_use", c2_lh_use_32, 32, 2},
    {"lh_use", c2_lh_use_128, 128, 2},
    {"ld_free", c2_ld_free_32, 32, 1},
    {"ld_free", c2_ld_free_128, 128, 1},
    {"ld_use", c2_ld_use_32, 32, 2},
    {"ld_use", c2_ld_use_128, 128, 2},
    {"lwl_lwr", c2_lwl_lwr_32, 32, 2},
    {"lwl_lwr", c2_lwl_lwr_128, 128, 2},
    {"lwc1_free", c2_lwc1_free_32, 32, 1},
    {"lwc1_free", c2_lwc1_free_128, 128, 1},
    {"lwc1_mov", c2_lwc1_mov_32, 32, 2},
    {"lwc1_mov", c2_lwc1_mov_128, 128, 2},
    {"lwc1_add", c2_lwc1_add_32, 32, 2},
    {"lwc1_add", c2_lwc1_add_128, 128, 2},
    {"ldc1_mov", c2_ldc1_mov_32, 32, 2},
    {"ldc1_mov", c2_ldc1_mov_128, 128, 2},
    {"lwc1_mfc1", c2_lwc1_mfc1_32, 32, 2},
    {"lwc1_mfc1", c2_lwc1_mfc1_128, 128, 2},
    {"sw", c2_sw_32, 32, 1},
    {"sw", c2_sw_128, 128, 1},
    {"sd", c2_sd_32, 32, 1},
    {"sd", c2_sd_128, 128, 1},
    {"sb", c2_sb_32, 32, 1},
    {"sb", c2_sb_128, 128, 1},
    {"swc1", c2_swc1_32, 32, 1},
    {"swc1", c2_swc1_128, 128, 1},
    {"sw_lw", c2_sw_lw_32, 32, 2},
    {"sw_lw", c2_sw_lw_128, 128, 2},
    {"sw_lw_other", c2_sw_lw_other_32, 32, 2},
    {"sw_lw_other", c2_sw_lw_other_128, 128, 2},
    {"sw_nop", c2_sw_nop_32, 32, 2},
    {"sw_nop", c2_sw_nop_128, 128, 2},
    {"addu_sw", c2_addu_sw_32, 32, 2},
    {"addu_sw", c2_addu_sw_128, 128, 2},
    {"ulw_free", c2_ulw_free_32, 32, 1},
    {"ulw_free", c2_ulw_free_128, 128, 1},
    {"ulw_use", c2_ulw_use_32, 32, 2},
    {"ulw_use", c2_ulw_use_128, 128, 2},
    {"uld_free", c2_uld_free_32, 32, 1},
    {"uld_free", c2_uld_free_128, 128, 1},
    {"uld_use", c2_uld_use_32, 32, 2},
    {"uld_use", c2_uld_use_128, 128, 2},
    {"usw", c2_usw_32, 32, 1},
    {"usw", c2_usw_128, 128, 1},
    {"usd", c2_usd_32, 32, 1},
    {"usd", c2_usd_128, 128, 1},
    {"usw_usw", c2_usw_usw_32, 32, 2},
    {"usw_usw", c2_usw_usw_128, 128, 2},
    {"usw_n0_ulw", c2_usw_n0_ulw_32, 32, 2},
    {"usw_n0_ulw", c2_usw_n0_ulw_128, 128, 2},
    {"usw_n1_ulw", c2_usw_n1_ulw_32, 32, 3},
    {"usw_n1_ulw", c2_usw_n1_ulw_128, 128, 3},
    {"usw_n2_ulw", c2_usw_n2_ulw_32, 32, 4},
    {"usw_n2_ulw", c2_usw_n2_ulw_128, 128, 4},
    {"usw_n4_ulw", c2_usw_n4_ulw_32, 32, 6},
    {"usw_n4_ulw", c2_usw_n4_ulw_128, 128, 6},
    {"usw_n8_ulw", c2_usw_n8_ulw_32, 32, 10},
    {"usw_n8_ulw", c2_usw_n8_ulw_128, 128, 10},
    {"ulw_n0_usw", c2_ulw_n0_usw_32, 32, 2},
    {"ulw_n0_usw", c2_ulw_n0_usw_128, 128, 2},
    {"ulw_n1_usw", c2_ulw_n1_usw_32, 32, 3},
    {"ulw_n1_usw", c2_ulw_n1_usw_128, 128, 3},
    {"ulw_n2_usw", c2_ulw_n2_usw_32, 32, 4},
    {"ulw_n2_usw", c2_ulw_n2_usw_128, 128, 4},
    {"ulw_n4_usw", c2_ulw_n4_usw_32, 32, 6},
    {"ulw_n4_usw", c2_ulw_n4_usw_128, 128, 6},
    {"ulw_n8_usw", c2_ulw_n8_usw_32, 32, 10},
    {"ulw_n8_usw", c2_ulw_n8_usw_128, 128, 10},
    {"ulw_usw_data", c2_ulw_usw_data_32, 32, 2},
    {"ulw_usw_data", c2_ulw_usw_data_128, 128, 2},
    {"uld_usw_usw", c2_uld_usw_usw_32, 32, 4},
    {"uld_usw_usw", c2_uld_usw_usw_128, 128, 4},
    {"uld_usd", c2_uld_usd_32, 32, 2},
    {"uld_usd", c2_uld_usd_128, 128, 2},
    {"ulw_dmem_sw", c2_ulw_dmem_sw_32, 32, 2},
    {"ulw_dmem_sw", c2_ulw_dmem_sw_128, 128, 2},
    {"uld_dmem_sw_sw", c2_uld_dmem_sw_sw_32, 32, 4},
    {"uld_dmem_sw_sw", c2_uld_dmem_sw_sw_128, 128, 4},
    {"dmem_lw", c2_dmem_lw_32, 32, 1},
    {"dmem_lw", c2_dmem_lw_128, 128, 1},
    {"dmem_lw_use", c2_dmem_lw_use_32, 32, 2},
    {"dmem_lw_use", c2_dmem_lw_use_128, 128, 2},
    {"dmem_sw", c2_dmem_sw_32, 32, 1},
    {"dmem_sw", c2_dmem_sw_128, 128, 1},
    {"dmem_sw_sw", c2_dmem_sw_sw_32, 32, 2},
    {"dmem_sw_sw", c2_dmem_sw_sw_128, 128, 2},
    {"dmem_sw_lw", c2_dmem_sw_lw_32, 32, 2},
    {"dmem_sw_lw", c2_dmem_sw_lw_128, 128, 2},
    {"mfc0_same", c2_mfc0_same_32, 32, 1},
    {"mfc0_same", c2_mfc0_same_128, 128, 1},
    {"mfc0_alt", c2_mfc0_alt_32, 32, 2},
    {"mfc0_alt", c2_mfc0_alt_128, 128, 2},
    {"mfc0_count", c2_mfc0_count_32, 32, 1},
    {"mfc0_count", c2_mfc0_count_128, 128, 1},
    {"mfc0_nop", c2_mfc0_nop_32, 32, 2},
    {"mfc0_nop", c2_mfc0_nop_128, 128, 2},
    {"mfc0_use", c2_mfc0_use_32, 32, 2},
    {"mfc0_use", c2_mfc0_use_128, 128, 2},
    {"mfc0_nop_use", c2_mfc0_nop_use_32, 32, 3},
    {"mfc0_nop_use", c2_mfc0_nop_use_128, 128, 3},
    {"dmfc0_epc", c2_dmfc0_epc_32, 32, 1},
    {"dmfc0_epc", c2_dmfc0_epc_128, 128, 1},
    {"mtc0_status", c2_mtc0_status_32, 32, 1},
    {"mtc0_status", c2_mtc0_status_128, 128, 1},
    {"mtc0_nop", c2_mtc0_nop_32, 32, 2},
    {"mtc0_nop", c2_mtc0_nop_128, 128, 2},
    {"mtc0_mfc0", c2_mtc0_mfc0_32, 32, 2},
    {"mtc0_mfc0", c2_mtc0_mfc0_128, 128, 2},
    {"mtc0_nop_mfc0", c2_mtc0_nop_mfc0_32, 32, 3},
    {"mtc0_nop_mfc0", c2_mtc0_nop_mfc0_128, 128, 3},
    {"mtc0_epc", c2_mtc0_epc_32, 32, 1},
    {"mtc0_epc", c2_mtc0_epc_128, 128, 1},
    {"beq_taken", c2_beq_taken_32, 32, 2},
    {"beq_taken", c2_beq_taken_128, 128, 2},
    {"beq_not", c2_beq_not_32, 32, 2},
    {"beq_not", c2_beq_not_128, 128, 2},
    {"beql_taken", c2_beql_taken_32, 32, 2},
    {"beql_taken", c2_beql_taken_128, 128, 2},
    {"beql_not", c2_beql_not_32, 32, 2},
    {"beql_not", c2_beql_not_128, 128, 2},
    {"bal", c2_bal_32, 32, 2},
    {"bal", c2_bal_128, 128, 2},
    {"j", c2_j_32, 32, 2},
    {"j", c2_j_128, 128, 2},
    {"jal", c2_jal_32, 32, 2},
    {"jal", c2_jal_128, 128, 2},
    {"la_only", c2_la_only_32, 32, 1},
    {"la_only", c2_la_only_128, 128, 1},
    {"la_jr", c2_la_jr_32, 32, 3},
    {"la_jr", c2_la_jr_128, 128, 3},
    {"la_jalr", c2_la_jalr_32, 32, 3},
    {"la_jalr", c2_la_jalr_128, 128, 3},
    {"beq_taken_skip", c2_beq_taken_skip_32, 32, 4},
    {"beq_taken_skip", c2_beq_taken_skip_128, 128, 4},
    {"mult_only", c2_mult_only_32, 32, 1},
    {"mult_only", c2_mult_only_128, 128, 1},
    {"mult_mflo", c2_mult_mflo_32, 32, 2},
    {"mult_mflo", c2_mult_mflo_128, 128, 2},
    {"mult_n2_mflo", c2_mult_n2_mflo_32, 32, 4},
    {"mult_n2_mflo", c2_mult_n2_mflo_128, 128, 4},
    {"multu_only", c2_multu_only_32, 32, 1},
    {"multu_only", c2_multu_only_128, 128, 1},
    {"multu_mflo", c2_multu_mflo_32, 32, 2},
    {"multu_mflo", c2_multu_mflo_128, 128, 2},
    {"multu_n2_mflo", c2_multu_n2_mflo_32, 32, 4},
    {"multu_n2_mflo", c2_multu_n2_mflo_128, 128, 4},
    {"dmult_only", c2_dmult_only_32, 32, 1},
    {"dmult_only", c2_dmult_only_128, 128, 1},
    {"dmult_mflo", c2_dmult_mflo_32, 32, 2},
    {"dmult_mflo", c2_dmult_mflo_128, 128, 2},
    {"dmult_n2_mflo", c2_dmult_n2_mflo_32, 32, 4},
    {"dmult_n2_mflo", c2_dmult_n2_mflo_128, 128, 4},
    {"dmultu_only", c2_dmultu_only_32, 32, 1},
    {"dmultu_only", c2_dmultu_only_128, 128, 1},
    {"dmultu_mflo", c2_dmultu_mflo_32, 32, 2},
    {"dmultu_mflo", c2_dmultu_mflo_128, 128, 2},
    {"dmultu_n2_mflo", c2_dmultu_n2_mflo_32, 32, 4},
    {"dmultu_n2_mflo", c2_dmultu_n2_mflo_128, 128, 4},
    {"div_only", c2_div_only_32, 32, 1},
    {"div_only", c2_div_only_128, 128, 1},
    {"div_mflo", c2_div_mflo_32, 32, 2},
    {"div_mflo", c2_div_mflo_128, 128, 2},
    {"div_n2_mflo", c2_div_n2_mflo_32, 32, 4},
    {"div_n2_mflo", c2_div_n2_mflo_128, 128, 4},
    {"divu_only", c2_divu_only_32, 32, 1},
    {"divu_only", c2_divu_only_128, 128, 1},
    {"divu_mflo", c2_divu_mflo_32, 32, 2},
    {"divu_mflo", c2_divu_mflo_128, 128, 2},
    {"divu_n2_mflo", c2_divu_n2_mflo_32, 32, 4},
    {"divu_n2_mflo", c2_divu_n2_mflo_128, 128, 4},
    {"ddiv_only", c2_ddiv_only_32, 32, 1},
    {"ddiv_only", c2_ddiv_only_128, 128, 1},
    {"ddiv_mflo", c2_ddiv_mflo_32, 32, 2},
    {"ddiv_mflo", c2_ddiv_mflo_128, 128, 2},
    {"ddiv_n2_mflo", c2_ddiv_n2_mflo_32, 32, 4},
    {"ddiv_n2_mflo", c2_ddiv_n2_mflo_128, 128, 4},
    {"ddivu_only", c2_ddivu_only_32, 32, 1},
    {"ddivu_only", c2_ddivu_only_128, 128, 1},
    {"ddivu_mflo", c2_ddivu_mflo_32, 32, 2},
    {"ddivu_mflo", c2_ddivu_mflo_128, 128, 2},
    {"ddivu_n2_mflo", c2_ddivu_n2_mflo_32, 32, 4},
    {"ddivu_n2_mflo", c2_ddivu_n2_mflo_128, 128, 4},
    {"mult_n8_mflo", c2_mult_n8_mflo_32, 32, 10},
    {"mult_n8_mflo", c2_mult_n8_mflo_128, 128, 10},
    {"mflo_only", c2_mflo_only_32, 32, 1},
    {"mflo_only", c2_mflo_only_128, 128, 1},
    {"mthi", c2_mthi_32, 32, 1},
    {"mthi", c2_mthi_128, 128, 1},
    {"dsll", c2_dsll_32, 32, 1},
    {"dsll", c2_dsll_128, 128, 1},
    {"dsllv", c2_dsllv_32, 32, 1},
    {"dsllv", c2_dsllv_128, 128, 1},
    {"daddu", c2_daddu_32, 32, 1},
    {"daddu", c2_daddu_128, 128, 1},
    {"adds_free", c2_adds_free_32, 32, 1},
    {"adds_free", c2_adds_free_128, 128, 1},
    {"adds_use", c2_adds_use_32, 32, 2},
    {"adds_use", c2_adds_use_128, 128, 2},
    {"adds_dep", c2_adds_dep_32, 32, 1},
    {"adds_dep", c2_adds_dep_128, 128, 1},
    {"subs_free", c2_subs_free_32, 32, 1},
    {"subs_free", c2_subs_free_128, 128, 1},
    {"subs_use", c2_subs_use_32, 32, 2},
    {"subs_use", c2_subs_use_128, 128, 2},
    {"subs_dep", c2_subs_dep_32, 32, 1},
    {"subs_dep", c2_subs_dep_128, 128, 1},
    {"muls_free", c2_muls_free_32, 32, 1},
    {"muls_free", c2_muls_free_128, 128, 1},
    {"muls_use", c2_muls_use_32, 32, 2},
    {"muls_use", c2_muls_use_128, 128, 2},
    {"muls_dep", c2_muls_dep_32, 32, 1},
    {"muls_dep", c2_muls_dep_128, 128, 1},
    {"divs_free", c2_divs_free_32, 32, 1},
    {"divs_free", c2_divs_free_128, 128, 1},
    {"divs_use", c2_divs_use_32, 32, 2},
    {"divs_use", c2_divs_use_128, 128, 2},
    {"divs_dep", c2_divs_dep_32, 32, 1},
    {"divs_dep", c2_divs_dep_128, 128, 1},
    {"addd_free", c2_addd_free_32, 32, 1},
    {"addd_free", c2_addd_free_128, 128, 1},
    {"addd_use", c2_addd_use_32, 32, 2},
    {"addd_use", c2_addd_use_128, 128, 2},
    {"addd_dep", c2_addd_dep_32, 32, 1},
    {"addd_dep", c2_addd_dep_128, 128, 1},
    {"subd_free", c2_subd_free_32, 32, 1},
    {"subd_free", c2_subd_free_128, 128, 1},
    {"subd_use", c2_subd_use_32, 32, 2},
    {"subd_use", c2_subd_use_128, 128, 2},
    {"subd_dep", c2_subd_dep_32, 32, 1},
    {"subd_dep", c2_subd_dep_128, 128, 1},
    {"muld_free", c2_muld_free_32, 32, 1},
    {"muld_free", c2_muld_free_128, 128, 1},
    {"muld_use", c2_muld_use_32, 32, 2},
    {"muld_use", c2_muld_use_128, 128, 2},
    {"muld_dep", c2_muld_dep_32, 32, 1},
    {"muld_dep", c2_muld_dep_128, 128, 1},
    {"divd_free", c2_divd_free_32, 32, 1},
    {"divd_free", c2_divd_free_128, 128, 1},
    {"divd_use", c2_divd_use_32, 32, 2},
    {"divd_use", c2_divd_use_128, 128, 2},
    {"divd_dep", c2_divd_dep_32, 32, 1},
    {"divd_dep", c2_divd_dep_128, 128, 1},
    {"sqrts_free", c2_sqrts_free_32, 32, 1},
    {"sqrts_free", c2_sqrts_free_128, 128, 1},
    {"sqrts_use", c2_sqrts_use_32, 32, 2},
    {"sqrts_use", c2_sqrts_use_128, 128, 2},
    {"abss_free", c2_abss_free_32, 32, 1},
    {"abss_free", c2_abss_free_128, 128, 1},
    {"abss_use", c2_abss_use_32, 32, 2},
    {"abss_use", c2_abss_use_128, 128, 2},
    {"negs_free", c2_negs_free_32, 32, 1},
    {"negs_free", c2_negs_free_128, 128, 1},
    {"negs_use", c2_negs_use_32, 32, 2},
    {"negs_use", c2_negs_use_128, 128, 2},
    {"movs_free", c2_movs_free_32, 32, 1},
    {"movs_free", c2_movs_free_128, 128, 1},
    {"movs_use", c2_movs_use_32, 32, 2},
    {"movs_use", c2_movs_use_128, 128, 2},
    {"cvtds_free", c2_cvtds_free_32, 32, 1},
    {"cvtds_free", c2_cvtds_free_128, 128, 1},
    {"cvtds_use", c2_cvtds_use_32, 32, 2},
    {"cvtds_use", c2_cvtds_use_128, 128, 2},
    {"cvtws_free", c2_cvtws_free_32, 32, 1},
    {"cvtws_free", c2_cvtws_free_128, 128, 1},
    {"cvtws_use", c2_cvtws_use_32, 32, 2},
    {"cvtws_use", c2_cvtws_use_128, 128, 2},
    {"truncws_free", c2_truncws_free_32, 32, 1},
    {"truncws_free", c2_truncws_free_128, 128, 1},
    {"truncws_use", c2_truncws_use_32, 32, 2},
    {"truncws_use", c2_truncws_use_128, 128, 2},
    {"roundws_free", c2_roundws_free_32, 32, 1},
    {"roundws_free", c2_roundws_free_128, 128, 1},
    {"roundws_use", c2_roundws_use_32, 32, 2},
    {"roundws_use", c2_roundws_use_128, 128, 2},
    {"ceilws_free", c2_ceilws_free_32, 32, 1},
    {"ceilws_free", c2_ceilws_free_128, 128, 1},
    {"ceilws_use", c2_ceilws_use_32, 32, 2},
    {"ceilws_use", c2_ceilws_use_128, 128, 2},
    {"floorws_free", c2_floorws_free_32, 32, 1},
    {"floorws_free", c2_floorws_free_128, 128, 1},
    {"floorws_use", c2_floorws_use_32, 32, 2},
    {"floorws_use", c2_floorws_use_128, 128, 2},
    {"cvtls_free", c2_cvtls_free_32, 32, 1},
    {"cvtls_free", c2_cvtls_free_128, 128, 1},
    {"cvtls_use", c2_cvtls_use_32, 32, 2},
    {"cvtls_use", c2_cvtls_use_128, 128, 2},
    {"truncls_free", c2_truncls_free_32, 32, 1},
    {"truncls_free", c2_truncls_free_128, 128, 1},
    {"truncls_use", c2_truncls_use_32, 32, 2},
    {"truncls_use", c2_truncls_use_128, 128, 2},
    {"sqrtd_free", c2_sqrtd_free_32, 32, 1},
    {"sqrtd_free", c2_sqrtd_free_128, 128, 1},
    {"sqrtd_use", c2_sqrtd_use_32, 32, 2},
    {"sqrtd_use", c2_sqrtd_use_128, 128, 2},
    {"absd_free", c2_absd_free_32, 32, 1},
    {"absd_free", c2_absd_free_128, 128, 1},
    {"absd_use", c2_absd_use_32, 32, 2},
    {"absd_use", c2_absd_use_128, 128, 2},
    {"negd_free", c2_negd_free_32, 32, 1},
    {"negd_free", c2_negd_free_128, 128, 1},
    {"negd_use", c2_negd_use_32, 32, 2},
    {"negd_use", c2_negd_use_128, 128, 2},
    {"movd_free", c2_movd_free_32, 32, 1},
    {"movd_free", c2_movd_free_128, 128, 1},
    {"movd_use", c2_movd_use_32, 32, 2},
    {"movd_use", c2_movd_use_128, 128, 2},
    {"cvtsd_free", c2_cvtsd_free_32, 32, 1},
    {"cvtsd_free", c2_cvtsd_free_128, 128, 1},
    {"cvtsd_use", c2_cvtsd_use_32, 32, 2},
    {"cvtsd_use", c2_cvtsd_use_128, 128, 2},
    {"cvtwd_free", c2_cvtwd_free_32, 32, 1},
    {"cvtwd_free", c2_cvtwd_free_128, 128, 1},
    {"cvtwd_use", c2_cvtwd_use_32, 32, 2},
    {"cvtwd_use", c2_cvtwd_use_128, 128, 2},
    {"truncwd_free", c2_truncwd_free_32, 32, 1},
    {"truncwd_free", c2_truncwd_free_128, 128, 1},
    {"truncwd_use", c2_truncwd_use_32, 32, 2},
    {"truncwd_use", c2_truncwd_use_128, 128, 2},
    {"cvtld_free", c2_cvtld_free_32, 32, 1},
    {"cvtld_free", c2_cvtld_free_128, 128, 1},
    {"cvtld_use", c2_cvtld_use_32, 32, 2},
    {"cvtld_use", c2_cvtld_use_128, 128, 2},
    {"truncld_free", c2_truncld_free_32, 32, 1},
    {"truncld_free", c2_truncld_free_128, 128, 1},
    {"truncld_use", c2_truncld_use_32, 32, 2},
    {"truncld_use", c2_truncld_use_128, 128, 2},
    {"cvtsw_free", c2_cvtsw_free_32, 32, 1},
    {"cvtsw_free", c2_cvtsw_free_128, 128, 1},
    {"cvtsw_use", c2_cvtsw_use_32, 32, 2},
    {"cvtsw_use", c2_cvtsw_use_128, 128, 2},
    {"cvtdw_free", c2_cvtdw_free_32, 32, 1},
    {"cvtdw_free", c2_cvtdw_free_128, 128, 1},
    {"cvtdw_use", c2_cvtdw_use_32, 32, 2},
    {"cvtdw_use", c2_cvtdw_use_128, 128, 2},
    {"cvtsl_free", c2_cvtsl_free_32, 32, 1},
    {"cvtsl_free", c2_cvtsl_free_128, 128, 1},
    {"cvtsl_use", c2_cvtsl_use_32, 32, 2},
    {"cvtsl_use", c2_cvtsl_use_128, 128, 2},
    {"cvtdl_free", c2_cvtdl_free_32, 32, 1},
    {"cvtdl_free", c2_cvtdl_free_128, 128, 1},
    {"cvtdl_use", c2_cvtdl_use_32, 32, 2},
    {"cvtdl_use", c2_cvtdl_use_128, 128, 2},
    {"adds_mfc1", c2_adds_mfc1_32, 32, 2},
    {"adds_mfc1", c2_adds_mfc1_128, 128, 2},
    {"adds_swc1", c2_adds_swc1_32, 32, 2},
    {"adds_swc1", c2_adds_swc1_128, 128, 2},
    {"adds_nop_use", c2_adds_nop_use_32, 32, 3},
    {"adds_nop_use", c2_adds_nop_use_128, 128, 3},
    {"muls_adds_ind", c2_muls_adds_ind_32, 32, 2},
    {"muls_adds_ind", c2_muls_adds_ind_128, 128, 2},
    {"muls_adds_dep", c2_muls_adds_dep_32, 32, 2},
    {"muls_adds_dep", c2_muls_adds_dep_128, 128, 2},
    {"c_eq_s", c2_c_eq_s_32, 32, 1},
    {"c_eq_s", c2_c_eq_s_128, 128, 1},
    {"c_eq_s_nop_bc1t", c2_c_eq_s_nop_bc1t_32, 32, 4},
    {"c_eq_s_nop_bc1t", c2_c_eq_s_nop_bc1t_128, 128, 4},
    {"c_eq_s_nop_bc1f", c2_c_eq_s_nop_bc1f_32, 32, 4},
    {"c_eq_s_nop_bc1f", c2_c_eq_s_nop_bc1f_128, 128, 4},
    {"c_eq_d", c2_c_eq_d_32, 32, 1},
    {"c_eq_d", c2_c_eq_d_128, 128, 1},
    {"mtc1_free", c2_mtc1_free_32, 32, 1},
    {"mtc1_free", c2_mtc1_free_128, 128, 1},
    {"mtc1_use", c2_mtc1_use_32, 32, 2},
    {"mtc1_use", c2_mtc1_use_128, 128, 2},
    {"mtc1_cvt", c2_mtc1_cvt_32, 32, 2},
    {"mtc1_cvt", c2_mtc1_cvt_128, 128, 2},
    {"dmtc1_free", c2_dmtc1_free_32, 32, 1},
    {"dmtc1_free", c2_dmtc1_free_128, 128, 1},
    {"mfc1_free", c2_mfc1_free_32, 32, 1},
    {"mfc1_free", c2_mfc1_free_128, 128, 1},
    {"mfc1_use", c2_mfc1_use_32, 32, 2},
    {"mfc1_use", c2_mfc1_use_128, 128, 2},
    {"dmfc1_free", c2_dmfc1_free_32, 32, 1},
    {"dmfc1_free", c2_dmfc1_free_128, 128, 1},
    {"cfc1", c2_cfc1_32, 32, 1},
    {"cfc1", c2_cfc1_128, 128, 1},
    {"cfc1_use", c2_cfc1_use_32, 32, 2},
    {"cfc1_use", c2_cfc1_use_128, 128, 2},
    {"ctc1", c2_ctc1_32, 32, 1},
    {"ctc1", c2_ctc1_128, 128, 1},
};
