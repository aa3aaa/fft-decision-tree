; The core's u64 arithmetic on addresses is integer arithmetic (docs/format.md section 5).
;
; O1 bounds every count, stride and inner by 2^28, off is a 32-bit field, and an invocation has at most
; 64 elements. Then every product and every partial sum of a max corner is below 2^59. Each is a sum
; of terms that are not negative, so it is enough to bound the whole sum. Every address the executor
; forms is at most the corner (corner.smt2), and so are its partial sums.
(set-logic QF_NIA)
(define-fun FIELD () Int 268435456) ; = FCP_MAX_FIELD
(define-fun ELEMS () Int 64)        ; = FCP_MAX_RADIX
(declare-const off Int)
(declare-const inner Int)
(declare-const e Int)
(declare-const c0 Int) (declare-const s0 Int)
(declare-const c1 Int) (declare-const s1 Int)
(declare-const c2 Int) (declare-const s2 Int)
(declare-const c3 Int) (declare-const s3 Int)
(define-fun corner () Int
  (+ off (* (- c0 1) s0) (* (- c1 1) s1) (* (- c2 1) s2) (* (- c3 1) s3) (* (- e 1) inner)))
(define-fun two58 () Int 288230376151711744)
(define-fun two59 () Int 576460752303423488)
(define-fun two64 () Int 18446744073709551616)

(assert (and (<= 0 off) (< off 4294967296)))
(assert (and (<= 1 e) (<= e ELEMS) (<= 0 inner) (<= inner FIELD)))
(assert (and (<= 1 c0) (<= 1 c1) (<= 1 c2) (<= 1 c3)))
(assert (and (<= 0 s0) (<= 0 s1) (<= 0 s2) (<= 0 s3)))

; The lemma, with O1's caps.
; expect: unsat
(push)
(assert (and (<= c0 FIELD) (<= c1 FIELD) (<= c2 FIELD) (<= c3 FIELD)))
(assert (and (<= s0 FIELD) (<= s1 FIELD) (<= s2 FIELD) (<= s3 FIELD)))
(assert (>= corner two59))
(check-sat)
(pop)

; Control: the bound is tight to a factor of 2, and the premises can be met.
; expect: sat
(push)
(assert (and (<= c0 FIELD) (<= c1 FIELD) (<= c2 FIELD) (<= c3 FIELD)))
(assert (and (<= s0 FIELD) (<= s1 FIELD) (<= s2 FIELD) (<= s3 FIELD)))
(assert (>= corner two58))
(check-sat)
(pop)

; Control: with any 32-bit count and stride, that is, without O1's caps, a corner can pass 2^64.
; expect: sat
(push)
(assert (and (< c0 4294967296) (< c1 4294967296) (< c2 4294967296) (< c3 4294967296)))
(assert (and (< s0 4294967296) (< s1 4294967296) (< s2 4294967296) (< s3 4294967296)))
(assert (>= corner two64))
(check-sat)
(pop)
