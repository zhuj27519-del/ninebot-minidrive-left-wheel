/* Entry points for the Min_Driv V1.B four-mode image, SHA-256 3c381312... .
 * The build verifies the original instructions at all patched addresses. */
.syntax unified
.cpu cortex-m3
.thumb
.section .text.left_hooks,"ax",%progbits
.balign 4

.equ GUARD_BASE,  0x2000bf00
.equ PERMIT,      GUARD_BASE + 4
.equ RCC_APB2ENR, 0x40021018
.equ TIM1_BDTR,   0x40012c44
.equ TIM8_BDTR,   0x40013444
.equ MOE,         0x8000

/* r0 holds RCC_APB2ENR. Preserve it across both invocations. */
.macro clear_moe_if_clocked clock_mask, bdtr
    tst.w r0, #\clock_mask
    beq 1f
    ldr r1, =\bdtr
    ldr r2, [r1]
    bic.w r2, r2, #MOE
    str r2, [r1]
1:
.endm

.global left_boot
.type left_boot,%function
.thumb_func
left_boot:
    ldr r0, =GUARD_BASE
    msr msp, r0
    bl left_reset_guard
    ldr.w pc, =0x08009ca1
.size left_boot, .-left_boot

.global left_adc_remap
.type left_adc_remap,%function
.thumb_func
left_adc_remap:
    /* AFIO_MAPR.SWJ_CFG can read back unpredictably. Select SWD explicitly
     * while enabling the ADC1 regular trigger remap to TIM8_TRGO. */
    bic.w r3, r3, #0x07000000
    orr.w r3, r3, #0x02000000
    orr.w r3, r3, #0x00040000
    ldr.w pc, =0x08005b83
.size left_adc_remap, .-left_adc_remap

.global left_dma_irq
.type left_dma_irq,%function
.thumb_func
left_dma_irq:
    /* The original ISR owns exception return. Preserve its incoming context,
     * including LR=EXC_RETURN, and keep 8-byte alignment across the C call. */
    push.w {r0-r5, r12, lr}
    mrs r4, APSR
    ldr r0, =RCC_APB2ENR
    ldr r0, [r0]
    clear_moe_if_clocked 0x2000, TIM8_BDTR
    bl left_sample_guard
    msr APSR_nzcvq, r4
    pop.w {r0-r5, r12, lr}
    ldr.w pc, =0x08004601
.size left_dma_irq, .-left_dma_irq

.global left_limit_command
.type left_limit_command,%function
.thumb_func
left_limit_command:
    /* The original DMA ISR has a 48-byte stack frame here. Preserve the
     * model's complete return context while conditioning its three outputs. */
    push.w {r0-r5, r12, lr}
    mrs r4, APSR
    ldr r0, =0x200009b4
    bl left_limit_model
    msr APSR_nzcvq, r4
    pop.w {r0-r5, r12, lr}
    /* Replay 0x0800498a and 0x0800498c. 0x08004a10 holds this RAM address. */
    ldr r3, =0x200009b4
    ldrsh.w r1, [r3]
    ldr.w pc, =0x08004991
.size left_limit_command, .-left_limit_command

.global left_request
.type left_request,%function
.thumb_func
left_request:
    /* Original ORR.W preserved APSR. SUB.W without S and CBNZ do too. The
     * displaced branch ended at the original STR r2,[r3,#68] in TIM1. */
    push {r0}
    ldr r0, =PERMIT
    ldr r0, [r0]
    sub.w r0, r0, #1
    cbnz r0, .Lreject
    orr.w r2, r2, #MOE
    b .Lresume
.Lreject:
    bic.w r2, r2, #MOE
.Lresume:
    pop {r0}
    ldr.w pc, =0x08004795
.size left_request, .-left_request

.global left_special_stop
.type left_special_stop,%function
.thumb_func
left_special_stop:
    /* Replaces the full routine that would drive all twelve pads as GPIO.
     * Serialize disarm and its C-side latch against the DMA interrupt. */
    push {r4, lr}
    mrs r4, PRIMASK
    cpsid i
    ldr r1, =PERMIT
    movs r0, #0
    str r0, [r1]
    ldr r0, =RCC_APB2ENR
    ldr r0, [r0]
    clear_moe_if_clocked 0x0800, TIM1_BDTR
    clear_moe_if_clocked 0x2000, TIM8_BDTR
    dsb
    bl left_special_guard
    msr PRIMASK, r4
    pop {r4, pc}
.size left_special_stop, .-left_special_stop

.global left_exception
.type left_exception,%function
.thumb_func
left_exception:
    /* A damaged stack must not prevent power-stage shutdown. */
    cpsid i
    ldr r1, =PERMIT
    movs r0, #0
    str r0, [r1]
    ldr r0, =RCC_APB2ENR
    ldr r0, [r0]
    clear_moe_if_clocked 0x0800, TIM1_BDTR
    clear_moe_if_clocked 0x2000, TIM8_BDTR
    dsb
.Lhalt:
    b .Lhalt
.size left_exception, .-left_exception

.ltorg
.section .note.GNU-stack,"",%progbits
