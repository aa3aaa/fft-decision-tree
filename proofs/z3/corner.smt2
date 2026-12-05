; O3's lemma: no address of a slot is above its max corner (docs/format.md sections 2.4 and 6).
;
; The address of element j of invocation (i0, i1, i2, i3) is off + sum_d i_d stride_d + j inner, with
; i_d < count_d and j < e. fcp_load compares one number with the target's length: the same sum with
; every i_d = count_d - 1 and j = e - 1 (core/corner.h). These are statements about integers;
; width.smt2 says why the core's 64-bit arithmetic gives the same numbers.
;
; tools/check_proofs.sh runs z3 on this file and compares each answer with the "expect" line above it.
(set-logic QF_NIA)
(declare-const off Int)
(declare-const inner Int)
(declare-const e Int)
(declare-const j Int)
(declare-const c0 Int) (declare-const s0 Int) (declare-const i0 Int)
(declare-const c1 Int) (declare-const s1 Int) (declare-const i1 Int)
(declare-const c2 Int) (declare-const s2 Int) (declare-const i2 Int)
(declare-const c3 Int) (declare-const s3 Int) (declare-const i3 Int)
(define-fun address () Int (+ off (* i0 s0) (* i1 s1) (* i2 s2) (* i3 s3) (* j inner)))
(define-fun corner () Int
  (+ off (* (- c0 1) s0) (* (- c1 1) s1) (* (- c2 1) s2) (* (- c3 1) s3) (* (- e 1) inner)))

; Every field is unsigned, so no stride is negative.
(assert (and (<= 0 off) (<= 0 inner) (<= 0 s0) (<= 0 s1) (<= 0 s2) (<= 0 s3)))
(assert (and (<= 0 i0) (<= 0 i1) (<= 0 i2) (<= 0 i3) (<= 0 j)))
(assert (and (< i1 c1) (< i2 c2) (< i3 c3) (< j e)))

; Control: the premises can be met, so the lemma below is not true of nothing.
; expect: sat
(push)
(assert (< i0 c0))
(check-sat)
(pop)

; The lemma. An address above the corner does not exist.
; expect: unsat
(push)
(assert (< i0 c0))
(assert (> address corner))
(check-sat)
(pop)

; The corner is one of the addresses, so the check rejects no slot that stays inside its target.
; expect: unsat
(push)
(assert (and (= i0 (- c0 1)) (= i1 (- c1 1)) (= i2 (- c2 1)) (= i3 (- c3 1)) (= j (- e 1))))
(assert (distinct address corner))
(check-sat)
(pop)

; Control: without i0 < count_0 the lemma fails, so it does use its premises.
; expect: sat
(push)
(assert (> address corner))
(check-sat)
(pop)
