; D1's extent, the write hull and W(P) (docs/format.md sections 5 and 6).
;
; D1 sorts DST's (stride, count) pairs, at most five with (inner, e), and asks that the smallest stride
; is 1 and that each next one is the previous stride times its count. A shorter list is the same chain
; with counts of 1 at its end. The extent is then the largest stride times its count.
(set-logic QF_NIA)
(declare-const c1 Int) (declare-const s1 Int)
(declare-const c2 Int) (declare-const s2 Int)
(declare-const c3 Int) (declare-const s3 Int)
(declare-const c4 Int) (declare-const s4 Int)
(declare-const c5 Int) (declare-const s5 Int)
(define-fun span () Int
  (+ (* (- c1 1) s1) (* (- c2 1) s2) (* (- c3 1) s3) (* (- c4 1) s4) (* (- c5 1) s5)))
(define-fun extent () Int (* s5 c5))

(assert (and (<= 1 c1) (<= 1 c2) (<= 1 c3) (<= 1 c4) (<= 1 c5)))
(assert (= s1 1))
(assert (= s2 (* s1 c1)))
(assert (= s3 (* s2 c2)))
(assert (= s4 (* s3 c3)))

; Control: the premises can be met by a chain of five loops.
; expect: sat
(push)
(assert (= s5 (* s4 c4)))
(assert (and (< 1 c1) (< 1 c2) (< 1 c3) (< 1 c4) (< 1 c5)))
(check-sat)
(pop)

; The last address of the tiling is off + extent - 1. So the hull [off, max corner] that I1 and F1 call
; written is exactly the range [off, off + extent) that D1 says the op fills.
; expect: unsat
(push)
(assert (= s5 (* s4 c4)))
(assert (distinct span (- extent 1)))
(check-sat)
(pop)

; The extent is also the number of (invocation, element) pairs, so if they cover the range, each element
; is written once. That they cover it is not proven here: load_geometry_matches_the_addresses
; (core_tests/test_load.c) tries every small op.
; expect: unsat
(push)
(assert (= s5 (* s4 c4)))
(assert (distinct extent (* c1 c2 c3 c4 c5)))
(check-sat)
(pop)

; Control: with one link of the chain missing, the two differ.
; expect: sat
(push)
(assert (distinct span (- extent 1)))
(check-sat)
(pop)
(reset)

; W1's terms. O3 puts the last address below the target's length, so the extent, which D1 makes the
; number of elements the op writes (count * e), is at most 2^28. An op's element-steps are count * e, or
; count * r^2 for a GENERIC DFT (e = r): at most 64 times that, 2^34.
(set-logic QF_NIA)
(define-fun MAXN () Int 268435456)   ; = FCP_MAX_N
(define-fun ELEMS () Int 64)         ; = FCP_MAX_RADIX
(define-fun WORK () Int 17179869184) ; = FCP_MAX_WORK
(declare-const count Int)
(declare-const r Int)
(declare-const off Int)
(declare-const len Int)
(assert (and (<= 1 count) (<= 1 r) (<= r ELEMS) (<= 0 off) (<= len MAXN)))
; Control: O1's caps alone do not bound an op's work. Four counts of up to 2^28 pass 2^64.
; expect: sat
(push)
(assert (and (<= count (* MAXN MAXN MAXN MAXN)) (> (* count r r) 18446744073709551616)))
(check-sat)
(pop)

; D1 and O3 do.
(assert (< (+ off (- (* count r) 1)) len))
; expect: unsat
(push)
(assert (> (* count r r) WORK))
(check-sat)
(pop)

; Control: 2^34 is reached by one op, so the bound is exact.
; expect: sat
(push)
(assert (= (* count r r) WORK))
(check-sat)
(pop)
