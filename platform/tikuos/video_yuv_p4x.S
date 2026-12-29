/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_yuv_p4x.S - Planar 4:2:0 video to RGB565 on the P4's vector unit
 *
 * In 1/64, limited range, with U and V less 128 and 1200 = 75 * 16:
 * R = 75 Y + 102 V - 1200, G = 75 Y - 25 U - 52 V - 1200,
 * B = 75 Y + 129 U - 1200. video_p4x.c declares the two rows.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

    .option arch, +xespv
    .section .rodata
    .balign 16
chroma_k:
    .rept 8
    .half 128
    .endr
    .rept 8
    .half 102
    .endr
    .rept 8
    .half 25
    .endr
    .rept 8
    .half 52
    .endr
    .rept 8
    .half 129
    .endr
    .rept 8
    .half 1200
    .endr
luma_k:
    .rept 8
    .half 75
    .endr
    .rept 8
    .half 4
    .endr
    .rept 8
    .half 0xf800
    .endr
    .rept 8
    .half 0x07e0
    .endr
    .rept 8
    .half 16383
    .endr

    .text
/* void surface_yuv_chroma(const uint8_t *u, const uint8_t *v, int16_t *out, unsigned n8)
 * out: per 8 chroma samples 16 lanes of R, 16 of G, 16 of B terms (96 bytes). */
    .global surface_yuv_chroma
    .balign 16
surface_yuv_chroma:
    la t0, chroma_k
    li a5, 0
    esp.movx.w.sar a5
    esp.zero.q q6
1:  mv a4, t0
    esp.vld.l.64.ip q0, a0, 8
    esp.vld.l.64.ip q1, a1, 8
    esp.zero.q q6
    esp.vzip.8 q0, q6
    esp.zero.q q6
    esp.vzip.8 q1, q6
    esp.vld.128.ip q7, a4, 16           /* 128 */
    esp.vsub.s16 q0, q0, q7
    esp.vsub.s16 q1, q1, q7
    esp.vld.128.ip q7, a4, 16           /* 102 */
    esp.vmul.s16 q2, q1, q7
    esp.vld.128.ip q7, a4, 16           /* 25 */
    esp.vmul.s16 q3, q0, q7
    esp.vld.128.ip q7, a4, 16           /* 52 */
    esp.vmul.s16 q4, q1, q7
    esp.vadd.s16 q3, q3, q4
    esp.vld.128.ip q7, a4, 16           /* 129 */
    esp.vmul.s16 q4, q0, q7
    esp.vld.128.ip q7, a4, 16           /* 1200 */
    esp.vsub.s16 q2, q2, q7
    esp.vadd.s16 q3, q3, q7
    esp.zero.q q6
    esp.vsub.s16 q3, q6, q3
    esp.vsub.s16 q4, q4, q7
    esp.orq q5, q2, q2
    esp.vzip.16 q2, q5
    esp.vst.128.ip q2, a2, 16
    esp.vst.128.ip q5, a2, 16
    esp.orq q5, q3, q3
    esp.vzip.16 q3, q5
    esp.vst.128.ip q3, a2, 16
    esp.vst.128.ip q5, a2, 16
    esp.orq q5, q4, q4
    esp.vzip.16 q4, q5
    esp.vst.128.ip q4, a2, 16
    esp.vst.128.ip q5, a2, 16
    addi a3, a3, -1
    bnez a3, 1b
    ret

/* void surface_yuv_luma(const uint8_t *y, const int16_t *chroma, uint16_t *out, unsigned n16) */
    .global surface_yuv_luma
    .balign 16
surface_yuv_luma:
    la t0, luma_k
    li a5, 0
    li t3, 5
    li t4, 11
.macro half yreg
    mv a4, t0
    esp.movx.w.sar a5
    esp.vld.128.ip q5, a4, 16           /* 75 */
    esp.vmul.s16 \yreg, \yreg, q5
    esp.vld.128.ip q2, a1, 32
    esp.vld.128.ip q3, a1, 32
    esp.vld.128.ip q4, a1, -48
    esp.vld.128.ip q7, a4, 16           /* 4 */
    esp.vadd.s16 q2, q2, \yreg
    esp.vadd.s16 q3, q3, \yreg
    esp.vadd.s16 q4, q4, \yreg
    esp.vmax.s16 q2, q2, q6
    esp.vmax.s16 q3, q3, q6
    esp.vmax.s16 q4, q4, q6
    addi t5, t0, 64
    esp.vld.128.ip q5, t5, 0            /* 16383 */
    esp.vmin.s16 q2, q2, q5
    esp.vmin.s16 q3, q3, q5
    esp.vmin.s16 q4, q4, q5
    esp.vmul.u16 q2, q2, q7
    esp.movx.w.sar t3
    esp.vmul.u16 q3, q3, q7
    esp.movx.w.sar t4
    esp.vmul.u16 q4, q4, q7
    esp.vld.128.ip q5, a4, 16           /* f800 */
    esp.andq q2, q2, q5
    esp.vld.128.ip q5, a4, 16           /* 07e0 */
    esp.andq q3, q3, q5
    esp.orq q2, q2, q3
    esp.orq q2, q2, q4
    esp.vst.128.ip q2, a2, 16
.endm
1:  esp.vld.128.ip q0, a0, 16
    esp.zero.q q1
    esp.zero.q q6
    esp.vzip.8 q0, q1
    half q0
    half q1
    addi a1, a1, 64
    addi a3, a3, -1
    bnez a3, 1b
    ret
