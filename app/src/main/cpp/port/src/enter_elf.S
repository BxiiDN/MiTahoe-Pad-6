// MiTahoe Android port: Henge's host/enter.S assembled for ELF.
// Mach-O prefixes C symbols with '_'; ELF does not. SPDX-License-Identifier: GPL-2.0-or-later
#define _hv_chain_thunk hv_chain_thunk
#define _hv_enter hv_enter
#define _hv_exit hv_exit
#define _hv_fp_enter hv_fp_enter
#define _hv_fp_leave hv_fp_leave
#define _hv_helper hv_helper
#define _hv_helper_entry hv_helper_entry
#define _hv_helper_thunk hv_helper_thunk
#define _hv_ijc_resolve hv_ijc_resolve
#define _hv_ijc_thunk hv_ijc_thunk
#define _hv_tlb_refill hv_tlb_refill
#define _hv_xjump_thunk hv_xjump_thunk
#include "../../../../../../third_party/henge/host/enter.S"
// Typed as functions and hidden. Untyped (NOTYPE) global symbols stay preemptible even with
// -Bsymbolic-functions, so calls to them went through the PLT, whose stub overwrites x16/x17 before
// hv_helper_entry saves them: the guest's x16/x17 came back as a GOT address and a code address
// (suites mem, exc via FPCR, lse2 on the Pad 6). Hidden symbols are bound inside libmitahoe.so.
.type hv_enter, %function
.hidden hv_enter
.type hv_exit, %function
.hidden hv_exit
.type hv_helper_entry, %function
.hidden hv_helper_entry
.type hv_helper_thunk, %function
.hidden hv_helper_thunk
.type hv_chain_thunk, %function
.hidden hv_chain_thunk
.type hv_ijc_thunk, %function
.hidden hv_ijc_thunk
.type hv_xjump_thunk, %function
.hidden hv_xjump_thunk
.type hv_fp_enter, %function
.hidden hv_fp_enter
.type hv_fp_leave, %function
.hidden hv_fp_leave
.section .note.GNU-stack,"",%progbits
