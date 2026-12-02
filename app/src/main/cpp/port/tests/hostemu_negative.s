// Neighbours that must NOT be taken for emulated instructions.
fmla v0.4s, v1.4s, v2.4s
fmla v0.2d, v1.2d, v2.2d
mla v0.4s, v1.4s, v2.s[1]
mls v0.4s, v1.4s, v2.s[1]
mul v0.4s, v1.4s, v2.s[1]
fmla v0.4s, v1.4s, v2.s[1]
frintz s0, s1
frintx d0, d1
frintz v0.4s, v1.4s
fcvtzs w1, d2
fadd v0.4s, v1.4s, v2.4s
fmul v0.4s, v1.4s, v2.4s
eor v0.16b, v1.16b, v2.16b
sha256h q0, q1, v2.4s
adds x0, x1, x2
ccmp x0, #3, #4, ne
msr daifset, #2
msr pan, #1
nop
dsb ish
ldapr w0, [x1]
