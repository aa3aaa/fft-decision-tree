# The evaluation's tables

<!-- Made by tools/plot.py. Do not edit. -->

Every number comes from the reports of `fcp_gate` and `fcp_outcomes`, rounded. Intervals are two-sided and 95%. `docs/figures.md` says what each planner is.

## Headline

| Outcome | As written in `prereg-v1` | With the deviations |
| --- | --- | --- |
| The gate | pass: 9 of 9 conditions, 150 lengths | pass: 9 of 9 conditions, 158 lengths |
| The gate (N > 64) | pass: 9 of 9 conditions, 132 lengths | pass: 9 of 9 conditions, 140 lengths |

## Slots S1 to S3: test-A

| Session | Attempt | Lengths | Missing | Batches | Still flagged | Not run | As written |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| S1 | 1 | 158 | 0 | 21654 | 1 | 0 | computed |
| S2 | 2 | 158 | 0 | 21358 | 0 | 0 | computed |
| S3 | 3 | 158 | 0 | 21629 | 0 | 0 | computed |

Every attempt:

| Slot | Attempt | Outcome | Completed | Missing | Its statistics | Why |
| --- | --- | --- | --- | --- | --- | --- |
| S1 | 1 | valid | 158 | 0 | the set's | - |
| S2 | 2 | valid | 158 | 0 | the set's | - |
| S3 | 3 | valid | 158 | 0 | the set's | - |

### As written in the pre-registration

Gate set: 150 lengths (pow2 6, smooth 30, coprime 30, prime_smooth 27, prime_rough 29, large_pf 28).

| Session | Fit | D | M (floor) | Δ | Lower bound | Two-sided 95% |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| S1 | 1 | 0.3194 | 0.0050 | 0.3144 | 0.2905 | [0.2862, 0.3422] |
| S1 | 2 | 0.3195 | 0.0050 | 0.3145 | 0.2904 | [0.2862, 0.3422] |
| S1 | 3 | 0.3077 | 0.0050 | 0.3027 | 0.2785 | [0.2742, 0.3314] |
| S2 | 1 | 0.3249 | 0.0046 | 0.3203 | 0.2972 | [0.2932, 0.3475] |
| S2 | 2 | 0.3253 | 0.0046 | 0.3207 | 0.2976 | [0.2935, 0.3478] |
| S2 | 3 | 0.3129 | 0.0046 | 0.3083 | 0.2851 | [0.2810, 0.3365] |
| S3 | 1 | 0.3215 | 0.0042 | 0.3173 | 0.2942 | [0.2900, 0.3444] |
| S3 | 2 | 0.3216 | 0.0042 | 0.3173 | 0.2941 | [0.2900, 0.3448] |
| S3 | 3 | 0.3104 | 0.0042 | 0.3062 | 0.2829 | [0.2785, 0.3348] |

| Left out: N | Class | Why | ln ratio, S1 | ln ratio, S2 | ln ratio, S3 |
| --- | --- | --- | ---: | ---: | ---: |
| 113 | prime_smooth | missing in S3 | 0.6299 | 0.6262 | NA |
| 947 | prime_rough | missing in S2 | 0.5325 | NA | 0.5351 |
| 1314 | large_pf | missing in S3 | 0.3966 | 0.4008 | NA |
| 2052 | large_pf | missing in S2 | 0.2336 | NA | 0.2303 |
| 3240 | coprime | missing in S3 | 0.2787 | 0.2582 | NA |
| 4481 | prime_smooth | missing in S1 | NA | 0.5307 | 0.5343 |
| 22193 | prime_rough | missing in S1 | NA | 0.7702 | NA |
| 115201 | prime_smooth | missing in S3 | 0.4972 | 0.5374 | NA |

### With the deviations

Gate set: 158 lengths (pow2 6, smooth 30, coprime 31, prime_smooth 30, prime_rough 31, large_pf 30).

| Session | Fit | D | M (floor) | Δ | Lower bound | Two-sided 95% |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| S1 | 1 | 0.3277 | 0.0049 | 0.3228 | 0.3002 | [0.2958, 0.3504] |
| S1 | 2 | 0.3278 | 0.0049 | 0.3229 | 0.2999 | [0.2959, 0.3510] |
| S1 | 3 | 0.3148 | 0.0049 | 0.3100 | 0.2874 | [0.2829, 0.3385] |
| S2 | 1 | 0.3331 | 0.0045 | 0.3286 | 0.3070 | [0.3029, 0.3555] |
| S2 | 2 | 0.3335 | 0.0045 | 0.3290 | 0.3072 | [0.3032, 0.3564] |
| S2 | 3 | 0.3199 | 0.0045 | 0.3155 | 0.2935 | [0.2895, 0.3432] |
| S3 | 1 | 0.3296 | 0.0042 | 0.3254 | 0.3037 | [0.2993, 0.3522] |
| S3 | 2 | 0.3296 | 0.0042 | 0.3255 | 0.3035 | [0.2994, 0.3531] |
| S3 | 3 | 0.3174 | 0.0042 | 0.3133 | 0.2914 | [0.2872, 0.3411] |

No length was left out.
