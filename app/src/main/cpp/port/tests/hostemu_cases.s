// Each instruction the host-emulation module must recognise, as LLVM assembles it.
cfinv
xaflag
axflag
rmif x3, #5, #0xb
setf8 w7
setf16 w9
fjcvtzs w1, d2
fcadd v0.4s, v1.4s, v2.4s, #90
fcadd v0.2d, v1.2d, v2.2d, #270
fcadd v3.8h, v4.8h, v5.8h, #90
fcmla v0.4s, v1.4s, v2.4s, #0
fcmla v0.2d, v1.2d, v2.2d, #180
fcmla v0.4h, v1.4h, v2.4h, #270
fcmla v0.4s, v1.4s, v2.s[1], #90
fcmla v0.8h, v1.8h, v2.h[3], #0
frint32z s0, s1
frint32x d0, d1
frint64z s0, s1
frint64x d0, d1
frint32z v0.4s, v1.4s
frint64x v0.2d, v1.2d
frint32x v0.2s, v1.2s
eor3 v0.16b, v1.16b, v2.16b, v3.16b
bcax v0.16b, v1.16b, v2.16b, v3.16b
rax1 v0.2d, v1.2d, v2.2d
xar v0.2d, v1.2d, v2.2d, #13
sha512h q0, q1, v2.2d
sha512h2 q0, q1, v2.2d
sha512su0 v0.2d, v1.2d
sha512su1 v0.2d, v1.2d, v2.2d
fmlal v0.2s, v1.2h, v2.2h
fmlsl v0.4s, v1.4h, v2.4h
fmlal2 v0.4s, v1.4h, v2.4h
fmlsl2 v0.2s, v1.2h, v2.2h
fmlal v0.4s, v1.4h, v2.h[7]
fmlsl2 v0.2s, v1.2h, v15.h[2]
