/*
 * Copyright (c) 2019 Linaro
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * Target-specific opcodes for host vector expansion.  These will be
 * emitted by tcg_expand_vec_op.  For those familiar with GCC internals,
 * consider these to be UNSPEC with names.
 */

DEF(x86_shufps_vec, 1, 2, 1, TCG_OPF_VECTOR)
DEF(x86_pshufd_vec, 1, 1, 1, TCG_OPF_VECTOR)
DEF(x86_pshuflw_vec, 1, 1, 1, TCG_OPF_VECTOR)
DEF(x86_pshufhw_vec, 1, 1, 1, TCG_OPF_VECTOR)
DEF(x86_blend_vec, 1, 2, 1, TCG_OPF_VECTOR)
DEF(x86_packss_vec, 1, 2, 0, TCG_OPF_VECTOR)
DEF(x86_packus_vec, 1, 2, 0, TCG_OPF_VECTOR)
DEF(x86_psrldq_vec, 1, 1, 1, TCG_OPF_VECTOR)
DEF(x86_vperm2i128_vec, 1, 2, 1, TCG_OPF_VECTOR)
DEF(x86_punpckl_vec, 1, 2, 0, TCG_OPF_VECTOR)
DEF(x86_punpckh_vec, 1, 2, 0, TCG_OPF_VECTOR)
DEF(x86_vpshldi_vec, 1, 2, 1, TCG_OPF_VECTOR)
DEF(x86_vpshldv_vec, 1, 3, 0, TCG_OPF_VECTOR)
DEF(x86_vpshrdv_vec, 1, 3, 0, TCG_OPF_VECTOR)
DEF(x86_vgf2p8affineqb_vec, 1, 2, 1, TCG_OPF_VECTOR)
DEF(x86_fnstsw, 1, 0, 0, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_m32, 0, 1, 1, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_m64, 0, 1, 1, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_reg, 0, 0, 2, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_op0, 0, 0, 1, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_to_i32, 1, 0, 1, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_to_i64, 1, 0, 1, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_fcomi, 1, 0, 2, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_try_fsts, 2, 0, 0, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_try_fstl, 2, 0, 0, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_enter, 1, 0, 3, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_flush, 0, 0, 1, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_reg, 0, 0, 2, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_reg_pop, 1, 0, 2, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_m32, 1, 1, 3, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_m64, 1, 1, 3, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_sync_meta, 1, 0, 2, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_try_fsts, 2, 0, 3, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_try_fstl, 2, 0, 3, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hx87_live_fst_commit, 0, 1, 1, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
DEF(x86_hsse_try, 1, 0, 2, TCG_OPF_INT | TCG_OPF_SIDE_EFFECTS)
